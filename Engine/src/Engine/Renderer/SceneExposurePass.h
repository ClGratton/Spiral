#pragma once

#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneExposure.h"
#include "Engine/RenderGraph/RenderGraph.h"
#include "Engine/RHI/Device.h"

#include <array>
#include <chrono>
#include <vector>

namespace Engine
{
    struct SceneRasterFrame;
    struct SceneRenderSnapshot;
    struct ShaderSourceFile;

    constexpr std::array<const char*, 2> kSceneExposureEntryPoints { "ResetCS", "MeterCS" };
    PortableShaderRequest MakeSceneExposureShaderRequest(
        const ShaderSourceFile& source, const char* entryPoint, u32 sampleCount);

    // Automatic exposure of one renderer output. The GPU writes a histogram of
    // each frame; the CPU picks it up when that frame has finished, never
    // waiting, and sets the exposure of a later frame.
    // After a cut no earlier frame says how bright the view is. That frame is
    // rendered, metered and rendered again before it is shown: see SettleFrame.
    class SceneExposurePass final
    {
    public:
        // The settings this frame renders with. In the automatic mode that is the
        // adapted exposure as a manual value; other modes pass through unchanged.
        // `prepared` may be null. `surfaces` is false while the frame lacks every
        // surface because its pipelines are not compiled.
        RendererColorPipelineSettings BeginFrame(RHI::Device& device,
            const RendererColorPipelineSettings& project, const SceneRenderSnapshot* snapshot,
            const SceneRasterFrame* prepared, u32 sampleCount, bool surfaces = true);
        // The renderer draws the lit view instead of the chosen diagnostic one.
        bool NeedsLitView() const { return m_Settling; }
        // Call after each successful render of a frame. True: its exposure was not
        // right, render the same frame again. Waits for the GPU, but only after a
        // cut and, while the view has shown no light since, until it does.
        bool SettleFrame(RHI::Device& device);
        bool IsMetering() const { return m_Recording != nullptr; }
        // The scene color must be in ShaderResource.
        bool Record(RHI::CommandList& commands, RHI::Texture& sceneColor) const;
        void Submitted(const RenderGraph::CompileResult& compiled,
            const RenderGraph::ExecuteResult& executed, RenderGraph::PassHandle pass);
        // Drops the GPU objects and keeps the adapted exposure.
        void ReleaseAfterDeviceIdle();

        // The GPU part alone, for BeginFrame and the device test.
        bool Initialize(RHI::Device& device, u32 sampleCount);
        static Scope<RHI::Buffer> CreateReadback(RHI::Device& device);
        static bool Read(RHI::Buffer& readback, SceneExposureHistogram& outHistogram);
        bool Record(RHI::CommandList& commands, RHI::Texture& sceneColor, RHI::Buffer& readback) const;

    private:
        struct Slot
        {
            Scope<RHI::Buffer> Readback;
            RHI::CompletionToken Token;
            double EV100 = 0.0;
            u64 Cut = 0;
        };

        void Collect(RHI::Device& device);

        // One more than the frames a renderer keeps in flight.
        std::array<Slot, SubmittedRenderGraphFrameOwner::Capacity + 1> m_Slots;
        Slot* m_Recording = nullptr;
        std::array<Scope<RHI::Shader>, 2> m_Shaders;
        std::array<Scope<RHI::Pipeline>, 2> m_Pipelines;
        Scope<RHI::Buffer> m_Histogram;
        bool m_Failed = false;

        AutomaticExposure m_Exposure;
        std::optional<std::chrono::steady_clock::time_point> m_LastAdapted;
        u64 m_LastCamera = 0;
        u64 m_LastCutCount = 0;
        bool m_LastSurfaces = false;
        float m_LastAspect = 0.0f;
        bool m_CutPending = true;

        // The frame being rendered.
        RendererColorPipelineSettings m_Project;
        double m_FrameEV100 = 0.0;
        bool m_FrameLit = false;
        // It is not shown before its exposure is right.
        bool m_Settling = false;
        bool m_Again = false;
        u32 m_Renders = 0;
        std::chrono::steady_clock::time_point m_SettleStart;
        std::vector<RHI::CompletionToken> m_FrameTokens;
    };
}
