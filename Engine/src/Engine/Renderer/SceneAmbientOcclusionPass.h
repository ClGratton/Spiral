#pragma once

#include "Engine/Core/Base.h"
#include "Engine/RHI/Device.h"
#include "Engine/RenderGraph/RenderGraph.h"
#include "Engine/Renderer/SceneRenderingSettings.h"

#include <array>
#include <functional>

namespace Engine
{
    // How much of the surroundings each visible surface sees, from the depth and normals of the
    // current frame only. The surface shader applies it to sky light, so it runs before the scene
    // and draws the meshes once more, single-sampled.
    class SceneAmbientOcclusionPass final
    {
    public:
        // Draws every mesh with its surface constants in slot zero.
        using DrawMeshes = std::function<void(RHI::CommandList&)>;

        bool Initialize(RHI::Device& device, u32 textureTableCapacity);
        // The GPU must be idle.
        void Shutdown();
        bool IsInitialized() const { return m_Pipelines.back() != nullptr; }
        bool HasSize(u32 width, u32 height) const;
        // No submitted frame may still use the previous textures.
        bool Resize(u32 width, u32 height);

        // The frame that uses the buffer must keep it.
        Ref<RHI::Buffer> AcquireConstants(const SceneRenderingSettings& settings,
            float projectionScaleX, float projectionScaleY);
        // Adds the three passes and returns the visibility the surface shader reads.
        bool AddToGraph(RenderGraph& graph, RHI::TextureBindingTable& table, Ref<RHI::Buffer> constants,
            DrawMeshes drawMeshes, RenderGraph::ResourceHandle& outVisibility);
        bool BindToGraph(RenderGraph& graph) const;

        bool RecordGeometry(RHI::CommandList& commands, RHI::TextureBindingTable& table,
            const DrawMeshes& drawMeshes) const;
        bool RecordOcclusion(RHI::CommandList& commands, RHI::Buffer& constants) const;
        bool RecordDenoise(RHI::CommandList& commands, RHI::Buffer& constants) const;

        RHI::Texture& GetGeometry() const { return *m_Textures[Geometry]; }
        RHI::Texture& GetDepth() const { return *m_Textures[Depth]; }
        RHI::Texture& GetOcclusion() const { return *m_Textures[Occlusion]; }
        // Red is the visible share from 0 to 1, green the distance along the view axis.
        RHI::Texture& GetVisibility() const { return *m_Textures[Visibility]; }

    private:
        enum TextureSlot : size_t { Geometry, Depth, Occlusion, Visibility, TextureCount };

        bool RecordFullscreen(RHI::CommandList& commands, size_t pass, RHI::Texture& output,
            std::span<RHI::Texture* const> inputs, RHI::Buffer& constants) const;

        RHI::Device* m_Device = nullptr;
        std::array<Scope<RHI::Shader>, 6> m_Shaders;
        std::array<Scope<RHI::Pipeline>, 3> m_Pipelines;
        std::array<Scope<RHI::Texture>, TextureCount> m_Textures;
        std::array<RenderGraph::ResourceHandle, TextureCount> m_GraphTextures;
        Scope<RHI::Buffer> m_FullscreenVertices;
        Scope<RHI::Buffer> m_FullscreenIndices;
        RHI::Extent2D m_Extent;
        std::array<u32, 12> m_ConstantValues {};
        Ref<RHI::Buffer> m_Constants;
    };
}
