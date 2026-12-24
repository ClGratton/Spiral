#include "Engine/Renderer/SceneTransparency.h"

#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"

#include <algorithm>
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

    bool SceneTransparencyPipelines::Create(RHI::Device& device, const RHI::PipelineDescription& opaque)
    {
        RHI::PipelineDescription description = opaque;
        description.DepthWriteEnable = false;
        description.AlphaBlendEnable = true;
        description.PremultipliedAlpha = true;
        description.DebugName = "Scene Transparency Pipeline Front Faces";
        description.RasterCullMode = RHI::CullMode::Back;
        Ref<RHI::Pipeline> cullBack(device.CreatePipeline(description).release());
        description.DebugName = "Scene Transparency Pipeline Back Faces";
        description.RasterCullMode = RHI::CullMode::Front;
        Ref<RHI::Pipeline> cullFront(device.CreatePipeline(description).release());
        if (!cullBack || !cullFront)
            return false;
        CullBack = std::move(cullBack);
        CullFront = std::move(cullFront);
        return true;
    }

    bool RecordSceneTransparency(RHI::CommandList& commands, const SceneTransparencyPipelines& pipelines,
        const SceneTransparencyInputs& inputs, const std::vector<SceneTransparentDraw>& draws)
    {
        if (!inputs.Color || !inputs.Depth || !inputs.Textures || !inputs.ShadowDepth || !inputs.LightPayload
            || !inputs.SkyConstants || !pipelines.CullBack || !pipelines.CullFront
            || !commands.BindViewportOutputs(*inputs.Color, inputs.Depth))
            return false;
        const RHI::Pipeline* bound = nullptr;
        for (const SceneTransparentDraw& draw : draws)
        {
            RHI::Pipeline& pipeline = draw.CullFront ? *pipelines.CullFront : *pipelines.CullBack;
            if (bound != &pipeline)
            {
                commands.SetGraphicsPipeline(pipeline);
                if (!commands.BindGraphicsSampledTextureTable(*inputs.Textures)
                    || !commands.BindGraphicsSampledTexture(*inputs.ShadowDepth)
                    || !commands.BindGraphicsReadOnlyStructuredBuffer(*inputs.LightPayload))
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
    }
}
