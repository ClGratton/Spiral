#include "Engine/Renderer/SceneAmbientOcclusionPass.h"

#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <filesystem>

namespace Engine
{
    namespace
    {
        constexpr std::array<const char*, 3> kPassNames {
            "Scene Ambient Occlusion Geometry", "Scene Ambient Occlusion", "Scene Ambient Occlusion Denoise" };
        // Must match OcclusionBorder in AmbientOcclusion.hlsl.
        constexpr u32 kOcclusionBorder = 3;

        // The surface and its normal, the depth buffer, the noisy share, and the share with its depth.
        constexpr std::array<RHI::Format, 4> kTextureFormats { RHI::Format::R32G32Float, RHI::Format::D32Float,
            RHI::Format::R8Unorm, RHI::Format::R16G16Float };

        // Surfaces outside the picture darken what is inside: an eighth of the size on every side.
        u32 GuardBand(u32 size) { return std::max((size + 7) / 8, kOcclusionBorder); }

        bool CreateWrittenBuffer(RHI::Device& device, const char* name, RHI::BufferUsage usage,
            const void* bytes, size_t byteCount, u32 stride, Scope<RHI::Buffer>& output)
        {
            RHI::BufferDescription description;
            description.DebugName = name;
            description.SizeBytes = byteCount;
            description.StrideBytes = stride;
            description.Usage = usage;
            description.CpuAccess = RHI::BufferCpuAccess::Write;
            output = device.CreateBuffer(description);
            void* mapped = output ? output->Map() : nullptr;
            if (!mapped)
                return false;
            std::memcpy(mapped, bytes, byteCount);
            output->Unmap();
            return true;
        }

        PortableShaderRequest MakeRequest(const ShaderSourceFile& source, RHI::ShaderStage stage, size_t pass, u32 capacity)
        {
            PortableShaderRequest request;
            request.SourceName = source.ResolvedPath.string();
            request.Source = source.Source;
            request.EntryPoint = stage == RHI::ShaderStage::Vertex ? "VSMain" : "PSMain";
            request.Stage = stage;
#ifdef _WIN32
            request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
            request.DownstreamCompilerPackageHash = GE_DXC_PACKAGE_SHA256;
#else
            request.Targets = { PortableShaderTarget::Spirv };
#endif
            request.CompilerIdentity = "Slang";
            request.CompilerVersion = "2026.13.1";
            request.CompilerPackageHash = GE_SLANG_PACKAGE_SHA256;
            request.Defines = { "GE_AMBIENT_OCCLUSION_PASS=" + std::to_string(pass),
                "GE_READ_ONLY_TEXTURE_CAPACITY=" + std::to_string(capacity) };
            if (pass == 0)
            {
                request.ExpectedLayout = {
                    { "ViewportConstants", 'b', 0, 0, stage, "ConstantBuffer", "struct{ViewProjection:float32x4x4:row-major@0,NormalTransform:float32x4x4:row-major@64,BaseColorAndAlphaCutoff:float32x4@128,EmissiveAndStrength:float32x4@144,SurfaceFactors:float32x4@160,CallistoFactors:float32x4@176,TextureIndices0:uint32x4@192,TextureIndices1:uint32x4@208,TextureState:uint32x4@224,MaterialState:uint32x4@240,ModelView:float32x4x4:row-major@256,NormalViewTransform:float32x4x4:row-major@320,ShadowViewProjection:float32x4x4:row-major@384,ShadowParameters:float32x4@448,ShadowState:uint32x4@464,SkyIrradianceUpper:float32x4@480,SkyIrradianceLower:float32x4@496}", 1, 512, 0, 0 },
                    { "ReadOnlySamplers", 's', 0, 1, stage, "SamplerState", "sampler", capacity, 0, 0, 0 },
                    { "ReadOnlyTextures", 't', 0, 1, stage, "Texture2D", "float32x4", capacity, 0, 1, 4 }
                };
                if (stage == RHI::ShaderStage::Vertex)
                    request.ExpectedVertexInputs = {
                        { "Position", "POSITION", 0, 0, "float32x3", 12, 1, 3 },
                        { "Normal", "NORMAL", 0, 1, "float32x3", 12, 1, 3 },
                        { "Color", "COLOR", 0, 2, "float32x3", 12, 1, 3 },
                        { "UV", "TEXCOORD", 0, 3, "float32x2", 8, 1, 2 },
                        { "Tangent", "TANGENT", 0, 4, "float32x4", 16, 1, 4 }
                    };
                return request;
            }
            if (stage == RHI::ShaderStage::Vertex)
                request.ExpectedVertexInputs = {{ "position", "POSITION", 0, 0, "float32x3", 12, 1, 3 }};
            request.ExpectedLayout = {
                { "AmbientOcclusionConstants", 'b', 0, 0, stage, "ConstantBuffer",
                    "struct{ProjectionAndExtent:float32x4@0,RadiusStrengthAndGuard:float32x4@16,Samples:uint32x4@32}", 1, 48, 0, 0 },
                { "SourceSampler", 's', 0, 2, stage, "SamplerState", "sampler", 1, 0, 0, 0 }
            };
            if (pass == 2)
                request.ExpectedLayout.push_back({ "OcclusionTexture", 't', 0, 2, stage, "Texture2D", "float32", 1, 0, 1, 1 });
            request.ExpectedLayout.push_back({ "GeometryTexture", 't', pass == 2 ? 1u : 0u, 2, stage, "Texture2D", "float32x2", 1, 0, 1, 2 });
            return request;
        }
    }

    bool SceneAmbientOcclusionPass::Initialize(RHI::Device& device, u32 textureTableCapacity)
    {
        Shutdown();
        m_Device = &device;
        const ShaderSourceFile source = ShaderLibrary::LoadSource("Engine/Shaders/AmbientOcclusion.hlsl", "Scene ambient occlusion");
        if (source.Status != ShaderSourceStatus::Loaded)
            return false;
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        const bool d3d12 = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHID3D12;
        for (size_t pass = 0; pass < m_Pipelines.size(); ++pass)
        {
            for (size_t stageIndex = 0; stageIndex < 2; ++stageIndex)
            {
                const PortableShaderRequest request = MakeRequest(source,
                    stageIndex == 0 ? RHI::ShaderStage::Vertex : RHI::ShaderStage::Pixel, pass, textureTableCapacity);
                const PortableShaderPackage package = compiler.Compile(request);
                std::string error;
                if (!PortableShaderContract::ValidatePackage(request, package, error))
                {
                    for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                        Log::Error(kPassNames[pass], " shader diagnostic: ", diagnostic.Message);
                    Log::Error(kPassNames[pass], " shader package validation failed: ", error);
                    Shutdown();
                    return false;
                }
                RHI::ShaderDescription description;
                description.DebugName = std::string(kPassNames[pass]) + (stageIndex == 0 ? " VS" : " PS");
                description.SourceName = request.SourceName;
                description.EntryPoint = d3d12 ? request.EntryPoint : "main";
                description.Stage = request.Stage;
                description.BinaryFormat = d3d12 ? RHI::ShaderBinaryFormat::Dxil : RHI::ShaderBinaryFormat::Spirv;
                description.Binary = d3d12 ? package.Dxil : package.Spirv;
                description.Reflection = package.Reflection;
                m_Shaders[pass * 2 + stageIndex] = device.CreateShader(description);
            }
            RHI::PipelineDescription pipeline;
            pipeline.DebugName = kPassNames[pass];
            pipeline.VertexShader = m_Shaders[pass * 2].get();
            pipeline.PixelShader = m_Shaders[pass * 2 + 1].get();
            pipeline.ConstantBufferBindings = {{ 0, 0, RHI::ShaderStage::AllGraphics }};
            pipeline.RasterCullMode = RHI::CullMode::None;
            pipeline.ColorFormat = kTextureFormats[pass == 0 ? Geometry : pass == 1 ? Occlusion : Visibility];
            pipeline.DepthFormat = RHI::Format::Unknown;
            if (pass == 0)
            {
                pipeline.VertexInputs = {
                    { "POSITION", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Position) },
                    { "NORMAL", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Normal) },
                    { "COLOR", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Color) },
                    { "TEXCOORD", 0, RHI::Format::R32G32Float, 0, offsetof(MeshArtifactVertex, UV) },
                    { "TANGENT", 0, RHI::Format::R32G32B32A32Float, 0, offsetof(MeshArtifactVertex, Tangent) }
                };
                pipeline.VertexStrideBytes = sizeof(MeshArtifactVertex);
                pipeline.SampledTextureTable = RHI::SampledTextureTableBinding { textureTableCapacity };
                pipeline.DepthFormat = RHI::Format::D32Float;
                pipeline.DepthTestEnable = true;
                pipeline.DepthWriteEnable = true;
            }
            else
            {
                pipeline.VertexInputs = {{ "POSITION", 0, RHI::Format::R32G32B32Float, 0, 0 }};
                pipeline.VertexStrideBytes = 3 * sizeof(float);
                pipeline.FixedSampledTexture = RHI::FixedSampledTextureBinding {};
                pipeline.FixedSampledTexture->PointSampling = true;
                pipeline.FixedSampledTexture->TextureCount = static_cast<u32>(pass);
            }
            m_Pipelines[pass] = pipeline.VertexShader && pipeline.PixelShader ? device.CreatePipeline(pipeline) : nullptr;
        }
        constexpr std::array<u32, 3> indices { 0, 1, 2 };
        constexpr std::array<float, 9> triangle { -1.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f, 3.0f, -1.0f, 0.0f };
        if (std::any_of(m_Pipelines.begin(), m_Pipelines.end(), [](const auto& pipeline) { return !pipeline; })
            || !CreateWrittenBuffer(device, "Ambient Occlusion Fullscreen Indices", RHI::BufferUsage::Index,
                indices.data(), sizeof(indices), sizeof(u32), m_FullscreenIndices)
            || !CreateWrittenBuffer(device, "Ambient Occlusion Fullscreen Vertices", RHI::BufferUsage::Vertex,
                triangle.data(), sizeof(triangle), 3 * sizeof(float), m_FullscreenVertices))
        {
            Shutdown();
            return false;
        }
        return true;
    }

    void SceneAmbientOcclusionPass::Shutdown()
    {
        m_Constants.reset();
        m_FullscreenIndices.reset();
        m_FullscreenVertices.reset();
        for (auto& texture : m_Textures)
            texture.reset();
        for (auto& pipeline : m_Pipelines)
            pipeline.reset();
        for (auto& shader : m_Shaders)
            shader.reset();
        m_Extent = {};
        m_Device = nullptr;
    }

    bool SceneAmbientOcclusionPass::HasSize(u32 width, u32 height) const
    {
        return m_Textures.back() && m_Extent.Width == width && m_Extent.Height == height;
    }

    bool SceneAmbientOcclusionPass::Resize(u32 width, u32 height)
    {
        if (!IsInitialized() || width == 0 || height == 0)
            return false;
        if (HasSize(width, height))
            return true;
        for (auto& texture : m_Textures)
            texture.reset();
        const RHI::Extent2D guarded { width + 2 * GuardBand(width), height + 2 * GuardBand(height) };
        const std::array<RHI::Extent2D, TextureCount> extents { guarded, guarded,
            RHI::Extent2D { width + 2 * kOcclusionBorder, height + 2 * kOcclusionBorder }, RHI::Extent2D { width, height } };
        constexpr std::array<const char*, TextureCount> names { "Scene Ambient Occlusion Surface",
            "Scene Ambient Occlusion Depth", "Scene Ambient Occlusion Noisy", "Scene Ambient Occlusion Visibility" };
        for (size_t index = 0; index < TextureCount; ++index)
        {
            RHI::TextureDescription description;
            description.DebugName = names[index];
            description.Extent = extents[index];
            description.TextureFormat = kTextureFormats[index];
            description.Usage = index == Depth ? RHI::TextureUsage::DepthStencil
                : static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget)
                    | static_cast<u32>(RHI::TextureUsage::ShaderResource) | static_cast<u32>(RHI::TextureUsage::CopySource));
            m_Textures[index] = m_Device->CreateTexture(description);
            if (!m_Textures[index])
                return false;
        }
        m_Extent = { width, height };
        return true;
    }

    Ref<RHI::Buffer> SceneAmbientOcclusionPass::AcquireConstants(const SceneRenderingSettings& settings,
        float projectionScaleX, float projectionScaleY)
    {
        // Directions and distances a pixel looks at; the 4x4 pattern multiplies both.
        const auto [slices, samples] = settings.AmbientOcclusion == SceneAmbientOcclusion::High ? std::pair { 3u, 16u }
            : settings.AmbientOcclusion == SceneAmbientOcclusion::Medium ? std::pair { 2u, 8u } : std::pair { 1u, 5u };
        const std::array<u32, 12> values {
            std::bit_cast<u32>(projectionScaleX), std::bit_cast<u32>(projectionScaleY),
            std::bit_cast<u32>(static_cast<float>(m_Extent.Width)), std::bit_cast<u32>(static_cast<float>(m_Extent.Height)),
            std::bit_cast<u32>(static_cast<float>(settings.AmbientOcclusionRadius)),
            std::bit_cast<u32>(static_cast<float>(settings.AmbientOcclusionStrength)),
            std::bit_cast<u32>(static_cast<float>(GuardBand(m_Extent.Width))),
            std::bit_cast<u32>(static_cast<float>(GuardBand(m_Extent.Height))),
            slices, samples, 0, 0 };
        if (m_Constants && values == m_ConstantValues)
            return m_Constants;
        Scope<RHI::Buffer> buffer;
        if (!m_Device || !CreateWrittenBuffer(*m_Device, "Ambient Occlusion Constants", RHI::BufferUsage::Constant,
                values.data(), sizeof(values), 256, buffer))
            return nullptr;
        m_ConstantValues = values;
        m_Constants = Ref<RHI::Buffer>(buffer.release());
        return m_Constants;
    }

    bool SceneAmbientOcclusionPass::AddToGraph(RenderGraph& graph, RHI::TextureBindingTable& table,
        Ref<RHI::Buffer> constants, DrawMeshes drawMeshes, RenderGraph::ResourceHandle& outVisibility)
    {
        for (size_t index = 0; index < TextureCount; ++index)
        {
            RHI::TextureDescription description = m_Textures[index]->GetDescription();
            if (!m_Device->QueryResourceState(m_Textures[index].get(), description.InitialState))
                return false;
            m_GraphTextures[index] = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        }
        const auto geometry = graph.AddPass(kPassNames[0], RHI::QueueType::Graphics);
        graph.AddWrite(geometry, m_GraphTextures[Geometry], RHI::ResourceState::RenderTarget);
        graph.AddWrite(geometry, m_GraphTextures[Depth], RHI::ResourceState::DepthWrite);
        graph.SetPassCallback(geometry, [this, &table, drawMeshes](RenderGraph::ExecutionContext& context)
            { return RecordGeometry(context.GetCommandList(), table, drawMeshes); });
        const auto occlusion = graph.AddPass(kPassNames[1], RHI::QueueType::Graphics);
        graph.AddRead(occlusion, m_GraphTextures[Geometry], RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
        graph.AddWrite(occlusion, m_GraphTextures[Occlusion], RHI::ResourceState::RenderTarget);
        graph.SetPassCallback(occlusion, [this, constants](RenderGraph::ExecutionContext& context)
            { return RecordOcclusion(context.GetCommandList(), *constants); });
        const auto denoise = graph.AddPass(kPassNames[2], RHI::QueueType::Graphics);
        graph.AddRead(denoise, m_GraphTextures[Geometry], RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
        graph.AddRead(denoise, m_GraphTextures[Occlusion], RHI::ResourceState::ShaderResource, RHI::ShaderStage::Pixel);
        graph.AddWrite(denoise, m_GraphTextures[Visibility], RHI::ResourceState::RenderTarget);
        graph.SetPassCallback(denoise, [this, constants](RenderGraph::ExecutionContext& context)
            { return RecordDenoise(context.GetCommandList(), *constants); });
        outVisibility = m_GraphTextures[Visibility];
        return true;
    }

    bool SceneAmbientOcclusionPass::BindToGraph(RenderGraph& graph) const
    {
        for (size_t index = 0; index < TextureCount; ++index)
            if (!graph.BindTexture(m_GraphTextures[index], *m_Textures[index]))
                return false;
        return true;
    }

    bool SceneAmbientOcclusionPass::RecordGeometry(RHI::CommandList& commands, RHI::TextureBindingTable& table,
        const DrawMeshes& drawMeshes) const
    {
        RHI::ViewportClear clear;
        clear.Color[0] = clear.Color[1] = clear.Color[2] = clear.Color[3] = 0.0f;
        if (!commands.BindViewportOutputs(GetGeometry(), &GetDepth()) || !commands.ClearViewportOutputs(clear))
            return false;
        commands.SetGraphicsPipeline(*m_Pipelines[0]);
        if (!commands.BindGraphicsSampledTextureTable(table))
            return false;
        // Larger by the inverse of the shader's ViewScale, so pixel centers coincide with the image's.
        const float width = static_cast<float>(m_Extent.Width), height = static_cast<float>(m_Extent.Height);
        commands.SetViewport({ static_cast<float>(GuardBand(m_Extent.Width)) - 0.125f * width,
            static_cast<float>(GuardBand(m_Extent.Height)) - 0.125f * height, 1.25f * width, 1.25f * height, 0.0f, 1.0f });
        const RHI::Extent2D extent = GetGeometry().GetDescription().Extent;
        commands.SetScissorRect({ 0, 0, static_cast<int>(extent.Width), static_cast<int>(extent.Height) });
        drawMeshes(commands);
        return true;
    }

    bool SceneAmbientOcclusionPass::RecordFullscreen(RHI::CommandList& commands, size_t pass, RHI::Texture& output,
        std::span<RHI::Texture* const> inputs, RHI::Buffer& constants) const
    {
        if (!commands.BindViewportOutputs(output, nullptr))
            return false;
        commands.SetGraphicsPipeline(*m_Pipelines[pass]);
        if (!commands.BindGraphicsSampledTextures(inputs))
            return false;
        const RHI::Extent2D extent = output.GetDescription().Extent;
        commands.SetViewport({ 0.0f, 0.0f, static_cast<float>(extent.Width), static_cast<float>(extent.Height), 0.0f, 1.0f });
        commands.SetScissorRect({ 0, 0, static_cast<int>(extent.Width), static_cast<int>(extent.Height) });
        commands.SetVertexBuffer(0, *m_FullscreenVertices);
        commands.SetIndexBuffer(*m_FullscreenIndices, RHI::IndexFormat::Uint32);
        commands.SetGraphicsConstantBuffer(0, constants);
        commands.DrawIndexed(3, 1, 0, 0, 0);
        return true;
    }

    bool SceneAmbientOcclusionPass::RecordOcclusion(RHI::CommandList& commands, RHI::Buffer& constants) const
    {
        const std::array<RHI::Texture*, 1> inputs { &GetGeometry() };
        return RecordFullscreen(commands, 1, GetOcclusion(), inputs, constants);
    }

    bool SceneAmbientOcclusionPass::RecordDenoise(RHI::CommandList& commands, RHI::Buffer& constants) const
    {
        const std::array<RHI::Texture*, 2> inputs { &GetOcclusion(), &GetGeometry() };
        return RecordFullscreen(commands, 2, GetVisibility(), inputs, constants);
    }
}
