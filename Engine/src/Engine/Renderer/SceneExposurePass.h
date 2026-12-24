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

    constexpr std::array<const char*, 3> kSceneExposureEntryPoints { "ResetCS", "MeterCS", "FirstLightCS" };
    PortableShaderRequest MakeSceneExposureShaderRequest(
        const ShaderSourceFile& source, const char* entryPoint, u32 sampleCount);

    // Automatic exposure of one renderer output. The GPU writes a histogram of
    // each frame; the CPU picks it up when that frame has finished, never
    // waiting, and sets the exposure of a later frame.
    // After a cut no earlier frame says how bright the view is. That frame is
    // rendered, metered and rendered again before it is shown: see SettleFrame.
    // A view without any light has no right exposure to wait for. Until its first light the
    // GPU corrects each frame itself: see GetToneMapConstants.
    class SceneExposurePass final
    {
    public:
        // The settings this frame renders with. In the automatic mode that is the
        // adapted exposure as a manual value; other modes pass through unchanged.
        // `prepared` may be null. `background` is the colour behind a scene without a sky. `surfaces` is false while the frame lacks every
        // surface because its pipelines are not compiled.
        RendererColorPipelineSettings BeginFrame(RHI::Device& device,
            const RendererColorPipelineSettings& project, const SceneRenderSnapshot* snapshot,
            const SceneRasterFrame* prepared, const Math::Vec3& background, u32 sampleCount, bool surfaces = true);
        // The renderer draws the lit view instead of the chosen diagnostic one.
        bool NeedsLitView() const { return m_Settling; }
        // Call after each successful render of a frame. True: its exposure was not
        // right, render the same frame again. Waits for the GPU, but only at a cut.
        bool SettleFrame(RHI::Device& device);
        bool IsMetering() const { return m_Recording != nullptr; }
        // The colour the tone mapper adds behind this frame's light, because a metered image must not
        // hold it: seen through glass it would count as light. Black when the image holds it.
        const Math::Vec3& GetBackground() const { return m_Background; }
        // What the tone mapper uses instead of its own constants, or null. Written by Record.
        RHI::Buffer* GetToneMapConstants() const { return m_Correcting ? m_FirstLight.get() : nullptr; }
        // Diagnostic, when the GPU is idle: publishes the exposure the GPU chose for the last frame.
        void PublishShown() const;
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
        // Matches FirstLight in ExposureHistogram.hlsl.
        using FirstLightConstants = std::array<float, 16>;
        static FirstLightConstants MakeFirstLightConstants(
            const RendererColorPipelineSettings& project, double storedEV100, double blackEV100, const Math::Vec3& background = {});
        static Scope<RHI::Buffer> CreateFirstLightUpload(RHI::Device& device);
        static bool Write(RHI::Buffer& upload, const FirstLightConstants& constants);
        // After Record on the same list.
        bool RecordFirstLight(RHI::CommandList& commands, RHI::Buffer& upload, RHI::Buffer& readback) const;
        static bool ReadShownEV100(RHI::Buffer& readback, float& outEV100);

    private:
        struct Slot
        {
            Scope<RHI::Buffer> Readback;
            Scope<RHI::Buffer> Upload;
            RHI::CompletionToken Token;
            double EV100 = 0.0;
            u64 Cut = 0;
        };

        void Collect(RHI::Device& device);

        // One more than the frames a renderer keeps in flight.
        std::array<Slot, SubmittedRenderGraphFrameOwner::Capacity + 1> m_Slots;
        Slot* m_Recording = nullptr;
        std::array<Scope<RHI::Shader>, kSceneExposureEntryPoints.size()> m_Shaders;
        std::array<Scope<RHI::Pipeline>, kSceneExposureEntryPoints.size()> m_Pipelines;
        Scope<RHI::Buffer> m_Histogram;
        Scope<RHI::Buffer> m_FirstLight;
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
        Math::Vec3 m_Background;
        bool m_FrameLit = false;
        // The GPU sets the exposure it is shown with.
        bool m_Correcting = false;
        const Slot* m_Corrected = nullptr;
        // It is not shown before its exposure is right.
        bool m_Settling = false;
        bool m_Again = false;
        u32 m_Renders = 0;
        std::chrono::steady_clock::time_point m_SettleStart;
        std::vector<RHI::CompletionToken> m_FrameTokens;
    };
}
