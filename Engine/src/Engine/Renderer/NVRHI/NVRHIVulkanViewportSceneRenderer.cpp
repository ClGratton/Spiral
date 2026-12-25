#include "Engine/Renderer/NVRHI/NVRHIVulkanViewportSceneRenderer.h"

#include "Engine/Core/Application.h"
#include "Engine/Core/Log.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Renderer/MeshGpuResourceCache.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneDebugOverlayPass.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneShadowMap.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/SceneAmbientOcclusionPass.h"
#include "Engine/Renderer/SceneExposurePass.h"
#include "Engine/Renderer/SceneTransparency.h"
#include "Engine/Renderer/SceneLightPayload.h"
#include "Engine/Renderer/SceneRenderingSettings.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Renderer/SkyAtmospherePass.h"
#include "Engine/Renderer/SpatialAntialiasingPass.h"
#include "Engine/Renderer/TextureRuntimePublication.h"
#include "Engine/Renderer/ToneMapPass.h"
#include "Engine/RenderGraph/RenderGraph.h"

#if defined(GE_HAS_NVRHI_VULKAN)
    #include <algorithm>
    #include <cmath>
    #include <cstddef>
    #include <cstring>
    #include <filesystem>
    #include <limits>
    #include <optional>
    #include <string>
    #include <string_view>
    #include <vector>
#endif

namespace Engine
{
#if defined(GE_HAS_NVRHI_VULKAN)
    namespace
    {
        constexpr u32 kConstantBufferSize = 512;

        struct ConstantBufferAllocation
        {
            Scope<RHI::Buffer> Buffer;
            std::byte* Mapped = nullptr;
        };

        struct ConstantBufferSet
        {
            ~ConstantBufferSet()
            {
                for (ConstantBufferAllocation& allocation : Allocations)
                    if (allocation.Buffer && allocation.Mapped)
                        allocation.Buffer->Unmap();
            }

            std::vector<ConstantBufferAllocation> Allocations;
        };

    }

    struct NVRHIVulkanViewportSceneRenderer::Impl
    {
        static_assert(SceneLightPayloadPublication::Capacity
            == SubmittedRenderGraphFrameOwner::Capacity);
        // The surface shader declares both textures. Without ambient occlusion it never reads the
        // second one, so the shadow map stands in for it. `mapDrawn` is false in a frame without
        // solid surfaces, which has no map.
        std::array<RHI::Texture*, 2> ReceiverTextures(RHI::Texture& shadowDepth, bool mapDrawn) const
        {
            return { &shadowDepth, mapDrawn && m_AmbientOcclusion.IsInitialized() ? &m_AmbientOcclusion.GetVisibility() : &shadowDepth };
        }

        bool RecordBootstrapReference(
            RHI::Texture& hdrTexture,
            RHI::Texture& colorTexture,
            RHI::Texture& depthTexture,
            u32 width,
            u32 height,
            const RHI::ViewportClear& clear,
            const SceneRasterFrame& frame,
            const std::vector<ConstantBufferAllocation>& constants,
            const std::vector<SceneMeshDraw>& draws,
            const std::vector<SceneMeshDraw>& shadowDraws,
            const std::vector<SceneTransparentDraw>& transparentDraws,
            const Ref<SceneLightPayloadSlot>& lightPayload,
            RHI::Texture& shadowDepth,
            const SkyAtmospherePassConstants& skyConstants,
            const ToneMapPassConstants& toneMapConstants,
            const SpatialAntialiasingPass* edgeCleanup,
            const Ref<SceneDebugOverlayPassConstants>& debugOverlayConstants)
        {
            Scope<RHI::CommandList> commands = m_Device->CreateCommandList(RHI::QueueType::Graphics, "Scene Viewport Bootstrap Reference");
            if (!commands || !commands->Begin()
                || !commands->TransitionTexture(shadowDepth, RHI::ResourceState::DepthWrite)
                || !commands->BindDepthOutput(shadowDepth)) return false;
            RHI::ViewportClear shadowClear;
            shadowClear.ClearColor = false;
            shadowClear.ClearDepth = true;
            shadowClear.Depth = 1.0f;
            if (!commands->ClearViewportOutputs(shadowClear)) return false;
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Shadow");
                if (m_ShadowPipeline && frame.HasValidView && !shadowDraws.empty())
                {
                    commands->SetGraphicsPipeline(*m_ShadowPipeline);
                    if (!m_TextureRuntime || !m_TextureRuntime->GetBindingTable()
                        || !commands->BindGraphicsSampledTextureTable(
                            *m_TextureRuntime->GetBindingTable())) return false;
                    commands->SetViewport({ 0.0f, 0.0f,
                        static_cast<float>(m_Settings.ShadowResolution),
                        static_cast<float>(m_Settings.ShadowResolution), 0.0f, 1.0f });
                    commands->SetScissorRect({ 0, 0,
                        static_cast<int>(m_Settings.ShadowResolution),
                        static_cast<int>(m_Settings.ShadowResolution) });
                    for (const SceneMeshDraw& draw : shadowDraws)
                    {
                        commands->SetVertexBuffer(0, *draw.Bundle->VertexBuffer);
                        commands->SetIndexBuffer(*draw.Bundle->IndexBuffer, RHI::IndexFormat::Uint32);
                        commands->SetGraphicsConstantBuffer(0,
                            *constants[draw.ConstantIndex].Buffer);
                        commands->DrawIndexed(draw.Primitive.IndexCount, 1,
                            draw.Primitive.FirstIndex, draw.Primitive.BaseVertex, 0);
                    }
                }
            }
            if (!commands->TransitionTexture(shadowDepth, RHI::ResourceState::ShaderResource)
                || !commands->TransitionTexture(hdrTexture, RHI::ResourceState::RenderTarget)
                || !commands->TransitionTexture(depthTexture, RHI::ResourceState::DepthWrite)
                || !commands->BindViewportOutputs(hdrTexture, &depthTexture)
                || !commands->ClearViewportOutputs(clear)) return false;
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Sky Atmosphere");
                if (!m_SkyAtmosphere.Record(*commands, hdrTexture, width, height,
                    skyConstants)) return false;
            }
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Raster");
                if (!commands->BindViewportOutputs(hdrTexture, &depthTexture))
                    return false;
                if (m_Pipeline && frame.HasValidView && !frame.Instances.empty())
                {
                    commands->SetGraphicsPipeline(*m_Pipeline);
                    if (!m_TextureRuntime || !m_TextureRuntime->GetBindingTable()
                        || !lightPayload || !lightPayload->Gpu
                        || !commands->BindGraphicsSampledTextureTable(*m_TextureRuntime->GetBindingTable())
                        || !commands->BindGraphicsSampledTextures(ReceiverTextures(shadowDepth, !draws.empty()))
                        || !commands->BindGraphicsReadOnlyStructuredBuffer(*lightPayload->Gpu)) return false;
                    commands->SetGraphicsConstantBuffer(1, *skyConstants.Buffer);
                    commands->SetViewport({ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f }); commands->SetScissorRect({ 0, 0, static_cast<int>(width), static_cast<int>(height) });
                    for (const SceneMeshDraw& draw : draws) { commands->SetVertexBuffer(0, *draw.Bundle->VertexBuffer); commands->SetIndexBuffer(*draw.Bundle->IndexBuffer, RHI::IndexFormat::Uint32); commands->SetGraphicsConstantBuffer(0, *constants[draw.ConstantIndex].Buffer); commands->DrawIndexed(draw.Primitive.IndexCount, 1, draw.Primitive.FirstIndex, draw.Primitive.BaseVertex, 0); }
                }
            }
            if (!transparentDraws.empty())
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Transparency");
                if (!m_TextureRuntime || !lightPayload
                    || !commands->TransitionTexture(depthTexture, RHI::ResourceState::ShaderResource)
                    || !RecordSceneTransparency(*commands, m_Transparency, { &hdrTexture, &depthTexture,
                        m_TextureRuntime->GetBindingTable(), ReceiverTextures(shadowDepth, !draws.empty()), lightPayload->Gpu.get(),
                        skyConstants.Buffer.get(), width, height }, transparentDraws))
                    return false;
            }
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Tone Map");
                RHI::Texture& toneMapOutput = edgeCleanup ? *edgeCleanup->GetInput() : colorTexture;
                if (!commands->TransitionTexture(hdrTexture,
                        RHI::ResourceState::ShaderResource)
                    || !commands->TransitionTexture(toneMapOutput,
                        RHI::ResourceState::RenderTarget)
                    || !m_ToneMap.Record(*commands, hdrTexture, toneMapOutput,
                        width, height, toneMapConstants, m_Exposure.GetToneMapConstants()))
                    return false;
            }
            if (edgeCleanup)
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Spatial Antialiasing");
                if (!commands->TransitionTexture(*edgeCleanup->GetInput(),
                        RHI::ResourceState::ShaderResource)
                    || !commands->TransitionTexture(colorTexture,
                        RHI::ResourceState::UnorderedAccess)
                    || !edgeCleanup->Record(*commands, colorTexture))
                    return false;
            }
            if (debugOverlayConstants)
            {
                RHI::ScopedDebugMarker marker(*commands,
                    "Scene Viewport Bootstrap Reference Debug Overlay");
                // The overlay samples the raster depth and blends over the
                // display color.
                if (!commands->TransitionTexture(depthTexture,
                        RHI::ResourceState::ShaderResource)
                    || !commands->TransitionTexture(colorTexture,
                        RHI::ResourceState::RenderTarget)
                    || !m_DebugOverlay.Record(*commands, depthTexture,
                        colorTexture, width, height, *debugOverlayConstants))
                    return false;
            }
            return commands->TransitionTexture(colorTexture,
                    RHI::ResourceState::CopySource)
                && commands->End() && m_Device->SubmitAndWait(*commands);
        }

        bool ReadbackGraphOutput(RHI::Texture& colorTexture, RHI::TextureReadback& readback)
        {
            Scope<RHI::CommandList> commands = m_Device->CreateCommandList(RHI::QueueType::Graphics, "Scene Viewport Graph Comparison Readback");
            if (!commands || !commands->Begin() || !commands->TransitionTexture(colorTexture, RHI::ResourceState::CopySource)
                || !commands->End() || !m_Device->SubmitAndWait(*commands) || !m_Device->ReadbackTexture(colorTexture, readback)) return false;
            commands = m_Device->CreateCommandList(RHI::QueueType::Graphics, "Scene Viewport Graph Comparison Restore");
            return commands && commands->Begin() && commands->TransitionTexture(colorTexture, RHI::ResourceState::ShaderResource)
                && commands->End() && m_Device->SubmitAndWait(*commands);
        }

        bool Initialize(RHI::Device* device, const char* pixelEntry)
        {
            m_Device = device;
            if (!m_Device)
                return false;
            m_TextureTableCapacity = RHI::SelectReadOnlyTextureTableCapacity(
                m_Device->GetCapabilities());
            if (m_TextureTableCapacity < 2)
                return false;
            const SceneRenderingSettings settings = ResolveSceneRenderingSettings(
                m_Device->GetCapabilities()).Active;
            m_Settings.SampleCount = settings.SampleCount;

            ShaderSourceFile source = LoadSkyShaderSource("Engine/Shaders/EditorViewport.hlsl", "Vulkan Scene viewport");
            if (source.Status != ShaderSourceStatus::Loaded)
                return false;
            const std::string viewportConstantsShape =
                "struct{ViewProjection:float32x4x4:row-major@0,NormalTransform:float32x4x4:row-major@64,BaseColorAndAlphaCutoff:float32x4@128,EmissiveAndStrength:float32x4@144,SurfaceFactors:float32x4@160,CallistoFactors:float32x4@176,TextureIndices0:uint32x4@192,TextureIndices1:uint32x4@208,TextureState:uint32x4@224,MaterialState:uint32x4@240,ModelView:float32x4x4:row-major@256,NormalViewTransform:float32x4x4:row-major@320,ShadowViewProjection:float32x4x4:row-major@384,ShadowParameters:float32x4@448,ShadowState:uint32x4@464,SkyIrradianceUpper:float32x4@480,SkyIrradianceLower:float32x4@496}";
            auto makeRequest = [&source, &viewportConstantsShape, this](
                                   RHI::ShaderStage stage, const char* entry,
                                   bool lightPayload, bool shadowReceiver) {
                PortableShaderRequest request;
                request.SourceName = source.ResolvedPath.string(); request.Source = source.Source; request.EntryPoint = entry; request.Stage = stage;
#ifdef _WIN32
                request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv }; request.DownstreamCompilerPackageHash = GE_DXC_PACKAGE_SHA256;
#else
                request.Targets = { PortableShaderTarget::Spirv };
#endif
                request.CompilerIdentity = "Slang"; request.CompilerVersion = "2026.13.1"; request.CompilerPackageHash = GE_SLANG_PACKAGE_SHA256;
                request.Options = { "-O3" };
                request.Defines = {
                    "GE_READ_ONLY_TEXTURE_CAPACITY=" + std::to_string(m_TextureTableCapacity),
                    "GE_SCENE_LIGHT_PAYLOAD=" + std::to_string(lightPayload ? 1 : 0),
                    "GE_SCENE_SHADOW_MAP=" + std::to_string(shadowReceiver ? 1 : 0)
                };
                request.ExpectedLayout = {
                    { "ViewportConstants", 'b', 0, 0, stage, "ConstantBuffer", viewportConstantsShape, 1, 512, 0, 0 },
                    { "ReadOnlySamplers", 's', 0, 1, stage, "SamplerState", "sampler", m_TextureTableCapacity, 0, 0, 0 },
                    { "ReadOnlyTextures", 't', 0, 1, stage, "Texture2D", "float32x4", m_TextureTableCapacity, 0, 1, 4 }
                };
                if (shadowReceiver)
                {
                    request.ExpectedLayout.push_back({ "SceneShadowSampler", 's', 0, 2, RHI::ShaderStage::Pixel, "SamplerState", "sampler", 1, 0, 0, 0 });
                    request.ExpectedLayout.push_back({ "SceneShadowDepth", 't', 0, 2, RHI::ShaderStage::Pixel, "Texture2D", "float32", 1, 0, 1, 1 });
                    request.ExpectedLayout.push_back({ "SceneAmbientOcclusionMap", 't', 1, 2, RHI::ShaderStage::Pixel, "Texture2D", "float32x2", 1, 0, 1, 2 });
                }
                if (lightPayload) request.ExpectedLayout.push_back({ "SceneLightPayload", 't', 0, 3, RHI::ShaderStage::Pixel, "StructuredBuffer", "uint32x4", 1, 0, 1, 4 });
                if (lightPayload) request.ExpectedLayout.insert(request.ExpectedLayout.begin() + 1, MakeSkyConstantsLayout(1, RHI::ShaderStage::Pixel));
                if (stage == RHI::ShaderStage::Vertex) request.ExpectedVertexInputs = {{ "Position", "POSITION", 0, 0, "float32x3", 12, 1, 3 }, { "Normal", "NORMAL", 0, 1, "float32x3", 12, 1, 3 }, { "Color", "COLOR", 0, 2, "float32x3", 12, 1, 3 }, { "UV", "TEXCOORD", 0, 3, "float32x2", 8, 1, 2 }, { "Tangent", "TANGENT", 0, 4, "float32x4", 16, 1, 4 }};
                return request;
            };
            SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
            const PortableShaderRequest vertexRequest = makeRequest(
                RHI::ShaderStage::Vertex, "VSMain", false, false);
            const PortableShaderRequest pixelRequest = makeRequest(
                RHI::ShaderStage::Pixel, pixelEntry, true, true);
            const PortableShaderRequest shadowVertexRequest = makeRequest(
                RHI::ShaderStage::Vertex, "VSShadowCaster", false, false);
            const PortableShaderRequest shadowPixelRequest = makeRequest(
                RHI::ShaderStage::Pixel, "PSShadowCaster", false, false);
            PortableShaderPackage vertex = compiler.Compile(vertexRequest);
            PortableShaderPackage pixel = compiler.Compile(pixelRequest);
            PortableShaderPackage shadowVertex = compiler.Compile(shadowVertexRequest);
            PortableShaderPackage shadowPixel = compiler.Compile(shadowPixelRequest);
            std::string error;
            if (!PortableShaderContract::ValidatePackage(vertexRequest, vertex, error)
                || !PortableShaderContract::ValidatePackage(pixelRequest, pixel, error)
                || !PortableShaderContract::ValidatePackage(shadowVertexRequest, shadowVertex, error)
                || !PortableShaderContract::ValidatePackage(shadowPixelRequest, shadowPixel, error))
            {
                const auto logDiagnostics = [](std::string_view label,
                                                const PortableShaderPackage& package)
                {
                    for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                        Log::Error("Vulkan Scene ", label, " shader diagnostic: ",
                            diagnostic.Message);
                };
                logDiagnostics("vertex", vertex);
                logDiagnostics("pixel", pixel);
                logDiagnostics("shadow-vertex", shadowVertex);
                logDiagnostics("shadow-pixel", shadowPixel);
                Log::Error("Vulkan Scene viewport shader package validation failed: ", error);
                return false;
            }
            RHI::ShaderDescription vs; vs.DebugName = "Vulkan Scene Viewport VS"; vs.SourceName = source.ResolvedPath.string(); vs.EntryPoint = "main"; vs.Stage = RHI::ShaderStage::Vertex; vs.BinaryFormat = RHI::ShaderBinaryFormat::Spirv; vs.Binary = vertex.Spirv; vs.Reflection = vertex.Reflection;
            RHI::ShaderDescription ps = vs; ps.DebugName = "Vulkan Scene Viewport PS"; ps.Stage = RHI::ShaderStage::Pixel; ps.Binary = pixel.Spirv; ps.Reflection = pixel.Reflection;
            RHI::ShaderDescription shadowVs = vs; shadowVs.DebugName = "Vulkan Scene Shadow Caster VS"; shadowVs.Binary = shadowVertex.Spirv; shadowVs.Reflection = shadowVertex.Reflection;
            RHI::ShaderDescription shadowPs = ps; shadowPs.DebugName = "Vulkan Scene Shadow Caster PS"; shadowPs.Binary = shadowPixel.Spirv; shadowPs.Reflection = shadowPixel.Reflection;
            m_VertexShader = m_Device->CreateShader(vs); m_PixelShader = m_Device->CreateShader(ps);
            m_ShadowVertexShader = m_Device->CreateShader(shadowVs); m_ShadowPixelShader = m_Device->CreateShader(shadowPs);
            const std::vector<RHI::VertexInputAttribute> vertexInputs = {{ "POSITION", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Position) }, { "NORMAL", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Normal) }, { "COLOR", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Color) }, { "TEXCOORD", 0, RHI::Format::R32G32Float, 0, offsetof(MeshArtifactVertex, UV) }, { "TANGENT", 0, RHI::Format::R32G32B32A32Float, 0, offsetof(MeshArtifactVertex, Tangent) }};
            RHI::PipelineDescription pipeline; pipeline.DebugName = "Vulkan Scene Viewport Pipeline"; pipeline.VertexShader = m_VertexShader.get(); pipeline.PixelShader = m_PixelShader.get(); pipeline.VertexInputs = vertexInputs; pipeline.VertexStrideBytes = sizeof(MeshArtifactVertex); pipeline.ConstantBufferBindings = {{ 0, 0, RHI::ShaderStage::AllGraphics }, { 1, 0, RHI::ShaderStage::AllGraphics }}; pipeline.SampledTextureTable = RHI::SampledTextureTableBinding { m_TextureTableCapacity }; pipeline.FixedSampledTexture = RHI::FixedSampledTextureBinding {}; pipeline.FixedSampledTexture->PointSampling = true; pipeline.FixedSampledTexture->TextureCount = 2; pipeline.FixedReadOnlyStructuredBuffer = RHI::FixedReadOnlyStructuredBufferBinding {}; pipeline.ColorFormat = RHI::Format::R16G16B16A16Float; pipeline.SampleCount = m_Settings.SampleCount; pipeline.DepthFormat = RHI::Format::D32Float; pipeline.DepthTestEnable = true; pipeline.DepthWriteEnable = true; pipeline.RasterCullMode = RHI::CullMode::None;
            m_Pipeline = m_VertexShader && m_PixelShader ? m_Device->CreatePipeline(pipeline) : nullptr;
            RHI::PipelineDescription shadowPipeline; shadowPipeline.DebugName = "Vulkan Scene Primary Directional Shadow Pipeline"; shadowPipeline.VertexShader = m_ShadowVertexShader.get(); shadowPipeline.PixelShader = m_ShadowPixelShader.get(); shadowPipeline.VertexInputs = vertexInputs; shadowPipeline.VertexStrideBytes = sizeof(MeshArtifactVertex); shadowPipeline.ConstantBufferBindings = {{ 0, 0, RHI::ShaderStage::AllGraphics }}; shadowPipeline.SampledTextureTable = RHI::SampledTextureTableBinding { m_TextureTableCapacity }; shadowPipeline.ColorFormat = RHI::Format::Unknown; shadowPipeline.DepthFormat = RHI::Format::D32Float; shadowPipeline.DepthTestEnable = true; shadowPipeline.DepthWriteEnable = true; shadowPipeline.RasterCullMode = RHI::CullMode::None;
            m_ShadowPipeline = m_ShadowVertexShader && m_ShadowPixelShader
                ? m_Device->CreatePipeline(shadowPipeline) : nullptr;
            m_TextureRuntime = m_Pipeline && m_ShadowPipeline ? TextureRuntimePublication::Create(*m_Device,
                TextureTargetProfile::RGBAFallback, m_TextureTableCapacity - 1,
                m_TextureTableCapacity) : nullptr;
            return m_Pipeline && m_ShadowPipeline && m_TextureRuntime
                && m_Transparency.Create(*m_Device, pipeline) && ApplySettings(settings);
        }

        // Replaces only what the change touches. The GPU must be idle and every
        // submitted frame retired.
        bool ApplySettings(const SceneRenderingSettings& next)
        {
            const bool first = !m_AppliedRequest;
            const SceneRenderingSettings previous = m_AppliedRequest.value_or(next);
            m_AppliedRequest.reset();
            m_Settings = next;
            if (first || next.SampleCount != previous.SampleCount)
            {
                if (m_Pipeline && m_Pipeline->GetDescription().SampleCount != next.SampleCount)
                {
                    RHI::PipelineDescription description = m_Pipeline->GetDescription();
                    description.SampleCount = next.SampleCount;
                    Scope<RHI::Pipeline> pipeline = m_Device->CreatePipeline(description);
                    if (!pipeline)
                        return false;
                    if (!m_Transparency.Create(*m_Device, description))
                        return false;
                    m_Pipeline = std::move(pipeline);
                }
                m_HdrColor.reset(); m_Depth.reset();
                m_Exposure.ReleaseAfterDeviceIdle();
                if (!m_SkyAtmosphere.Initialize(*m_Device, next.SampleCount)
                    || !m_ToneMap.Initialize(*m_Device, next.SampleCount)
                    || !m_DebugOverlay.Initialize(*m_Device, next.SampleCount))
                    return false;
            }
            if (!m_ShadowDepth || next.ShadowResolution != previous.ShadowResolution)
            {
                RHI::TextureDescription shadowDepth;
                shadowDepth.DebugName = "Vulkan Scene Primary Directional Shadow Depth";
                shadowDepth.Extent = { next.ShadowResolution, next.ShadowResolution };
                shadowDepth.TextureFormat = RHI::Format::D32Float;
                shadowDepth.Usage = static_cast<RHI::TextureUsage>(
                    static_cast<u32>(RHI::TextureUsage::DepthStencil)
                    | static_cast<u32>(RHI::TextureUsage::ShaderResource));
                m_ShadowDepth = m_Device->CreateTexture(shadowDepth);
                if (!m_ShadowDepth)
                    return false;
            }
            if (first || next.Cleanup != previous.Cleanup)
            {
                m_EdgeCleanup.Shutdown();
                if (next.Cleanup != SceneEdgeCleanup::None
                    && !m_EdgeCleanup.Initialize(*m_Device, next.Cleanup))
                    Log::Error("Vulkan Scene viewport runs without edge cleanup because it could not start");
            }
            if (!m_EdgeCleanup.IsInitialized())
                m_Settings.Cleanup = SceneEdgeCleanup::None;
            if (next.AmbientOcclusion == SceneAmbientOcclusion::Off)
                m_AmbientOcclusion.Shutdown();
            else if (!m_AmbientOcclusion.IsInitialized()
                && !m_AmbientOcclusion.Initialize(*m_Device, m_TextureTableCapacity))
                Log::Error("Vulkan Scene viewport runs without ambient occlusion because it could not start");
            if (!m_AmbientOcclusion.IsInitialized())
                m_Settings.AmbientOcclusion = SceneAmbientOcclusion::Off;
            m_AppliedRequest = next;
            Log::Info("SceneRenderingSettingsV1 backend=Vulkan samples=", m_Settings.SampleCount,
                " cleanup=", ToString(m_Settings.Cleanup), " shadows=", m_Settings.Shadows ? "on" : "off",
                " shadowResolution=", m_Settings.ShadowResolution,
                " shadowFilter=", m_Settings.ShadowFilterTexels,
                " ambientOcclusion=", ToString(m_Settings.AmbientOcclusion),
                " ambientOcclusionRadius=", m_Settings.AmbientOcclusionRadius,
                " ambientOcclusionStrength=", m_Settings.AmbientOcclusionStrength);
            return true;
        }

        Ref<ConstantBufferSet> AcquireConstantBuffers(u64 frameIndex, size_t requiredCount)
        {
            const size_t frameSlot = static_cast<size_t>(frameIndex % SubmittedRenderGraphFrameOwner::Capacity);
            Ref<ConstantBufferSet>& set = m_FrameConstantBuffers[frameSlot];
            if (set && set.use_count() != 1)
                return nullptr;
            if (!set)
                set = CreateRef<ConstantBufferSet>();
            while (set->Allocations.size() < requiredCount)
            {
                RHI::BufferDescription description;
                description.DebugName = "Vulkan Scene Viewport Instance Constants";
                description.SizeBytes = kConstantBufferSize;
                description.StrideBytes = kConstantBufferSize;
                description.Usage = RHI::BufferUsage::Constant;
                description.CpuAccess = RHI::BufferCpuAccess::Write;
                ConstantBufferAllocation allocation;
                allocation.Buffer = m_Device->CreateBuffer(description);
                allocation.Mapped = allocation.Buffer
                    ? static_cast<std::byte*>(allocation.Buffer->Map()) : nullptr;
                if (!allocation.Buffer || !allocation.Mapped)
                    return nullptr;
                set->Allocations.push_back(std::move(allocation));
            }
            return set;
        }

        bool EnsureOutputs(u32 width, u32 height)
        {
            if (m_EdgeCleanup.IsInitialized() && !m_EdgeCleanup.Resize(width, height))
            {
                Log::Error("Vulkan Scene viewport could not create its edge cleanup resources");
                return false;
            }
            if (m_AmbientOcclusion.IsInitialized() && !m_AmbientOcclusion.Resize(width, height))
            {
                Log::Error("Vulkan Scene viewport could not create its ambient occlusion resources");
                return false;
            }
            const bool sameSize = m_Color && m_Width == width && m_Height == height;
            if (sameSize && m_HdrColor && m_Depth) return true;
            // Render rejects replacement while the submitted-frame owner still
            // retains an exact token for the current output generation.
            m_HdrColor.reset(); m_Depth.reset();
            if (!sameSize) m_Color.reset();
            RHI::TextureDescription color; color.DebugName = "Vulkan Scene Viewport Color"; color.Extent = { width, height }; color.TextureFormat = RHI::Format::R8G8B8A8Unorm; color.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget) | static_cast<u32>(RHI::TextureUsage::CopySource) | static_cast<u32>(RHI::TextureUsage::ShaderResource) | static_cast<u32>(RHI::TextureUsage::UnorderedAccess));
            RHI::TextureDescription hdrColor = color; hdrColor.DebugName = "Vulkan Scene Viewport Linear HDR"; hdrColor.TextureFormat = RHI::Format::R16G16B16A16Float; hdrColor.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget) | static_cast<u32>(RHI::TextureUsage::ShaderResource) | static_cast<u32>(RHI::TextureUsage::CopySource));
            RHI::TextureDescription depth = color; depth.DebugName = "Vulkan Scene Viewport Depth"; depth.TextureFormat = RHI::Format::D32Float; depth.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::DepthStencil) | static_cast<u32>(RHI::TextureUsage::ShaderResource));
            hdrColor.SampleCount = m_Settings.SampleCount; depth.SampleCount = m_Settings.SampleCount;
            m_HdrColor = m_Device->CreateTexture(hdrColor); if (!sameSize) m_Color = m_Device->CreateTexture(color); m_Depth = m_Device->CreateTexture(depth);
            if (!m_HdrColor || !m_Color || !m_Depth) return false;
            Log::Info("SceneMultisamplingV1 backend=Vulkan samples=", m_Settings.SampleCount,
                " size=", width, "x", height,
                " hdrBytes=", static_cast<u64>(width) * height * 8 * m_Settings.SampleCount,
                " depthBytes=", static_cast<u64>(width) * height * 4 * m_Settings.SampleCount);
            m_Width = width; m_Height = height; if (!sameSize) ++m_OutputGeneration; return true;
        }

        bool Render(const SceneRenderSnapshot& snapshot, u32 width, u32 height, const ClearColor& clearColor)
        {
            if (!m_Device || width == 0 || height == 0) return false;
            SceneRenderingStatus wanted = ResolveSceneRenderingSettings(m_Device->GetCapabilities());
            const bool settingsChanged = m_AppliedRequest != wanted.Active;
            if (settingsChanged)
                m_Device->WaitIdle();
            const SubmittedRenderGraphFrameOwner::PollResult retirement = m_SubmittedGraphFrames.Poll(*m_Device);
            if (!retirement.Success) { Log::Error("Vulkan Scene viewport RenderGraph retirement failed: ", retirement.Error); return false; }
            for (const SubmittedRenderGraphFrameOwner::RetiredFrame& retired : retirement.Retired)
            {
                for (const RHI::CompletionToken& completion : retired.Completions)
                {
                    if (m_TextureRuntime && m_TextureRuntime->HasRetainedFrame(completion))
                    {
                        std::string textureRetirementError;
                        if (!m_TextureRuntime->Retire(completion, textureRetirementError))
                        { Log::Error("Vulkan Scene material texture retirement failed: ", textureRetirementError); return false; }
                    }
                }
                if (!retired.TimestampScopes.empty() && !Renderer::PublishRenderGraphTimestampScopes(retired.TimestampScopes)) return false;
            }
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) for (const SubmittedRenderGraphFrameOwner::RetiredFrame& retired : retirement.Retired) if (!retired.TimestampScopes.empty()) { const bool ready = std::all_of(retired.TimestampScopes.begin(), retired.TimestampScopes.end(), [](const RenderGraph::RawTimestampScope& scope) { return scope.Start.Status == RHI::QueryResultStatus::Ready && scope.End.Status == RHI::QueryResultStatus::Ready; }); Log::Info("RenderGraphTimestampScopesV1 backend=Vulkan frame=", retired.FrameIndex, " scopes=", retired.TimestampScopes.size(), " raw=", ready ? "ready" : "disjoint", " cpuWaitBetween=no result=", ready ? "pass" : "fail"); }
            if (settingsChanged && !ApplySettings(wanted.Active))
            {
                Log::Error("Vulkan Scene viewport could not apply its rendering settings");
                return false;
            }
            if (m_Settings.Cleanup != wanted.Active.Cleanup)
                wanted.Fallback += std::string(wanted.Fallback.empty() ? "" : " ")
                    + "Edge cleanup could not start on this GPU.";
            wanted.Active = m_Settings;
            Renderer::PublishSceneRenderingStatus(std::move(wanted));
            if (!m_SubmittedGraphFrames.HasCapacity()) { Log::Error("Vulkan Scene viewport RenderGraph retirement capacity exhausted without a CPU wait"); return false; }
            if ((m_Width != width || m_Height != height) && m_SubmittedGraphFrames.GetPendingCount() != 0)
            {
                Log::Error("Vulkan Scene viewport output replacement deferred because an exact RenderGraph token is still incomplete");
                return false;
            }
            if (!EnsureOutputs(width, height)) return false;
            const std::shared_ptr<const SceneRasterFrame> prepared = Renderer::GetPreparedSceneRasterFrame();
            if (!prepared || prepared->SnapshotFrameIndex != snapshot.FrameIndex) return false;
            SceneRasterFrame frame = *prepared;
            if (!frame.HasValidView || !frame.ArtifactResolvers)
                return false;
            const RendererColorPipelineSettings projectColorSettings =
                Renderer::GetColorPipelineSettings();
            const RendererColorPipelineSettings colorSettings = m_Exposure.BeginFrame(*m_Device,
                projectColorSettings, &snapshot, prepared.get(),
                { clearColor.R, clearColor.G, clearColor.B }, m_Settings.SampleCount);
            if (m_Exposure.NeedsLitView())
                frame.DebugVisualization.View = SceneDebugView::Lit;
            std::string lightGridError;
            if (!BuildClusteredLightGrid(snapshot, 0, width, height, {}, frame.LightGrid, lightGridError))
            { Log::Error("Vulkan Scene viewport could not build clustered light grid: ", lightGridError); return false; }
            Ref<SceneLightPayloadSlot> lightPayload;
            std::string lightPayloadError;
            if (!m_LightPayloadPublication.Acquire(*m_Device, snapshot, 0, frame.LightGrid,
                colorSettings,
                m_LightPayloadPublication.GetLastAcceptedGeneration() + 1,
                lightPayload, lightPayloadError))
            { Log::Error("Vulkan Scene viewport could not publish scene light payload: ", lightPayloadError); return false; }
            size_t directionalLightCount = 0;
            size_t localLightCount = 0;
            bool photometricPublicationValid = frame.LightGrid.Lights.size() == snapshot.Lights.size();
            for (size_t lightIndex = 0;
                photometricPublicationValid && lightIndex < snapshot.Lights.size(); ++lightIndex)
            {
                const SceneRenderLight& published = snapshot.Lights[lightIndex];
                const ClusteredLightRecord& clustered = frame.LightGrid.Lights[lightIndex];
                photometricPublicationValid = IsValidLightPhotometricValue(
                        published.Type, published.PhotometricUnit, published.PhotometricValue)
                    && clustered.SourceEntity == published.SourceEntity
                    && clustered.Type == published.Type
                    && clustered.PhotometricValue == published.PhotometricValue
                    && clustered.PhotometricUnit == published.PhotometricUnit;
                if (published.Type == LightType::Directional)
                    ++directionalLightCount;
                else
                    ++localLightCount;
            }
            if (!photometricPublicationValid)
            {
                Log::Error("Vulkan Scene viewport rejected an invalid photometric light publication");
                return false;
            }
            Ref<ConstantBufferSet> constantBufferSet = AcquireConstantBuffers(snapshot.FrameIndex, frame.Instances.size());
            if (!constantBufferSet) return false;
            std::vector<ConstantBufferAllocation>& constants = constantBufferSet->Allocations;
            std::vector<SceneSurfaceConstants> cpuConstants(frame.Instances.size());
            std::vector<RHI::TextureBindingHandle> usedTextureHandles;
            for (size_t instanceIndex = 0; instanceIndex < frame.Instances.size(); ++instanceIndex)
            {
                const SceneRasterInstance& instance = frame.Instances[instanceIndex];
                MaterialTextureBindingSet materialBindings;
                std::string materialError;
                if (instance.MaterialId >= frame.MaterialRows.size()) return false;
                const SceneMaterialRow& materialRow = frame.MaterialRows[instance.MaterialId];
                if (materialRow.IsError)
                {
                    materialBindings.Material = materialRow.Material;
                    materialBindings.Handles.fill(m_TextureRuntime->GetErrorHandle());
                    materialBindings.CatalogGeneration = materialRow.CatalogGeneration;
                }
                else if (!m_TextureRuntime->ResolveMaterialTextures(
                    *frame.ArtifactResolvers, instance.MaterialAsset,
                    materialBindings, materialError))
                { Log::Error("Vulkan Scene viewport could not resolve snapshot material: ", materialError); return false; }
                if (materialBindings.CatalogGeneration != frame.MaterialCatalogGeneration) return false;
                if (!materialError.empty()) Log::Warn("Vulkan Scene material uses error resources: ", materialError);
                for (size_t slot = 0; slot < materialBindings.Handles.size(); ++slot)
                    if ((materialBindings.DeclaredMask & (1u << static_cast<u32>(slot))) != 0
                        && (materialBindings.ErrorMask & (1u << static_cast<u32>(slot))) == 0)
                        usedTextureHandles.push_back(materialBindings.Handles[slot]);
                if (!TryBuildSceneSurfaceConstants(instance, materialBindings,
                    materialRow.IsError, cpuConstants[instanceIndex]))
                {
                    Log::Error("Vulkan Scene viewport rejected nonfinite material or surface constants");
                    return false;
                }
            }
            std::vector<SceneMeshDraw> draws;
            std::vector<SceneObjectBounds> objectBounds;
            objectBounds.reserve(frame.Instances.size());
            std::string meshError;
            for (size_t index = 0; index < frame.Instances.size(); ++index)
            {
                PublishedMeshRecord mesh;
                if (!Renderer::ResolvePublishedMeshRecord(
                    *frame.ArtifactResolvers, frame.Instances[index].MeshAsset,
                    mesh, meshError)) { Log::Error("Vulkan Scene viewport could not resolve snapshot mesh artifact: ", meshError); return false; }
                objectBounds.push_back({
                    { mesh.BoundsMinimum[0], mesh.BoundsMinimum[1], mesh.BoundsMinimum[2] },
                    { mesh.BoundsMaximum[0], mesh.BoundsMaximum[1], mesh.BoundsMaximum[2] } });
                Ref<const MeshGpuResourceBundle> bundle;
                if (!m_MeshResourceCache.Acquire(*m_Device, mesh.Artifact, bundle, meshError)) { Log::Error("Vulkan Scene viewport could not acquire snapshot mesh GPU resources: ", meshError); return false; }
                for (const MeshGpuPrimitiveRange& primitive : bundle->Primitives)
                    if (frame.Instances[index].DrawsMaterialSlot(primitive.MaterialSlot))
                        draws.push_back({ bundle, primitive, index });
            }
            SceneDebugOverlayFrame debugOverlayFrame;
            std::string debugOverlayError;
            if (!TryPrepareSceneDebugOverlay(frame, objectBounds, width, height,
                debugOverlayFrame, debugOverlayError))
            {
                Log::Error("Vulkan Scene viewport could not prepare debug overlay: ",
                    debugOverlayError);
                return false;
            }
            Ref<SceneShadowMapFrame> shadowFrame = CreateRef<SceneShadowMapFrame>();
            shadowFrame->Resolution = m_Settings.ShadowResolution;
            std::string shadowError;
            if (m_Settings.Shadows && !TryPrepareSceneShadowMap(frame, objectBounds,
                m_Settings.ShadowResolution, *shadowFrame, shadowError))
            { Log::Error("Vulkan Scene viewport could not prepare its primary shadow map: ", shadowError); return false; }
            shadowFrame->FilterTexels = m_Settings.ShadowFilterTexels;
            std::vector<SceneShadowCasterMode> casterModes(frame.Instances.size(),
                SceneShadowCasterMode::Excluded);
            for (const SceneShadowCaster& caster : shadowFrame->Casters)
            {
                if (caster.InstanceIndex >= casterModes.size())
                    return false;
                casterModes[caster.InstanceIndex] = caster.Mode;
            }
            for (size_t index = 0; index < frame.Instances.size(); ++index)
            {
                if (!TryApplySceneShadowMapConstants(frame.Instances[index],
                    *shadowFrame, casterModes[index], cpuConstants[index]))
                { Log::Error("Vulkan Scene viewport rejected shadow constants"); return false; }
                if (!TryApplySceneSkyIrradianceConstants(
                    frame.SkyAtmosphere, cpuConstants[index]))
                { Log::Error("Vulkan Scene viewport rejected sky irradiance constants"); return false; }
                if (!TryApplySceneDebugVisualizationConstants(
                    frame.Instances[index], frame.DebugVisualization,
                    cpuConstants[index]))
                { Log::Error("Vulkan Scene viewport rejected debug visualization constants"); return false; }
                if (m_AmbientOcclusion.IsInitialized())
                    cpuConstants[index].TextureIndices1[2] |= SceneSurfaceAmbientOcclusion;
                std::memcpy(constants[index].Mapped, &cpuConstants[index],
                    sizeof(cpuConstants[index]));
            }
            std::vector<SceneMeshDraw> shadowDraws;
            shadowDraws.reserve(draws.size());
            for (const SceneMeshDraw& draw : draws)
                if (draw.ConstantIndex < casterModes.size()
                    && casterModes[draw.ConstantIndex] != SceneShadowCasterMode::Excluded)
                    shadowDraws.push_back(draw);
            const size_t drawCount = draws.size();
            std::vector<SceneTransparentDraw> transparentDraws = TakeSceneTransparentDraws(frame, draws);
            for (SceneTransparentDraw& draw : transparentDraws)
                draw.Constants = constants[draw.Mesh.ConstantIndex].Buffer.get();
            if (!m_Transparency.PrepareLayers(*m_Device, CountSceneTransparencyLayers(transparentDraws), width, height))
            { Log::Error("Vulkan Scene viewport could not allocate its see-through layers"); return false; }
            // Diagnostic views show values as colors, so nothing may blend them.
            const bool diagnosticView = frame.DebugVisualization.View != SceneDebugView::Lit;
            SpatialAntialiasingPass* const edgeCleanup =
                m_EdgeCleanup.IsInitialized() && !diagnosticView ? &m_EdgeCleanup : nullptr;
            Ref<ToneMapPassConstants> toneMapConstants = m_ToneMap.AcquireConstants(
                projectColorSettings, diagnosticView, m_Exposure.GetBackground());
            if (!toneMapConstants) { Log::Error("Vulkan Scene viewport could not allocate tone-map constants"); return false; }
            std::string skyConstantsError;
            Ref<SkyAtmospherePassConstants> skyConstants =
                m_SkyAtmosphere.AcquireConstants(snapshot.FrameIndex,
                    frame.SkyAtmosphere, lightPayload->Payload->PreExposure.Scale,
                    skyConstantsError);
            if (!skyConstants)
            { Log::Error("Vulkan Scene viewport could not acquire sky constants: ", skyConstantsError); return false; }
            Ref<SceneDebugOverlayPassConstants> debugOverlayConstants;
            if (debugOverlayFrame.HasPostToneMapOverlay())
            {
                debugOverlayConstants = m_DebugOverlay.AcquireConstants(
                    snapshot.FrameIndex, debugOverlayFrame, debugOverlayError);
                if (!debugOverlayConstants)
                {
                    Log::Error("Vulkan Scene viewport could not acquire debug overlay constants: ",
                        debugOverlayError);
                    return false;
                }
            }
            RHI::ResourceState hdrColorState = RHI::ResourceState::Unknown;
            RHI::ResourceState colorState = RHI::ResourceState::Unknown;
            RHI::ResourceState depthState = RHI::ResourceState::Unknown;
            RHI::ResourceState shadowDepthState = RHI::ResourceState::Unknown;
            RHI::ResourceState lightStagingState = RHI::ResourceState::Unknown;
            RHI::ResourceState lightGpuState = RHI::ResourceState::Unknown;
            if (!m_Device->QueryResourceState(m_HdrColor.get(), hdrColorState)
                || !m_Device->QueryResourceState(m_Color.get(), colorState)
                || !m_Device->QueryResourceState(m_Depth.get(), depthState)
                || !m_Device->QueryResourceState(m_ShadowDepth.get(), shadowDepthState)
                || !m_Device->QueryResourceState(lightPayload->Staging.get(), lightStagingState)
                || !m_Device->QueryResourceState(lightPayload->Gpu.get(), lightGpuState)) return false;
            Math::Vec3 preExposedClear;
            if (!lightPayload->Payload
                || lightPayload->Payload->ColorSettings != colorSettings
                || !TryPrepareSceneClearColor({ clearColor.R, clearColor.G, clearColor.B },
                    snapshot.Environment.SkyEnabled, lightPayload->Payload->PreExposure, preExposedClear)
                || !std::isfinite(clearColor.A))
            {
                Log::Error("Vulkan Scene viewport rejected a nonfinite clear or pre-exposure state");
                return false;
            }
            RHI::ViewportClear clear;
            clear.Color[0] = preExposedClear.X;
            clear.Color[1] = preExposedClear.Y;
            clear.Color[2] = preExposedClear.Z;
            clear.Color[3] = std::clamp(clearColor.A, 0.0f, 1.0f);
            // The background without a sky is a picked colour, not light to meter: the tone mapper adds it.
            if (m_Exposure.IsMetering() && !snapshot.Environment.SkyEnabled)
                std::fill(std::begin(clear.Color), std::end(clear.Color), 0.0f);
            Scope<RenderGraph> graph = CreateScope<RenderGraph>();
            RHI::TextureDescription hdrColorDescription = m_HdrColor->GetDescription(); hdrColorDescription.InitialState = hdrColorState;
            RHI::TextureDescription colorDescription = m_Color->GetDescription(); colorDescription.InitialState = colorState;
            RHI::TextureDescription depthDescription = m_Depth->GetDescription(); depthDescription.InitialState = depthState;
            RHI::TextureDescription shadowDepthDescription = m_ShadowDepth->GetDescription(); shadowDepthDescription.InitialState = shadowDepthState;
            const RenderGraph::ResourceHandle hdrColor = graph->AddTexture(hdrColorDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const RenderGraph::ResourceHandle color = graph->AddTexture(colorDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const RenderGraph::ResourceHandle depth = graph->AddTexture(depthDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const RenderGraph::ResourceHandle shadowDepth = graph->AddTexture(shadowDepthDescription, RenderGraph::ResourceLifetimeKind::Imported);
            RHI::BufferDescription lightStagingDescription = lightPayload->Staging->GetDescription(); lightStagingDescription.InitialState = lightStagingState;
            RHI::BufferDescription lightGpuDescription = lightPayload->Gpu->GetDescription(); lightGpuDescription.InitialState = lightGpuState;
            const RenderGraph::ResourceHandle lightStaging = graph->AddBuffer(lightStagingDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const RenderGraph::ResourceHandle lightGpu = graph->AddBuffer(lightGpuDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const RenderGraph::PassHandle lightCopyPass = graph->AddPass("Scene Light Payload Copy", RHI::QueueType::Graphics);
            graph->AddRead(lightCopyPass, lightStaging, RHI::ResourceState::CopySource);
            graph->AddWrite(lightCopyPass, lightGpu, RHI::ResourceState::CopyDest);
            // Slot buffers are capacity-bucketed; only the payload's own bytes are copied.
            const u64 lightCopyBytes = static_cast<u64>(lightPayload->Payload->Words.size()) * sizeof(SceneLightPayloadWord);
            graph->SetPassCallback(lightCopyPass, [lightStaging, lightGpu, lightCopyBytes](RenderGraph::ExecutionContext& context)
            {
                RHI::Buffer* staging = context.GetBuffer(lightStaging);
                RHI::Buffer* gpu = context.GetBuffer(lightGpu);
                return staging && gpu && context.GetCommandList().CopyBuffer(*gpu, 0, *staging, 0, lightCopyBytes);
            });
            RHI::TextureBindingTable* textureTable = m_TextureRuntime->GetBindingTable();
            const RenderGraph::PassHandle shadowPass = graph->AddPass(
                "Scene Primary Directional Shadow Map", RHI::QueueType::Graphics);
            graph->AddWrite(shadowPass, shadowDepth, RHI::ResourceState::DepthWrite);
            graph->SetPassCallback(shadowPass,
                [this, textureTable, shadowDepth, constantBufferSet, shadowDraws](
                    RenderGraph::ExecutionContext& context)
            {
                RHI::Texture* graphShadow = context.GetTexture(shadowDepth);
                RHI::CommandList& commands = context.GetCommandList();
                RHI::ViewportClear shadowClear;
                shadowClear.ClearColor = false;
                shadowClear.ClearDepth = true;
                shadowClear.Depth = 1.0f;
                if (!graphShadow || !commands.BindDepthOutput(*graphShadow)
                    || !commands.ClearViewportOutputs(shadowClear))
                    return false;
                if (shadowDraws.empty())
                    return true;
                commands.SetGraphicsPipeline(*m_ShadowPipeline);
                if (!textureTable
                    || !commands.BindGraphicsSampledTextureTable(*textureTable))
                    return false;
                commands.SetViewport({ 0.0f, 0.0f,
                    static_cast<float>(m_Settings.ShadowResolution),
                    static_cast<float>(m_Settings.ShadowResolution), 0.0f, 1.0f });
                commands.SetScissorRect({ 0, 0,
                    static_cast<int>(m_Settings.ShadowResolution),
                    static_cast<int>(m_Settings.ShadowResolution) });
                for (const SceneMeshDraw& draw : shadowDraws)
                {
                    commands.SetVertexBuffer(0, *draw.Bundle->VertexBuffer);
                    commands.SetIndexBuffer(*draw.Bundle->IndexBuffer,
                        RHI::IndexFormat::Uint32);
                    commands.SetGraphicsConstantBuffer(0,
                        *constantBufferSet->Allocations[draw.ConstantIndex].Buffer);
                    commands.DrawIndexed(draw.Primitive.IndexCount, 1,
                        draw.Primitive.FirstIndex, draw.Primitive.BaseVertex, 0);
                }
                return true;
            });
            Ref<RHI::Buffer> occlusionConstants;
            RenderGraph::ResourceHandle visibility;
            const bool ambientOcclusion = m_AmbientOcclusion.IsInitialized() && frame.HasValidView && !draws.empty();
            if (ambientOcclusion)
            {
                occlusionConstants = m_AmbientOcclusion.AcquireConstants(m_Settings, frame.ProjectionScaleX, frame.ProjectionScaleY);
                if (!occlusionConstants || !textureTable || !m_AmbientOcclusion.AddToGraph(*graph, *textureTable, occlusionConstants,
                    [constantBufferSet, draws](RHI::CommandList& commands)
                    {
                        for (const SceneMeshDraw& draw : draws)
                        {
                            commands.SetVertexBuffer(0, *draw.Bundle->VertexBuffer);
                            commands.SetIndexBuffer(*draw.Bundle->IndexBuffer, RHI::IndexFormat::Uint32);
                            commands.SetGraphicsConstantBuffer(0, *constantBufferSet->Allocations[draw.ConstantIndex].Buffer);
                            commands.DrawIndexed(draw.Primitive.IndexCount, 1, draw.Primitive.FirstIndex, draw.Primitive.BaseVertex, 0);
                        }
                    }, visibility))
                    return false;
            }
            const RenderGraph::PassHandle clearPass = graph->AddPass("Scene Viewport Graph Clear", RHI::QueueType::Graphics);
            graph->AddWrite(clearPass, hdrColor, RHI::ResourceState::RenderTarget); graph->AddWrite(clearPass, depth, RHI::ResourceState::DepthWrite);
            graph->SetPassCallback(clearPass, [hdrColor, depth, clear](RenderGraph::ExecutionContext& context) { RHI::Texture* graphColor = context.GetTexture(hdrColor); RHI::Texture* graphDepth = context.GetTexture(depth); return graphColor && graphDepth && context.GetCommandList().BindViewportOutputs(*graphColor, graphDepth) && context.GetCommandList().ClearViewportOutputs(clear); });
            graph->SetPassWorkerRecordingEligible(clearPass);
            const RenderGraph::PassHandle skyPass = graph->AddPass(
                "Scene Sky Atmosphere", RHI::QueueType::Graphics);
            graph->AddWrite(skyPass, hdrColor, RHI::ResourceState::RenderTarget);
            graph->SetPassCallback(skyPass,
                [this, hdrColor, width, height, skyConstants](
                    RenderGraph::ExecutionContext& context)
            {
                RHI::Texture* graphHdr = context.GetTexture(hdrColor);
                return graphHdr && m_SkyAtmosphere.Record(context.GetCommandList(),
                    *graphHdr, width, height, *skyConstants);
            });
            const RenderGraph::PassHandle rasterPass = graph->AddPass("Scene Viewport Graph Raster", RHI::QueueType::Graphics);
            graph->AddWrite(rasterPass, hdrColor, RHI::ResourceState::RenderTarget); graph->AddWrite(rasterPass, depth, RHI::ResourceState::DepthWrite);
            graph->AddRead(rasterPass, lightGpu, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
            graph->AddRead(rasterPass, shadowDepth, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
            if (ambientOcclusion)
                graph->AddRead(rasterPass, visibility, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
            graph->SetPassCallback(rasterPass, [this, ambientOcclusion, textureTable, hdrColor, depth, lightGpu, shadowDepth, width, height, &frame, constantBufferSet, skyConstants, draws](RenderGraph::ExecutionContext& context)
            {
                RHI::Texture* graphColor = context.GetTexture(hdrColor); RHI::Texture* graphDepth = context.GetTexture(depth); RHI::Texture* graphShadow = context.GetTexture(shadowDepth); RHI::CommandList& commands = context.GetCommandList();
                RHI::Buffer* graphLightPayload = context.GetBuffer(lightGpu);
                if (!graphColor || !graphDepth || !commands.BindViewportOutputs(*graphColor, graphDepth)) return false;
                // Nothing to draw, and then no ambient occlusion to bind either.
                if (!frame.HasValidView || frame.Instances.empty()) return true;
                commands.SetGraphicsPipeline(*m_Pipeline); if (!textureTable || !graphLightPayload || !graphShadow || !commands.BindGraphicsSampledTextureTable(*textureTable) || !commands.BindGraphicsSampledTextures(ReceiverTextures(*graphShadow, ambientOcclusion)) || !commands.BindGraphicsReadOnlyStructuredBuffer(*graphLightPayload)) return false; commands.SetGraphicsConstantBuffer(1, *skyConstants->Buffer); commands.SetViewport({ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f }); commands.SetScissorRect({ 0, 0, static_cast<int>(width), static_cast<int>(height) });
                for (const SceneMeshDraw& draw : draws) { commands.SetVertexBuffer(0, *draw.Bundle->VertexBuffer); commands.SetIndexBuffer(*draw.Bundle->IndexBuffer, RHI::IndexFormat::Uint32); commands.SetGraphicsConstantBuffer(0, *constantBufferSet->Allocations[draw.ConstantIndex].Buffer); commands.DrawIndexed(draw.Primitive.IndexCount, 1, draw.Primitive.FirstIndex, draw.Primitive.BaseVertex, 0); ++frame.IssuedDrawCount; }
                return true;
            });
            RenderGraph::PassHandle lastMaterialPass = rasterPass;
            if (!transparentDraws.empty())
            {
                const RenderGraph::PassHandle transparencyPass = graph->AddPass(
                    "Scene Viewport Graph Transparency", RHI::QueueType::Graphics);
                lastMaterialPass = transparencyPass;
                graph->AddWrite(transparencyPass, hdrColor, RHI::ResourceState::RenderTarget);
                graph->AddRead(transparencyPass, depth, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
                graph->AddRead(transparencyPass, lightGpu, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
                graph->AddRead(transparencyPass, shadowDepth, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
                if (ambientOcclusion)
                    graph->AddRead(transparencyPass, visibility, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
                graph->SetPassCallback(transparencyPass, [this, ambientOcclusion, pass = m_Transparency, textureTable, hdrColor, depth,
                    shadowDepth, lightGpu, width, height, &frame, skyConstants, transparentDraws](RenderGraph::ExecutionContext& context)
                {
                    frame.IssuedDrawCount += static_cast<u32>(transparentDraws.size());
                    return RecordSceneTransparency(context.GetCommandList(), pass, { context.GetTexture(hdrColor),
                        context.GetTexture(depth), textureTable, ReceiverTextures(*context.GetTexture(shadowDepth), ambientOcclusion), context.GetBuffer(lightGpu),
                        skyConstants->Buffer.get(), width, height }, transparentDraws);
                });
            }
            RenderGraph::ResourceHandle toneMapOutput = color;
            if (edgeCleanup)
            {
                RHI::TextureDescription description = edgeCleanup->GetInput()->GetDescription();
                if (!m_Device->QueryResourceState(edgeCleanup->GetInput(), description.InitialState))
                    return false;
                toneMapOutput = graph->AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            }
            RenderGraph::PassHandle exposurePass;
            if (m_Exposure.IsMetering())
            {
                exposurePass = graph->AddPass(
                    "Scene Viewport Graph Exposure Metering", RHI::QueueType::Graphics);
                graph->AddRead(exposurePass, hdrColor,
                    RHI::ResourceState::ShaderResource, RHI::ShaderStage::Compute);
                graph->SetPassCallback(exposurePass, [this, hdrColor](RenderGraph::ExecutionContext& context)
                {
                    RHI::Texture* graphHdr = context.GetTexture(hdrColor);
                    return graphHdr && m_Exposure.Record(context.GetCommandList(), *graphHdr);
                });
            }
            const RenderGraph::PassHandle toneMapPass = graph->AddPass("Scene Viewport Graph Tone Map", RHI::QueueType::Graphics);
            graph->AddRead(toneMapPass, hdrColor, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
            graph->AddWrite(toneMapPass, toneMapOutput, RHI::ResourceState::RenderTarget);
            graph->SetPassCallback(toneMapPass, [this, hdrColor, toneMapOutput,
                width, height, toneMapConstants](RenderGraph::ExecutionContext& context)
            {
                RHI::Texture* graphHdr = context.GetTexture(hdrColor);
                RHI::Texture* graphColor = context.GetTexture(toneMapOutput);
                return graphHdr && graphColor && m_ToneMap.Record(
                    context.GetCommandList(), *graphHdr, *graphColor, width, height, *toneMapConstants, m_Exposure.GetToneMapConstants());
            });
            if (edgeCleanup)
            {
                // Before the overlay, so the selection outline is not filtered.
                const RenderGraph::PassHandle cleanupPass = graph->AddPass(
                    "Scene Viewport Graph Spatial Antialiasing", RHI::QueueType::Graphics);
                graph->AddRead(cleanupPass, toneMapOutput,
                    RHI::ResourceState::ShaderResource, RHI::ShaderStage::Compute);
                graph->AddWrite(cleanupPass, color, RHI::ResourceState::UnorderedAccess);
                graph->SetPassCallback(cleanupPass,
                    [edgeCleanup, color](RenderGraph::ExecutionContext& context)
                {
                    RHI::Texture* graphColor = context.GetTexture(color);
                    return graphColor && edgeCleanup->Record(context.GetCommandList(), *graphColor);
                });
            }
            if (debugOverlayConstants)
            {
                const RenderGraph::PassHandle debugOverlayPass = graph->AddPass(
                    "Scene Debug Overlay", RHI::QueueType::Graphics);
                // The raster depth is sampled, so the pass declares a depth read
                // (DepthWrite to ShaderResource transition) and no depth write.
                // Color is blended over the tone-mapped result: the write
                // declaration orders it after the tone-map pass.
                graph->AddRead(debugOverlayPass, depth,
                    RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
                graph->AddWrite(debugOverlayPass, color,
                    RHI::ResourceState::RenderTarget);
                graph->SetPassCallback(debugOverlayPass,
                    [this, depth, color, width, height,
                        debugOverlayConstants](RenderGraph::ExecutionContext& context)
                {
                    RHI::Texture* graphDepth = context.GetTexture(depth);
                    RHI::Texture* graphOutput = context.GetTexture(color);
                    return graphDepth && graphOutput && m_DebugOverlay.Record(
                        context.GetCommandList(), *graphDepth, *graphOutput,
                        width, height, *debugOverlayConstants);
                });
            }
            const RenderGraph::PassHandle handoffPass = graph->AddPass("Scene Viewport Graph Output Handoff", RHI::QueueType::Graphics);
            graph->AddRead(handoffPass, color, RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
            graph->SetPassCallback(handoffPass, [color](RenderGraph::ExecutionContext& context) { return context.GetTexture(color) != nullptr; });
            graph->SetPassWorkerRecordingEligible(handoffPass);
            const RenderGraph::CompileResult compiled = graph->Compile();
            const ApplicationCommandLineArgs& args = Application::Get().GetSpecification().CommandLineArgs;
            RenderGraph::ExecuteOptions executeOptions;
            executeOptions.RecordingMode = args.HasFlag("--frame-task-single-thread")
                ? FrameTaskExecutionMode::DeterministicSingleThread : FrameTaskExecutionMode::Parallel;
            const bool timestampCaptureRequested = args.HasFlag("--renderer-gpu-timestamps")
                || args.HasFlag("--scene-viewport-render-graph-smoke") || args.HasFlag("--frame-pacing-benchmark");
            executeOptions.EnableTimestampScopes = timestampCaptureRequested
                && !args.HasFlag("--renderer-disable-gpu-timestamps")
                && m_Device->GetCapabilities().GetFeature(RHI::DeviceFeature::Timestamps).IsUsable();
            const RenderGraph::ExecuteResult executed = graph->BindTexture(hdrColor, *m_HdrColor)
                && graph->BindTexture(color, *m_Color) && graph->BindTexture(depth, *m_Depth)
                && graph->BindTexture(shadowDepth, *m_ShadowDepth)
                && (!ambientOcclusion || m_AmbientOcclusion.BindToGraph(*graph))
                && (!edgeCleanup || graph->BindTexture(toneMapOutput, *edgeCleanup->GetInput()))
                && graph->BindBuffer(lightStaging, *lightPayload->Staging) && graph->BindBuffer(lightGpu, *lightPayload->Gpu)
                ? graph->Execute(*m_Device, compiled, executeOptions) : RenderGraph::ExecuteResult {};
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("RenderGraphRecordingV1 backend=Vulkan mode=", executeOptions.RecordingMode == FrameTaskExecutionMode::Parallel ? "worker" : "inline", " workerPasses=", executed.WorkerRecordedPassCount, " overlap=", executed.WorkerRecordingOverlapObserved ? "yes" : "no", " submitted=", executed.AcceptedPassCount, " result=", executed.Success ? "pass" : "fail");
            const bool exposureMetered = m_Exposure.IsMetering();
            m_Exposure.Submitted(compiled, executed, exposurePass);
            std::optional<RHI::CompletionToken> materialTextureToken;
            const auto compiledRaster = std::find_if(compiled.Passes.begin(), compiled.Passes.end(),
                [lastMaterialPass](const RenderGraph::CompiledPass& pass)
                {
                    return pass.Pass.Index == lastMaterialPass.Index;
                });
            if (compiledRaster != compiled.Passes.end())
            {
                const size_t rasterIndex = static_cast<size_t>(
                    std::distance(compiled.Passes.begin(), compiledRaster));
                if (rasterIndex < executed.Completions.size())
                    materialTextureToken = executed.Completions[rasterIndex];
            }
            if (!executed.Completions.empty())
            {
                if (materialTextureToken && !usedTextureHandles.empty())
                {
                    std::string textureRetentionError;
                    if (!m_TextureRuntime->RetainAcceptedFrame(
                        *materialTextureToken, usedTextureHandles, textureRetentionError))
                    { Log::Error("Vulkan Scene viewport could not retain material textures: ", textureRetentionError); m_Device->WaitIdle(); return false; }
                }
                std::string retentionError;
                std::vector<Ref<void>> payloads { constantBufferSet, skyConstants,
                    toneMapConstants, lightPayload, shadowFrame };
                if (occlusionConstants)
                    payloads.emplace_back(occlusionConstants);
                if (debugOverlayConstants)
                    payloads.emplace_back(debugOverlayConstants);
                for (const SceneMeshDraw& draw : draws) payloads.emplace_back(std::const_pointer_cast<MeshGpuResourceBundle>(draw.Bundle));
                for (const SceneTransparentDraw& draw : transparentDraws)
                    payloads.emplace_back(std::const_pointer_cast<MeshGpuResourceBundle>(draw.Mesh.Bundle));
                if (!m_SubmittedGraphFrames.Retain(snapshot.FrameIndex, std::move(graph), compiled, executed,
                    std::move(payloads), &retentionError))
                {
                    Log::Error("Vulkan Scene viewport could not retain an accepted RenderGraph submission: ", retentionError);
                    m_Device->WaitIdle();
                    if (materialTextureToken && m_TextureRuntime
                        && m_TextureRuntime->HasRetainedFrame(*materialTextureToken))
                    {
                        std::string ignoredTextureRetirementError;
                        m_TextureRuntime->Retire(
                            *materialTextureToken, ignoredTextureRetirementError);
                    }
                    return false;
                }
            }
            if (!executed.Success) { Log::Error("Vulkan Scene viewport render graph failed: ", executed.Error); return false; }
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("SceneMeshGpuIntegrationV1 backend=Vulkan snapshot=pass resolver=pass cache=pass indexFormat=UInt32 baseVertex=0 instances=", frame.Instances.size(), " draws=", drawCount, " constants=per-instance retained=gpu-retirement result=pass");
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke") && !usedTextureHandles.empty()) Log::Info("SceneMaterialTextureIntegrationV1 backend=Vulkan material=immutable texture=sRGB-base-color sampler=declared table=bound mips=implicit fallbacks=semantic retained=exact-raster-token result=pass");
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("ProductionRenderGraphRetirementV1 backend=Vulkan frame=", snapshot.FrameIndex, " passes=", executed.AcceptedPassCount, " cpuWaitBetween=no pending=", m_SubmittedGraphFrames.GetPendingCount(), " result=pass");
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("ClusteredLightGridV1 backend=Vulkan tiles=", frame.LightGrid.TileCountX, "x", frame.LightGrid.TileCountY, " depthSlices=", frame.LightGrid.DepthSliceCount, " lights=", frame.LightGrid.Lights.size(), " global=", frame.LightGrid.GlobalLightIndices.size(), " localReferences=", frame.LightGrid.LocalLightIndices.size(), " overflow=", frame.LightGrid.OverflowedLocalLightReferences, " storage=bounded-csr result=pass");
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("ScenePhotometricLightPublicationV2 backend=Vulkan directional=", directionalLightCount, " local=", localLightCount, " directionalUnit=", directionalLightCount > 0 ? "lux" : "none", " localUnit=", localLightCount > 0 ? "lm" : "none", " snapshot=typed grid=typed effectiveExposureEV100=", EffectiveExposureEV100(colorSettings), " exposureScale=", ManualExposureScale(colorSettings), " shaderConsumption=production-PSMain result=pass");
            if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke")) Log::Info("SceneShadowMapV1 backend=Vulkan light=", shadowFrame->PrimaryLightEntity, " resolution=", shadowFrame->Resolution, " stabilization=texel-snapped filter=", m_Settings.ShadowFilterTexels, "x", m_Settings.ShadowFilterTexels, "-pcf casters=", shadowFrame->Casters.size(), " opaque=", shadowFrame->OpaqueCasterCount, " masked=", shadowFrame->AlphaTestedCasterCount, " conservativeError=", shadowFrame->ConservativeErrorCasterCount, " componentExcluded=", shadowFrame->ComponentExcludedCount, " blendExcluded=", shadowFrame->BlendExcludedCount, " receiverExclusions=deferred graphLabel=Scene-Primary-Directional-Shadow-Map result=pass");
            if (args.HasFlag("--scene-viewport-render-graph-smoke")
                || args.HasFlag("--scene-sky-atmosphere-smoke"))
                Log::Info("SceneSkyAtmosphereV1 backend=Vulkan model=Hillaire2020 enabled=",
                    frame.SkyAtmosphere.Enabled ? "yes" : "no", " sunEntity=",
                    frame.SkyAtmosphere.SunEntity, " sunLightIndex=",
                    frame.SkyAtmosphere.SunLightIndex, " turbidity=",
                    frame.SkyAtmosphere.Settings.Turbidity, " groundAlbedo=",
                    frame.SkyAtmosphere.Settings.GroundColor.Y, " angularRadiusDegrees=",
                    frame.SkyAtmosphere.Settings.SunAngularRadiusDegrees,
                    " skyDome=procedural-fullscreen diffuseIrradiance=first-order-zonal graphLabel=Scene-Sky-Atmosphere result=pass");
            const bool comparisonRequested = Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke");
            if (comparisonRequested)
            {
                std::vector<std::string_view> expectedPassNames {
                    "Scene Light Payload Copy",
                    "Scene Primary Directional Shadow Map",
                    "Scene Viewport Graph Clear",
                    "Scene Sky Atmosphere",
                    "Scene Viewport Graph Raster"
                };
                if (ambientOcclusion)
                    expectedPassNames.insert(expectedPassNames.begin() + 2, { "Scene Ambient Occlusion Geometry",
                        "Scene Ambient Occlusion", "Scene Ambient Occlusion Denoise" });
                if (!transparentDraws.empty())
                    expectedPassNames.emplace_back("Scene Viewport Graph Transparency");
                if (exposureMetered)
                    expectedPassNames.emplace_back("Scene Viewport Graph Exposure Metering");
                expectedPassNames.emplace_back("Scene Viewport Graph Tone Map");
                if (edgeCleanup)
                    expectedPassNames.emplace_back("Scene Viewport Graph Spatial Antialiasing");
                if (debugOverlayConstants)
                    expectedPassNames.emplace_back("Scene Debug Overlay");
                expectedPassNames.emplace_back(
                    "Scene Viewport Graph Output Handoff");
                bool topologyMatches = compiled.Success && executed.Success
                    && compiled.Passes.size() == expectedPassNames.size()
                    && executed.AcceptedPassCount
                        == static_cast<u32>(expectedPassNames.size());
                for (size_t index = 0;
                    topologyMatches && index < expectedPassNames.size(); ++index)
                {
                    topologyMatches = compiled.Passes[index].DebugName
                        == expectedPassNames[index];
                }
                if (!topologyMatches)
                {
                    std::string actualPassNames;
                    for (const RenderGraph::CompiledPass& pass : compiled.Passes)
                    {
                        if (!actualPassNames.empty())
                            actualPassNames += ",";
                        actualPassNames += pass.DebugName;
                    }
                    Log::Error("SceneViewportRenderGraphV1 backend=Vulkan passes=",
                        compiled.Passes.size(), " labels=", actualPassNames,
                        " execution=fail reference=direct comparator=not-run accepted=",
                        executed.AcceptedPassCount, " expectedPasses=",
                        expectedPassNames.size());
                    return false;
                }
                RHI::TextureDescription referenceColorDescription = m_Color->GetDescription(); referenceColorDescription.DebugName = "Scene Viewport Bootstrap Reference Color";
                RHI::TextureDescription referenceHdrDescription = m_HdrColor->GetDescription(); referenceHdrDescription.DebugName = "Scene Viewport Bootstrap Reference Linear HDR";
                RHI::TextureDescription referenceDepthDescription = m_Depth->GetDescription(); referenceDepthDescription.DebugName = "Scene Viewport Bootstrap Reference Depth";
                RHI::TextureDescription referenceShadowDescription = m_ShadowDepth->GetDescription(); referenceShadowDescription.DebugName = "Scene Viewport Bootstrap Reference Shadow Depth";
                Scope<RHI::Texture> referenceHdr = m_Device->CreateTexture(referenceHdrDescription);
                Scope<RHI::Texture> referenceColor = m_Device->CreateTexture(referenceColorDescription);
                Scope<RHI::Texture> referenceDepth = m_Device->CreateTexture(referenceDepthDescription);
                Scope<RHI::Texture> referenceShadow = m_Device->CreateTexture(referenceShadowDescription);
                RHI::TextureReadback graphReadback, referenceReadback;
                const bool referenceRendered = referenceHdr && referenceColor && referenceDepth
                    && referenceShadow
                    && RecordBootstrapReference(*referenceHdr,
                        *referenceColor, *referenceDepth,
                        width, height, clear,
                        frame, constants, draws, shadowDraws, transparentDraws, lightPayload,
                        *referenceShadow, *skyConstants, *toneMapConstants,
                        edgeCleanup, debugOverlayConstants);
                const bool readBack = referenceRendered && ReadbackGraphOutput(*m_Color, graphReadback) && m_Device->ReadbackTexture(*referenceColor, referenceReadback);
                const bool equivalent = readBack && graphReadback.Extent.Width == referenceReadback.Extent.Width && graphReadback.Extent.Height == referenceReadback.Extent.Height
                    && graphReadback.RowPitchBytes == referenceReadback.RowPitchBytes && graphReadback.Data == referenceReadback.Data;
                Log::Info("SceneViewportRenderGraphV1 backend=Vulkan passes=",
                    compiled.Passes.size(),
                    " labels=light-payload-copy,primary-directional-shadow-map,",
                    ambientOcclusion ? "ambient-occlusion-geometry,ambient-occlusion,ambient-occlusion-denoise," : "",
                    "clear,sky-atmosphere,raster,",
                    transparentDraws.empty() ? "" : "transparency,",
                    exposureMetered ? "exposure-metering," : "", "tone-map,",
                    edgeCleanup ? "spatial-antialiasing," : "",
                    debugOverlayConstants ? "debug-overlay," : "",
                    "output-handoff execution=pass reference=direct comparator=exact-byte-",
                    equivalent ? "pass" : "fail", " size=", width, "x", height,
                    " bytes=", graphReadback.Data.size());
                Log::Info("SceneColorPipelineV2 backend=Vulkan sceneLinear=pre-exposed-finite-RGBA16F exposurePlacement=before-storage toneMapExposure=none finiteClamp=65504 manualExposureEV100=", projectColorSettings.ManualExposureEV100,
                    " exposureMode=", ToString(projectColorSettings.ExposureMode),
                    " effectiveExposureEV100=", EffectiveExposureEV100(colorSettings),
                    " exposureScale=", ManualExposureScale(colorSettings),
                    " toneMap=Khronos-PBR-Neutral postToneMapSaturation=", colorSettings.PostToneMapSaturation,
                    " postToneMapContrast=", colorSettings.PostToneMapContrast,
                    " output=sRGB-encoded-RGBA8 result=", equivalent ? "pass" : "fail");
                if (!equivalent) return false;
            }
            std::string lightPayloadCommitError;
            if (!m_LightPayloadPublication.Commit(lightPayload, lightPayloadCommitError))
            {
                Log::Error("Vulkan Scene viewport could not commit its accepted light payload: ",
                    lightPayloadCommitError);
                return false;
            }
            Renderer::PublishSceneRasterFrame(std::move(frame));
            if (!comparisonRequested && args.HasFlag("--renderer-frame-trace") && !args.HasFlag("--frame-pacing-benchmark"))
                Log::Trace("Scene viewport graph rendered without the smoke-only bootstrap comparator");
            return true;
        }

        bool ReadbackColor(RHI::TextureReadback& readback) const
        {
            if (!m_Device || !m_Color || !m_Device->ReadbackTexture(*m_Color, readback))
                return false;
            m_Exposure.PublishShown();
            return true;
        }
        bool ReadbackHdr(RHI::TextureReadback& readback)
        {
            if (!m_Device || !m_HdrColor)
                return false;
            if (m_Settings.SampleCount == 1)
                return ReadbackGraphOutput(*m_HdrColor, readback);
            // The oracles read one linear value per pixel: the mean of its samples.
            RHI::TextureDescription description = m_HdrColor->GetDescription();
            description.DebugName = "Vulkan Scene Viewport Resolved HDR Readback";
            description.SampleCount = 1;
            Scope<RHI::Texture> resolved = m_Device->CreateTexture(description);
            Scope<RHI::CommandList> commands = m_Device->CreateCommandList(
                RHI::QueueType::Graphics, "Scene Viewport HDR Readback Resolve");
            return resolved && commands && commands->Begin()
                && commands->ResolveTexture(*resolved, *m_HdrColor)
                && commands->End() && m_Device->SubmitAndWait(*commands)
                && ReadbackGraphOutput(*resolved, readback);
        }
        void Shutdown()
        {
            if (m_Device) m_Device->WaitIdle();
            if (m_TextureRuntime) m_TextureRuntime->ReleaseAfterDeviceIdle();
            m_TextureRuntime.reset();
            m_SubmittedGraphFrames.ReleaseAfterDeviceIdle();
            m_LightPayloadPublication.ClearAfterDeviceIdle();
            m_MeshResourceCache.Clear();
            m_FrameConstantBuffers = {};
            m_SkyAtmosphere.Shutdown();
            m_ToneMap.Shutdown();
            m_Exposure.ReleaseAfterDeviceIdle();
            m_DebugOverlay.Shutdown();
            m_Transparency = {};
            m_EdgeCleanup.Shutdown();
            m_HdrColor.reset(); m_Color.reset();
            m_Depth.reset(); m_ShadowDepth.reset();
            m_ShadowPipeline.reset(); m_Pipeline.reset();
            m_ShadowPixelShader.reset(); m_ShadowVertexShader.reset();
            m_PixelShader.reset(); m_VertexShader.reset(); m_Device = nullptr;
        }
        RHI::Device* m_Device = nullptr; MeshGpuResourceCache m_MeshResourceCache { 32 };
        u32 m_TextureTableCapacity = 0;
        // What runs, and the resolved request it came from. They differ when
        // edge cleanup could not start.
        SceneRenderingSettings m_Settings;
        std::optional<SceneRenderingSettings> m_AppliedRequest;
        SpatialAntialiasingPass m_EdgeCleanup;
        SceneAmbientOcclusionPass m_AmbientOcclusion;
        Scope<TextureRuntimePublication> m_TextureRuntime;
        SkyAtmospherePass m_SkyAtmosphere;
        ToneMapPass m_ToneMap;
        SceneExposurePass m_Exposure;
        SceneDebugOverlayPass m_DebugOverlay;
        Scope<RHI::Shader> m_VertexShader, m_PixelShader;
        Scope<RHI::Shader> m_ShadowVertexShader, m_ShadowPixelShader;
        Scope<RHI::Pipeline> m_Pipeline, m_ShadowPipeline;
        SceneTransparencyPass m_Transparency;
        Scope<RHI::Texture> m_HdrColor, m_Color, m_Depth, m_ShadowDepth;
        SubmittedRenderGraphFrameOwner m_SubmittedGraphFrames;
        SceneLightPayloadPublication m_LightPayloadPublication;
        std::array<Ref<ConstantBufferSet>, SubmittedRenderGraphFrameOwner::Capacity> m_FrameConstantBuffers;
        u32 m_Width = 0, m_Height = 0; u64 m_OutputGeneration = 0;
    };

    NVRHIVulkanViewportSceneRenderer::NVRHIVulkanViewportSceneRenderer() = default;
    NVRHIVulkanViewportSceneRenderer::~NVRHIVulkanViewportSceneRenderer() { Shutdown(); }
    bool NVRHIVulkanViewportSceneRenderer::Initialize(RHI::Device* device) { m_Impl = CreateScope<Impl>(); if (m_Impl->Initialize(device, "PSMain")) return true; m_Impl.reset(); return false; }
    bool NVRHIVulkanViewportSceneRenderer::InitializeSurfaceBasisProbe(RHI::Device* device) { m_Impl = CreateScope<Impl>(); if (m_Impl->Initialize(device, "PSSurfaceBasisMaterialProbe")) return true; m_Impl.reset(); return false; }
    bool NVRHIVulkanViewportSceneRenderer::InitializeLightPayloadProbe(RHI::Device* device) { m_Impl = CreateScope<Impl>(); if (m_Impl->Initialize(device, "PSLightPayloadProbe")) return true; m_Impl.reset(); return false; }
    void NVRHIVulkanViewportSceneRenderer::Shutdown() { if (m_Impl) { m_Impl->Shutdown(); m_Impl.reset(); } }
    bool NVRHIVulkanViewportSceneRenderer::RenderCurrentSnapshot(u32 width, u32 height, const ClearColor& clearColor)
    {
        const std::shared_ptr<const SceneRenderSnapshot> snapshot = Renderer::GetSceneRenderSnapshot();
        const std::shared_ptr<const SceneRasterFrame> prepared = Renderer::GetPreparedSceneRasterFrame();
        if (!snapshot || !prepared || prepared->SnapshotFrameIndex != snapshot->FrameIndex) return false;
        return Render(*snapshot, width, height, clearColor);
    }
    bool NVRHIVulkanViewportSceneRenderer::Render(const SceneRenderSnapshot& snapshot, u32 width, u32 height, const ClearColor& clearColor)
    {
        do
        {
            if (!m_Impl || !m_Impl->Render(snapshot, width, height, clearColor))
                return false;
        } while (m_Impl->m_Exposure.SettleFrame(*m_Impl->m_Device));
        return true;
    }
    bool NVRHIVulkanViewportSceneRenderer::ReadbackColor(RHI::TextureReadback& readback) const { return m_Impl && m_Impl->ReadbackColor(readback); }
    bool NVRHIVulkanViewportSceneRenderer::ReadbackHdr(RHI::TextureReadback& readback) { return m_Impl && m_Impl->ReadbackHdr(readback); }
    u64 NVRHIVulkanViewportSceneRenderer::GetOutputGeneration() const { return m_Impl ? m_Impl->m_OutputGeneration : 0; }
    u32 NVRHIVulkanViewportSceneRenderer::GetOutputWidth() const { return m_Impl ? m_Impl->m_Width : 0; }
    u32 NVRHIVulkanViewportSceneRenderer::GetOutputHeight() const { return m_Impl ? m_Impl->m_Height : 0; }
    ToneMapPassConstantCacheDiagnostics NVRHIVulkanViewportSceneRenderer::GetToneMapConstantCacheDiagnostics() const
    {
        return m_Impl ? m_Impl->m_ToneMap.GetConstantCacheDiagnostics() : ToneMapPassConstantCacheDiagnostics {};
    }
    SceneLightPayloadPublicationDiagnostics NVRHIVulkanViewportSceneRenderer::GetLightPayloadPublicationDiagnostics() const
    {
        return m_Impl ? m_Impl->m_LightPayloadPublication.GetDiagnostics()
            : SceneLightPayloadPublicationDiagnostics {};
    }
    RHI::NVRHIVulkanTextureNativeHandles NVRHIVulkanViewportSceneRenderer::GetOutputNativeHandles() const
    {
        return m_Impl && m_Impl->m_Color ? RHI::GetNVRHIVulkanTextureNativeHandles(*m_Impl->m_Color) : RHI::NVRHIVulkanTextureNativeHandles {};
    }
#endif
}
