#pragma once

#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneExposure.h"
#include "Engine/RenderGraph/RenderGraph.h"
#include "Engine/RHI/Device.h"

#include <array>
#include <chrono>

namespace Engine
{
    struct SceneRenderSnapshot;
    struct ShaderSourceFile;

    constexpr std::array<const char*, 2> kSceneExposureEntryPoints { "ResetCS", "MeterCS" };
    PortableShaderRequest MakeSceneExposureShaderRequest(
        const ShaderSourceFile& source, const char* entryPoint, u32 sampleCount);

    // Automatic exposure of one renderer output. The GPU writes a histogram of
    // each frame; the CPU picks it up when that frame has finished, never
    // waiting, and sets the exposure of a later frame.
    class SceneExposurePass final
    {
    public:
        // The settings this frame renders with. In the automatic mode that is the
        // adapted exposure as a manual value; other modes pass through unchanged.
        // `meter` is false when the frame does not show the lit scene.
        RendererColorPipelineSettings BeginFrame(RHI::Device& device,
            const RendererColorPipelineSettings& project, const SceneRenderSnapshot* snapshot,
            u32 sampleCount, bool meter);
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
        u64 m_LastFrameIndex = ~0ull;
        u64 m_LastCamera = 0;
        bool m_CutPending = true;
    };
}
