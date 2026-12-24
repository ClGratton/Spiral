#pragma once

#include "Engine/Core/Base.h"
#include "Engine/RHI/CommandList.h"
#include "Engine/RHI/Device.h"
#include "Engine/RHI/Pipeline.h"
#include "Engine/Renderer/MeshGpuResourceCache.h"

#include <cstddef>
#include <vector>

namespace Engine
{
    struct SceneRasterFrame;

    struct SceneMeshDraw
    {
        Ref<const MeshGpuResourceBundle> Bundle;
        MeshGpuPrimitiveRange Primitive;
        // Index of the raster instance and of its constant buffer.
        size_t ConstantIndex = 0;
    };

    struct SceneTransparentDraw
    {
        SceneMeshDraw Mesh;
        RHI::Buffer* Constants = nullptr;
        // Which side the rasterizer drops; it already accounts for a mirroring transform.
        bool CullFront = false;
    };

    // Moves the draws of see-through materials out of `draws` and returns them farthest first, by
    // the view depth of the centre of each part's box. A two-sided part becomes two draws, back
    // faces first; a one-sided part shows its front only, as glTF asks. The diagnostic views show
    // one identifier per pixel, so they leave everything in `draws`.
    // shortcut: one depth per part. Parts that cross or enclose each other, long parts seen at an
    // angle, and the triangles inside one part can still blend in the wrong order; upgrade to
    // order-independent transparency when a real scene needs it.
    std::vector<SceneTransparentDraw> TakeSceneTransparentDraws(
        const SceneRasterFrame& frame, std::vector<SceneMeshDraw>& draws);

    // The opaque Scene pipeline with blending, no depth writes and one culled side.
    struct SceneTransparencyPipelines
    {
        Ref<RHI::Pipeline> CullBack;
        Ref<RHI::Pipeline> CullFront;

        // Replaces both or neither.
        bool Create(RHI::Device& device, const RHI::PipelineDescription& opaque);
    };

    struct SceneTransparencyInputs
    {
        RHI::Texture* Color = nullptr;
        RHI::Texture* Depth = nullptr;
        RHI::TextureBindingTable* Textures = nullptr;
        RHI::Texture* ShadowDepth = nullptr;
        RHI::Buffer* LightPayload = nullptr;
        RHI::Buffer* SkyConstants = nullptr;
        u32 Width = 0;
        u32 Height = 0;
    };

    bool RecordSceneTransparency(RHI::CommandList& commands, const SceneTransparencyPipelines& pipelines,
        const SceneTransparencyInputs& inputs, const std::vector<SceneTransparentDraw>& draws);
}
