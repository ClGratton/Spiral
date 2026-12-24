#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneRenderingSettings.h"
#include "Engine/RHI/Device.h"

#include <array>
#include <span>

namespace Engine
{
    struct ShaderSourceFile;

    // The compute entry points of a cleanup method, in creation order.
    std::span<const char* const> GetSpatialAntialiasingEntryPoints(SceneEdgeCleanup method);
    const char* GetSpatialAntialiasingShaderPath(SceneEdgeCleanup method);
    PortableShaderRequest MakeSpatialAntialiasingShaderRequest(
        const ShaderSourceFile& source, SceneEdgeCleanup method, const char* entryPoint);

    // Final spatial cleanup on the display-encoded RGBA8 image: CMAA2 or FXAA.
    // Tone mapping writes the pass input; the pass writes the viewport color.
    class SpatialAntialiasingPass final
    {
    public:
        bool Initialize(RHI::Device& device, SceneEdgeCleanup method);
        // Call only while no submitted frame uses the pass.
        void Shutdown();
        // Replaces the size-dependent resources, under the same condition.
        bool Resize(u32 width, u32 height);

        bool IsInitialized() const { return !m_Stages.empty(); }
        // RGBA8 render target and sampled texture; null before Resize.
        RHI::Texture* GetInput() const { return m_Input.get(); }
        // Expects the input in ShaderResource and the output in UnorderedAccess.
        bool Record(RHI::CommandList& commands, RHI::Texture& output) const;

    private:
        struct Stage
        {
            Scope<RHI::Shader> Shader;
            Scope<RHI::Pipeline> Pipeline;
        };

        RHI::Device* m_Device = nullptr;
        SceneEdgeCleanup m_Method = SceneEdgeCleanup::None;
        std::vector<Stage> m_Stages;
        Scope<RHI::Texture> m_Input;
        Scope<RHI::Texture> m_Edges;
        Scope<RHI::Texture> m_ItemHeads;
        Scope<RHI::Buffer> m_Candidates;
        Scope<RHI::Buffer> m_Locations;
        Scope<RHI::Buffer> m_Items;
        Scope<RHI::Buffer> m_Control;
        Scope<RHI::Buffer> m_Indirect;
    };
}
