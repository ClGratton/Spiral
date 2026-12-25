#pragma once

#include "Engine/Core/Base.h"
#include "Engine/RHI/CommandList.h"
#include "Engine/RHI/Device.h"
#include "Engine/RHI/Pipeline.h"
#include "Engine/Renderer/MeshGpuResourceCache.h"

#include <array>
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
    std::vector<SceneTransparentDraw> TakeSceneTransparentDraws(
        const SceneRasterFrame& frame, std::vector<SceneMeshDraw>& draws);

    // Surfaces ordered exactly in each sample, counted from the farthest. Any nearer ones blend
    // over them in the order of the draws: nothing disappears, and their order is that of whole parts.
    inline constexpr u32 kSceneTransparencyLayers = 8;

    // How many see-through surfaces can lie behind one another: no more than there are triangles.
    // Stops counting above kSceneTransparencyLayers.
    u32 CountSceneTransparencyLayers(const std::vector<SceneTransparentDraw>& draws);

    // Depth peeling from the back (Everitt 2001). Each layer finds, per sample, the farthest
    // surface not drawn yet and then shades just that surface over the result so far. So a
    // surface always meets the finished picture of everything behind it, which is also what
    // refraction, tinting and blur need, and each surface is shaded once.
    struct SceneTransparencyPass
    {
        // [0] drops back faces, [1] front faces.
        using PipelinePair = std::array<Ref<RHI::Pipeline>, 2>;
        Ref<RHI::Shader> PeelFirstShader, PeelNextShader;
        PipelinePair PeelFirst, PeelNext, ShadeLayer, ShadeNearer;
        // The layer being drawn and the one behind it. Absent while the scene has nothing see-through.
        std::array<Ref<RHI::Texture>, 2> LayerDepth;

        // Replaces every pipeline or none. `opaque` is the Scene pipeline.
        bool Create(RHI::Device& device, const RHI::PipelineDescription& opaque);
        bool PrepareLayers(RHI::Device& device, u32 layers, u32 width, u32 height);
    };

    struct SceneTransparencyInputs
    {
        RHI::Texture* Color = nullptr;
        // The opaque depth, readable by shaders. It is not written.
        RHI::Texture* Depth = nullptr;
        RHI::TextureBindingTable* Textures = nullptr;
        // The shadow map and the ambient occlusion map, bound as for solid surfaces. The surface shader
        // decides that a see-through one takes nothing from the second.
        std::array<RHI::Texture*, 2> Receivers {};
        RHI::Buffer* LightPayload = nullptr;
        RHI::Buffer* SkyConstants = nullptr;
        u32 Width = 0;
        u32 Height = 0;
    };

    bool RecordSceneTransparency(RHI::CommandList& commands, const SceneTransparencyPass& pass,
        const SceneTransparencyInputs& inputs, const std::vector<SceneTransparentDraw>& draws);
}
