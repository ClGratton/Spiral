#include "Engine/Renderer/SceneTransparency.h"

#include "Engine/Core/Log.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"

#include <algorithm>
#include <filesystem>
#include <span>
#include <string>
#include <utility>

namespace Engine
{
    std::vector<SceneTransparentDraw> TakeSceneTransparentDraws(
        const SceneRasterFrame& frame, std::vector<SceneMeshDraw>& draws)
    {
        if (frame.DebugVisualization.View != SceneDebugView::Lit)
            return {};
        const auto material = [&frame](const SceneMeshDraw& draw) -> const SceneMaterialRow&
        { return frame.MaterialRows[frame.Instances[draw.ConstantIndex].MaterialId]; };
        const auto firstTransparent = std::stable_partition(draws.begin(), draws.end(), [&](const SceneMeshDraw& draw)
        { return material(draw).IsError || !IsTransparentMaterial(material(draw).Material); });

        std::vector<std::pair<float, SceneMeshDraw>> ordered;
        for (auto draw = firstTransparent; draw != draws.end(); ++draw)
        {
            const float* m = frame.Instances[draw->ConstantIndex].ModelView.Values;
            const float* center = draw->Primitive.BoundsCenter;
            ordered.emplace_back(center[0] * m[2] + center[1] * m[6] + center[2] * m[10] + m[14], std::move(*draw));
        }
        draws.erase(firstTransparent, draws.end());
        std::stable_sort(ordered.begin(), ordered.end(),
            [](const auto& left, const auto& right) { return left.first > right.first; });

        std::vector<SceneTransparentDraw> transparent;
        for (auto& [depth, draw] : ordered)
        {
            const bool mirrored = IsMirroringTransform(frame.Instances[draw.ConstantIndex].ModelView);
            if (material(draw).Material.TwoSided)
                transparent.push_back({ draw, nullptr, !mirrored });
            transparent.push_back({ std::move(draw), nullptr, mirrored });
        }
        return transparent;
    }

    u32 CountSceneTransparencyLayers(const std::vector<SceneTransparentDraw>& draws)
    {
        u32 layers = 0;
        const SceneTransparentDraw* previous = nullptr;
        for (const SceneTransparentDraw& draw : draws)
        {
            // The two sides of a two-sided part share its triangles.
            const bool otherSide = previous && previous->Mesh.ConstantIndex == draw.Mesh.ConstantIndex
                && previous->Mesh.Primitive.FirstIndex == draw.Mesh.Primitive.FirstIndex;
            previous = &draw;
            if (!otherSide)
                layers += std::min(draw.Mesh.Primitive.IndexCount / 3, kSceneTransparencyLayers + 1);
            if (layers > kSceneTransparencyLayers)
                return kSceneTransparencyLayers + 1;
        }
        return layers;
    }

    bool SceneTransparencyPass::Create(RHI::Device& device, const RHI::PipelineDescription& opaque)
    {
        const ShaderSourceFile source = ShaderLibrary::LoadSource("Engine/Shaders/EditorViewport.hlsl", "Scene transparency");
        if (source.Status != ShaderSourceStatus::Loaded || !opaque.VertexShader || !opaque.SampledTextureTable)
            return false;
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        const bool d3d12 = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHID3D12;
        const auto createShader = [&](const char* entryPoint) -> Ref<RHI::Shader>
        {
            PortableShaderRequest request;
            request.SourceName = source.ResolvedPath.string();
            request.Source = source.Source;
            request.EntryPoint = entryPoint;
            request.Stage = RHI::ShaderStage::Pixel;
#ifdef _WIN32
            request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
            request.DownstreamCompilerPackageHash = GE_DXC_PACKAGE_SHA256;
#else
            request.Targets = { PortableShaderTarget::Spirv };
#endif
            request.CompilerIdentity = "Slang";
            request.CompilerVersion = "2026.13.1";
            request.CompilerPackageHash = GE_SLANG_PACKAGE_SHA256;
            request.Options = { "-O3" };
            request.Defines = {
                "GE_READ_ONLY_TEXTURE_CAPACITY=" + std::to_string(opaque.SampledTextureTable->Capacity),
                "GE_SCENE_PEEL_SAMPLES=" + std::to_string(opaque.SampleCount) };
            // The Scene vertex shader reads the same constants and material table.
            request.ExpectedLayout = opaque.VertexShader->GetDescription().Reflection;
            for (RHI::ShaderReflectionBinding& binding : request.ExpectedLayout)
                binding.Stages = RHI::ShaderStage::Pixel;
            request.ExpectedLayout.push_back({ "PeelDepthSampler", 's', 0, 2, RHI::ShaderStage::Pixel,
                "SamplerState", "sampler", 1, 0, 0, 0 });
            request.ExpectedLayout.push_back({ "PeelDepth", 't', 0, 2, RHI::ShaderStage::Pixel,
                opaque.SampleCount > 1 ? "Texture2DMS" : "Texture2D", "float32", 1, 0, 1, 1 });
            const PortableShaderPackage package = compiler.Compile(request);
            std::string error;
            if (!PortableShaderContract::ValidatePackage(request, package, error))
            {
                for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                    Log::Error("Scene transparency shader diagnostic: ", diagnostic.Message);
                Log::Error("Scene transparency shader validation failed: ", error);
                return nullptr;
            }
            RHI::ShaderDescription description;
            description.DebugName = std::string("Scene Transparency ") + entryPoint;
            description.SourceName = request.SourceName;
            description.EntryPoint = "main";
            description.Stage = RHI::ShaderStage::Pixel;
            description.BinaryFormat = d3d12 ? RHI::ShaderBinaryFormat::Dxil : RHI::ShaderBinaryFormat::Spirv;
            description.Binary = d3d12 ? package.Dxil : package.Spirv;
            description.Reflection = package.Reflection;
            return Ref<RHI::Shader>(device.CreateShader(description).release());
        };
        SceneTransparencyPass next;
        next.PeelFirstShader = createShader("PSPeelFirstLayer");
        next.PeelNextShader = createShader("PSPeelNextLayer");
        if (!next.PeelFirstShader || !next.PeelNextShader)
            return false;

        const auto createPair = [&device](RHI::PipelineDescription description, const char* name, PipelinePair& pair)
        {
            for (size_t side = 0; side < pair.size(); ++side)
            {
                description.DebugName = std::string("Scene Transparency ") + name + (side == 0 ? " Front Faces" : " Back Faces");
                description.RasterCullMode = side == 0 ? RHI::CullMode::Back : RHI::CullMode::Front;
                pair[side] = Ref<RHI::Pipeline>(device.CreatePipeline(description).release());
            }
            return pair[0] && pair[1];
        };
        RHI::PipelineDescription peel = opaque;
        peel.PixelShader = next.PeelFirstShader.get();
        peel.FixedSampledTexture->Multisampled = opaque.SampleCount > 1;
        peel.FixedSampledTexture->TextureCount = 1;
        peel.FixedReadOnlyStructuredBuffer.reset();
        peel.ColorFormat = RHI::Format::Unknown;
        peel.DepthTest = RHI::DepthCompare::Greater;
        peel.PerSampleShading = opaque.SampleCount > 1;
        RHI::PipelineDescription shade = opaque;
        shade.DepthWriteEnable = false;
        shade.DepthTest = RHI::DepthCompare::Equal;
        shade.AlphaBlendEnable = true;
        shade.PremultipliedAlpha = true;
        bool created = createPair(peel, "Peel First", next.PeelFirst);
        peel.PixelShader = next.PeelNextShader.get();
        created = created && createPair(peel, "Peel Next", next.PeelNext) && createPair(shade, "Shade Layer", next.ShadeLayer);
        shade.DepthTest = RHI::DepthCompare::Less;
        if (!created || !createPair(shade, "Shade Nearer", next.ShadeNearer))
            return false;
        *this = std::move(next);
        return true;
    }

    bool SceneTransparencyPass::PrepareLayers(RHI::Device& device, u32 layers, u32 width, u32 height)
    {
        // Frames in flight keep their own references.
        if (layers == 0)
        {
            LayerDepth = {};
            return true;
        }
        RHI::TextureDescription description;
        description.DebugName = "Scene Transparency Layer Depth";
        description.Extent = { width, height };
        description.TextureFormat = RHI::Format::D32Float;
        description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::DepthStencil)
            | static_cast<u32>(RHI::TextureUsage::ShaderResource));
        description.InitialState = RHI::ResourceState::DepthWrite;
        description.SampleCount = ShadeLayer[0] ? ShadeLayer[0]->GetDescription().SampleCount : 1;
        description.ExpectedClearDepth = 0.0f;
        for (size_t index = 0; index < std::min<size_t>(layers, LayerDepth.size()); ++index)
        {
            Ref<RHI::Texture>& depth = LayerDepth[index];
            if (depth && depth->GetDescription().Extent.Width == width && depth->GetDescription().Extent.Height == height)
                continue;
            depth = Ref<RHI::Texture>(device.CreateTexture(description).release());
            if (!depth)
                return false;
            Log::Info("SceneTransparencyLayersV1 size=", width, "x", height, " samples=", description.SampleCount,
                " bytes=", static_cast<u64>(width) * height * 4 * description.SampleCount, " texture=", index);
        }
        return true;
    }

    bool RecordSceneTransparency(RHI::CommandList& commands, const SceneTransparencyPass& pass,
        const SceneTransparencyInputs& inputs, const std::vector<SceneTransparentDraw>& draws)
    {
        const u32 possible = CountSceneTransparencyLayers(draws);
        const u32 layers = std::min(possible, kSceneTransparencyLayers);
        if (!inputs.Color || !inputs.Depth || !inputs.Textures || !inputs.ShadowDepth || !inputs.LightPayload
            || !inputs.SkyConstants || !pass.ShadeNearer[0] || !pass.LayerDepth[0] || (layers > 1 && !pass.LayerDepth[1]))
            return false;
        // The depth test picks the surfaces of a layer, so only what lies past the last layer needs
        // the order of the draws. Everything else goes back faces first, to change pipeline once.
        std::vector<const SceneTransparentDraw*> bySide;
        for (const bool cullFront : { true, false })
            for (const SceneTransparentDraw& draw : draws)
                if (draw.CullFront == cullFront)
                    bySide.push_back(&draw);
        std::vector<const SceneTransparentDraw*> farthestFirst;
        for (const SceneTransparentDraw& draw : draws)
            farthestFirst.push_back(&draw);
        const auto drawAll = [&](const SceneTransparencyPass::PipelinePair& pipelines,
            const std::vector<const SceneTransparentDraw*>& ordered, RHI::Texture& sampledDepth, bool shade)
        {
            // The surface shader also declares the ambient occlusion map, which it reads for solid
            // surfaces only, so the shadow map stands in for it.
            RHI::Texture* const sampled[] { &sampledDepth, &sampledDepth };
            const RHI::Pipeline* bound = nullptr;
            for (const SceneTransparentDraw* next : ordered)
            {
                const SceneTransparentDraw& draw = *next;
                RHI::Pipeline& pipeline = *pipelines[draw.CullFront ? 1 : 0];
                if (bound != &pipeline)
                {
                    commands.SetGraphicsPipeline(pipeline);
                    if (!commands.BindGraphicsSampledTextureTable(*inputs.Textures)
                        || !commands.BindGraphicsSampledTextures(
                            std::span(sampled).first(pipeline.GetDescription().FixedSampledTexture->TextureCount))
                        || (shade && !commands.BindGraphicsReadOnlyStructuredBuffer(*inputs.LightPayload)))
                        return false;
                    commands.SetGraphicsConstantBuffer(1, *inputs.SkyConstants);
                    commands.SetViewport({ 0.0f, 0.0f, static_cast<float>(inputs.Width), static_cast<float>(inputs.Height), 0.0f, 1.0f });
                    commands.SetScissorRect({ 0, 0, static_cast<int>(inputs.Width), static_cast<int>(inputs.Height) });
                    bound = &pipeline;
                }
                commands.SetVertexBuffer(0, *draw.Mesh.Bundle->VertexBuffer);
                commands.SetIndexBuffer(*draw.Mesh.Bundle->IndexBuffer, RHI::IndexFormat::Uint32);
                commands.SetGraphicsConstantBuffer(0, *draw.Constants);
                commands.DrawIndexed(draw.Mesh.Primitive.IndexCount, 1, draw.Mesh.Primitive.FirstIndex, draw.Mesh.Primitive.BaseVertex, 0);
            }
            return true;
        };
        RHI::ViewportClear nothingFound;
        nothingFound.ClearColor = false;
        nothingFound.Depth = 0.0f;
        RHI::Texture* behind = inputs.Depth;
        for (u32 index = 0; index < layers; ++index)
        {
            RHI::Texture& layer = *pass.LayerDepth[index % 2];
            if ((index > 0 && !commands.TransitionTexture(*behind, RHI::ResourceState::ShaderResource))
                || !commands.TransitionTexture(layer, RHI::ResourceState::DepthWrite)
                || !commands.BindDepthOutput(layer) || !commands.ClearViewportOutputs(nothingFound)
                || !drawAll(index == 0 ? pass.PeelFirst : pass.PeelNext, bySide, *behind, false)
                || !commands.BindViewportOutputs(*inputs.Color, &layer)
                || !drawAll(pass.ShadeLayer, bySide, *inputs.ShadowDepth, true))
                return false;
            behind = &layer;
        }
        // The last layer is still bound, and samples without one hold zero, which nothing is nearer than.
        return possible <= layers || drawAll(pass.ShadeNearer, farthestFirst, *inputs.ShadowDepth, true);
    }
}
