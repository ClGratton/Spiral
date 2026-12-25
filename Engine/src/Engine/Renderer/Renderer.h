#pragma once

#include "Engine/Core/Base.h"
#include "Engine/RenderGraph/RenderGraph.h"
#include "Engine/Renderer/ColorPipelineSettings.h"
#include "Engine/Renderer/SceneRenderingSettings.h"
#include "Engine/Renderer/FramePacingPolicy.h"
#include "Engine/Renderer/PresentationPolicy.h"
#include "Engine/Renderer/OpticalInputCorrelation.h"
#include "Engine/Renderer/PublishedArtifactRecords.h"
#include "Engine/RHI/RHICommon.h"
#include "Engine/RHI/Texture.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/UiTexture.h"
#include "Engine/Renderer/UiViewportPolicy.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ImDrawData;

namespace Engine::RHI
{
    struct DeviceCapabilities;
}

namespace Engine
{
    struct ApplicationCommandLineArgs;
    class ArtifactResolverSnapshot;
    class AssetRegistry;
    class FramePacingBenchmarkCapture;
    class MaterialLibrary;
    enum class TextureTargetProfile;
    struct MaterialAsset;
    struct MeshArtifact;
    struct TextureArtifact;
    struct TextureArtifactVariantSet;
    struct FramePacingBenchmarkSnapshot;
    struct ClearColor
    {
        float R = 0.08f;
        float G = 0.09f;
        float B = 0.10f;
        float A = 1.0f;
    };

    struct RendererCapabilities
    {
        bool HasNativeRayTracing = false;
        bool HasWorkGraphs = false;
        bool HasNeuralAccelerators = false;
    };

    enum class RendererTimingStatus
    {
        Unavailable,
        Pending,
        Ready,
        Disjoint
    };

    struct RendererPassTiming
    {
        std::string Name;
        double CpuMilliseconds = 0.0;
        double GpuMilliseconds = 0.0;
        RendererTimingStatus GpuStatus = RendererTimingStatus::Unavailable;
    };

    struct RendererPresentationTiming
    {
        // Native presentation evidence is valid only for this exact submitted
        // application frame.  A default/old snapshot is deliberately not
        // evidence for a later timing record.
        std::optional<u64> ApplicationFrameIndex;
        bool UsesWaitableSwapchain = false;
        bool WaitedForFrameLatency = false;
        bool PresentSucceeded = false;
        u32 MaximumFrameLatency = 0;
        u64 SwapchainGeneration = 0;
        u64 LastSuccessfulPresentGeneration = 0;
        double FrameLatencyWaitMilliseconds = 0.0;
        double PresentMilliseconds = 0.0;
        bool DisplayCadenceAvailable = false;
        bool ReplacementDropStatusAvailable = false;
        bool InputLatencyAvailable = false;
        const char* DisplayCadenceDetail = "unavailable: no display-feedback API path is implemented";
        const char* ReplacementDropDetail = "unavailable: no frame replacement/drop API path is implemented";
        const char* InputLatencyDetail = "unavailable: no input-to-photon measurement path is implemented";
    };

    enum class RendererEffectiveLimitingSource
    {
        Unresolved,
        RequestedTargetCadence,
        CpuActiveWork,
        GpuWork,
        D3D12SynchronizedPresent,
        VulkanFifoPresent
    };

    enum class RendererFrameLifecyclePhase
    {
        FrameStart,
        InputSample,
        InputSimulation,
        RenderSubmission,
        PresentBegin,
        PresentEnd,
        IntentionalPacingWait,
        GpuCompletionObservation
    };

    enum class RendererFrameWaitKind
    {
        IntentionalPacing,
        MandatoryDxgiFrameLatency,
        MandatoryVulkanAcquire,
        MandatoryVulkanFence
    };

    enum class RendererInputEventKind
    {
        KeyPressed,
        KeyReleased,
        MouseMoved,
        MouseButtonPressed,
        MouseButtonReleased
    };

    struct RendererFrameLifecycleEvent
    {
        RendererFrameLifecyclePhase Phase = RendererFrameLifecyclePhase::FrameStart;
        double MillisecondsFromFrameStart = 0.0;
        // Windows external collectors use this explicit QPC tick domain. Zero
        // remains truthful on platforms where the benchmark has no QPC source.
        u64 QpcTick = 0;
    };

    struct RendererInputSample
    {
        u64 FrameIndex = 0;
        double MillisecondsFromFrameStart = 0.0;
        u64 QpcTick = 0;
    };

    struct RendererInputEventTiming
    {
        RendererInputEventKind Kind = RendererInputEventKind::KeyPressed;
        int Code = 0;
        bool Repeated = false;
        double MillisecondsFromFrameStart = 0.0;
    };

    struct RendererFrameWaitTiming
    {
        RendererFrameWaitTiming() = default;
        RendererFrameWaitTiming(RendererFrameWaitKind kind, bool applied, double milliseconds,
            SmoothFrametimeCandidate candidate = SmoothFrametimeCandidate::InterFrame,
            bool deadlineMissed = false, double requestedDeadlineMilliseconds = 0.0,
            double actualReleaseMilliseconds = 0.0,
            Platform::DeadlineWaitTelemetry deadlineWaitTelemetry = {})
            : Kind(kind), Applied(applied), Milliseconds(milliseconds), Candidate(candidate),
              DeadlineMissed(deadlineMissed), RequestedDeadlineMilliseconds(requestedDeadlineMilliseconds),
              ActualReleaseMilliseconds(actualReleaseMilliseconds), DeadlineWaitTelemetry(deadlineWaitTelemetry) {}

        RendererFrameWaitKind Kind = RendererFrameWaitKind::IntentionalPacing;
        bool Applied = false;
        double Milliseconds = 0.0;
        SmoothFrametimeCandidate Candidate = SmoothFrametimeCandidate::InterFrame;
        bool DeadlineMissed = false;
        double RequestedDeadlineMilliseconds = 0.0;
        double ActualReleaseMilliseconds = 0.0;
        Platform::DeadlineWaitTelemetry DeadlineWaitTelemetry;
        // Real times of an intentional wait; negative when it ran before the frame started.
        double BeganMillisecondsFromFrameStart = 0.0;
        double ReleasedMillisecondsFromFrameStart = 0.0;
    };

    struct RendererFrameTiming
    {
        u64 FrameIndex = 0;
        double CpuMilliseconds = 0.0;
        double CpuActiveMilliseconds = 0.0;
        double IntentionalPacingMilliseconds = 0.0;
        double StartToStartMilliseconds = 0.0;
        // Cadence belongs to this terminal frame N and spans FrameStart[N-1]
        // to FrameStart[N].  The source work frame is retained separately.
        std::optional<u64> CadencePreviousFrameIndex;
        std::optional<u64> EffectiveLimitingSourceFrameIndex;
        double GpuMilliseconds = 0.0;
        RendererTimingStatus GpuStatus = RendererTimingStatus::Unavailable;
        std::optional<double> GpuHeadroomMilliseconds;
        RendererPresentationTiming Presentation;
        RendererEffectiveLimitingSource EffectiveLimitingSource = RendererEffectiveLimitingSource::Unresolved;
        ResolvedFramePacingPolicy FramePacingPolicy;
        std::optional<RendererInputSample> InputSample;
        std::optional<u64> InputLatencySourceFrameIndex;
        std::optional<double> InputToSimulationMilliseconds;
        std::optional<double> InputToRenderSubmissionMilliseconds;
        std::optional<double> InputToPresentMilliseconds;
        std::vector<RendererInputEventTiming> InputEvents;
        std::vector<RendererFrameLifecycleEvent> Lifecycle;
        std::vector<RendererFrameWaitTiming> Waits;
        bool HasGpuCompletionObservation = false;
        u64 LastGpuCompletionObservedFrameIndex = 0;
        std::vector<RendererPassTiming> Passes;
    };

    struct RendererGpuTimingPublication
    {
        u64 FrameIndex = 0;
        double GpuMilliseconds = 0.0;
        RendererTimingStatus Status = RendererTimingStatus::Unavailable;
        std::vector<RendererPassTiming> Passes;
    };

    bool BuildRendererGpuTimingPublication(
        const std::vector<RenderGraph::RawTimestampScope>& scopes,
        RendererGpuTimingPublication& publication, std::string* error = nullptr);
    bool ApplyRendererGpuTimingPublication(RendererFrameTiming& timing,
        const RendererGpuTimingPublication& publication, std::string* error = nullptr);
    bool ApplyRendererInputSample(RendererFrameTiming& timing,
        const RendererInputSample& sample, std::string* error = nullptr);
    bool RefreshRendererInputLatencyIntervals(RendererFrameTiming& timing,
        std::string* error = nullptr);

    struct FramePacingBenchmarkIdentity
    {
        std::string RunId;
        u32 ProcessId = 0;
        std::string ExecutablePath;
        u64 QpcFrequency = 0;
    };

    inline bool HasValidFrameLifecycleTelemetry(const RendererFrameTiming& timing, bool requireDxgiWait = false, bool requireVulkanWaits = false)
    {
        constexpr RendererFrameLifecyclePhase required[] = {
            RendererFrameLifecyclePhase::FrameStart,
            RendererFrameLifecyclePhase::InputSample,
            RendererFrameLifecyclePhase::InputSimulation,
            RendererFrameLifecyclePhase::RenderSubmission,
            RendererFrameLifecyclePhase::PresentBegin,
            RendererFrameLifecyclePhase::PresentEnd
        };
        size_t requiredIndex = 0;
        for (const RendererFrameLifecycleEvent& event : timing.Lifecycle)
        {
            if (requiredIndex < std::size(required) && event.Phase == required[requiredIndex])
                ++requiredIndex;
        }
        bool dxgiWait = false;
        bool vulkanAcquire = false;
        bool vulkanFence = false;
        for (const RendererFrameWaitTiming& wait : timing.Waits)
        {
            dxgiWait |= wait.Kind == RendererFrameWaitKind::MandatoryDxgiFrameLatency && wait.Applied;
            vulkanAcquire |= wait.Kind == RendererFrameWaitKind::MandatoryVulkanAcquire && wait.Applied;
            vulkanFence |= wait.Kind == RendererFrameWaitKind::MandatoryVulkanFence && wait.Applied;
        }
        return requiredIndex == std::size(required)
            && timing.InputSample
            && timing.InputSample->FrameIndex == timing.FrameIndex
            && std::isfinite(timing.InputSample->MillisecondsFromFrameStart)
            && timing.InputSample->MillisecondsFromFrameStart >= 0.0
            && timing.InputLatencySourceFrameIndex == timing.FrameIndex
            && timing.InputToSimulationMilliseconds && timing.InputToRenderSubmissionMilliseconds
            && timing.InputToPresentMilliseconds
            && *timing.InputToSimulationMilliseconds >= 0.0
            && *timing.InputToRenderSubmissionMilliseconds >= *timing.InputToSimulationMilliseconds
            && *timing.InputToPresentMilliseconds >= *timing.InputToRenderSubmissionMilliseconds
            && !timing.Waits.empty()
            && timing.Waits.front().Kind == RendererFrameWaitKind::IntentionalPacing
            && !timing.Waits.front().Applied
            && timing.Waits.front().Milliseconds == 0.0
            && timing.HasGpuCompletionObservation
            && (!requireDxgiWait || dxgiWait)
            && (!requireVulkanWaits || (vulkanAcquire && vulkanFence))
            && !timing.Presentation.DisplayCadenceAvailable
            && !timing.Presentation.ReplacementDropStatusAvailable
            && !timing.Presentation.InputLatencyAvailable;
    }

    struct RendererBuildInfo
    {
        bool HasNVRHI = false;
        bool HasDirectXHeaders = false;
        bool HasNVRHID3D12 = false;
        bool HasNVRHIVulkan = false;
        bool HasVulkanHeaders = false;
        const char* NativeViewportHint = "";
    };

    struct RenderViewportRect
    {
        int X = 0;
        int Y = 0;
        int Width = 0;
        int Height = 0;

        bool IsValid() const { return Width > 0 && Height > 0; }
    };

    enum class RendererBackend
    {
        Auto,
        Headless,
        NVRHICommon,
        NVRHID3D12,
        NVRHIVulkan,
        Metal,
        NRI
    };

    struct RendererEffectiveLimitingClassification
    {
        RendererEffectiveLimitingSource Source = RendererEffectiveLimitingSource::Unresolved;
        std::optional<u64> SourceFrameIndex;
    };

    inline RendererEffectiveLimitingClassification ClassifyEffectiveLimitingSource(const RendererFrameTiming& cadence,
        const RendererFrameTiming* sourceWork, RendererBackend backend)
    {
        if (cadence.StartToStartMilliseconds <= 0.0 || !cadence.CadencePreviousFrameIndex || !sourceWork
            || sourceWork->FrameIndex != *cadence.CadencePreviousFrameIndex)
            return {};

        const double observed = cadence.StartToStartMilliseconds;
        const auto requestedCadence = [](const RendererFrameTiming& timing) -> std::optional<double>
        {
            if (timing.FramePacingPolicy.EffectiveMode != FramePacingMode::SmoothFrametime
                || !timing.FramePacingPolicy.SmoothTargetFramesPerSecond
                || !IsValidSmoothTargetFramesPerSecond(*timing.FramePacingPolicy.SmoothTargetFramesPerSecond))
                return std::nullopt;
            return 1000.0 / *timing.FramePacingPolicy.SmoothTargetFramesPerSecond;
        };
        const auto nearRequested = [&](const RendererFrameTiming& timing)
        {
            const std::optional<double> requested = requestedCadence(timing);
            // Native low-rate smoke devices can release late by more than a
            // millisecond while the exact intentional wait remains the only
            // qualifying source. Keep the band relative and bounded without
            // borrowing work or presentation evidence from another frame.
            return requested && std::abs(observed - *requested) <= std::max(1.0, *requested * .15);
        };
        const auto hasAppliedCandidate = [](const RendererFrameTiming& timing, SmoothFrametimeCandidate candidate)
        {
            return std::any_of(timing.Waits.begin(), timing.Waits.end(), [candidate](const RendererFrameWaitTiming& wait)
                { return wait.Kind == RendererFrameWaitKind::IntentionalPacing && wait.Applied && wait.Candidate == candidate; });
        };

        std::vector<RendererEffectiveLimitingClassification> candidates;
        // Inter-frame release is performed on N and is inside cadence N.
        if (cadence.FramePacingPolicy.Candidate == SmoothFrametimeCandidate::InterFrame
            && hasAppliedCandidate(cadence, SmoothFrametimeCandidate::InterFrame) && nearRequested(cadence))
            candidates.push_back({ RendererEffectiveLimitingSource::RequestedTargetCadence, cadence.FrameIndex });
        // Submission-gate release and all rendered work occupy N-1's interval.
        if (sourceWork->FramePacingPolicy.Candidate == SmoothFrametimeCandidate::SubmissionGate
            && hasAppliedCandidate(*sourceWork, SmoothFrametimeCandidate::SubmissionGate) && nearRequested(*sourceWork))
            candidates.push_back({ RendererEffectiveLimitingSource::RequestedTargetCadence, sourceWork->FrameIndex });
        const double sourceRequested = requestedCadence(*sourceWork).value_or(0.0);
        // The request that released this interval: an inter-frame wait belongs to N, so the interval
        // that follows a target change is already measured against the new target.
        const double intervalRequested = cadence.FramePacingPolicy.Candidate == SmoothFrametimeCandidate::InterFrame
            ? requestedCadence(cadence).value_or(sourceRequested) : sourceRequested;
        const double tolerance = std::max(0.5, intervalRequested * .10);
        if (sourceRequested > 0.0 && sourceWork->GpuStatus == RendererTimingStatus::Ready && sourceWork->GpuMilliseconds >= observed - tolerance)
            candidates.push_back({ RendererEffectiveLimitingSource::GpuWork, sourceWork->FrameIndex });
        if (sourceRequested > 0.0 && sourceWork->CpuActiveMilliseconds >= observed - tolerance)
            candidates.push_back({ RendererEffectiveLimitingSource::CpuActiveWork, sourceWork->FrameIndex });
        if (sourceWork->Presentation.ApplicationFrameIndex && *sourceWork->Presentation.ApplicationFrameIndex == sourceWork->FrameIndex
            && sourceWork->Presentation.PresentSucceeded && sourceRequested > 0.0 && observed > intervalRequested + tolerance)
        {
            if (backend == RendererBackend::NVRHID3D12) candidates.push_back({ RendererEffectiveLimitingSource::D3D12SynchronizedPresent, sourceWork->FrameIndex });
            if (backend == RendererBackend::NVRHIVulkan) candidates.push_back({ RendererEffectiveLimitingSource::VulkanFifoPresent, sourceWork->FrameIndex });
        }
        return candidates.size() == 1 ? candidates.front() : RendererEffectiveLimitingClassification {};
    }

    // A person's launch that runs on the other native API because its own could not start.
    struct RendererStartFallback
    {
        RHI::Backend Running = RHI::Backend::None;
        const char* FailedName = "";
        const char* RunningName = "";
        std::string Reason;
    };

    struct RendererBackendOption
    {
        RendererBackend Backend = RendererBackend::Auto;
        RHI::Backend RHIBackend = RHI::Backend::None;
        const char* Name = "Unknown";
        const char* Detail = "";
        bool Selectable = false;
        bool Active = false;
    };

    class Renderer
    {
    public:
        static void Initialize();
        static void Shutdown();
        static FramePacingWaitResult WaitForInterFrameBeforeFrame();
        static void BeginFrame(u64 applicationFrameIndex, const FramePacingWaitResult& preFramePacing = {});
        static void EndFrame();
        static bool InitializeImGui(void* nativeWindow);
        // Why the device or the presentation did not start: the last error that step logged.
        static const std::string& GetStartFailure();
        static void ShutdownImGui();
        static bool IsNativeImGuiEnabled();
        static void BeginImGuiFrame();
        static void RenderImGuiDrawData(ImDrawData* drawData);

        static void SetClearColor(const ClearColor& color);
        static const ClearColor& GetClearColor();
        static void SetViewportRect(const RenderViewportRect& rect);
        static const RenderViewportRect& GetViewportRect();
        static bool PrepareViewportTexture(u32 width, u32 height);
        static u64 GetViewportTextureId();
        static void MarkViewportTextureQueued(u64 textureId);
        static bool CaptureViewportToFile(std::string_view path);

        // Dynamic RGBA8 UI textures for Editor panels (see UiTexture.h for the
        // full contract). Main thread only; none of these calls waits for the
        // GPU. Available once native ImGui is enabled; otherwise Create returns
        // kInvalidUiTextureHandle with ServiceUnavailable.
        static UiTextureHandle CreateUiTexture(u32 width, u32 height, std::string_view debugName = {});
        static bool UpdateUiTexture(UiTextureHandle handle, const UiTextureUpdate& update);
        static bool ResizeUiTexture(UiTextureHandle handle, u32 width, u32 height);
        static bool DestroyUiTexture(UiTextureHandle handle);
        static u64 GetUiTextureImGuiId(UiTextureHandle handle);
        static bool GetUiTextureExtent(UiTextureHandle handle, u32& outWidth, u32& outHeight);
        static UiTextureCounters GetUiTextureCounters();
        static UiTextureError GetLastUiTextureError();

        // Detachable OS-window panels (Dear ImGui multi-viewport), off by default.
        // ImGuiLayer asks for the renderer's side of the capability inputs, decides
        // with DecideUiViewports(), publishes the decision and, if enabled, calls
        // ActivateUiViewports(). Main thread only.
        static UiViewportRendererKind GetUiViewportRendererKind();
        static const std::vector<int>& GetUiViewportSurfacePresentModes();
        static void PublishUiViewportDecision(bool requested, const UiViewportDecision& decision,
            UiViewportRendererKind renderer, UiViewportPlatformKind platform);
        static bool ActivateUiViewports();
        // After RenderImGuiDrawData: renders and presents every detached window
        // (main window presents first). A separately labelled pass timing is added
        // so pacing evidence for the main swapchain stays attributable; pacing and
        // latency claims hold only while no detached viewport exists.
        static void RenderUiPlatformWindows();
        static UiViewportDiagnostics GetUiViewportDiagnostics();
        // Diagnostic only (waits for device idle): renders `drawData` into a private
        // target and returns RGBA8 pixels. Vulkan only.
        static bool CaptureUiDrawDataOffscreen(ImDrawData* drawData, u32 width, u32 height, std::vector<u8>& outRgba);
        // Diagnostic only (waits for the GPU): the scene viewport image of the last rendered frame.
        static bool ReadbackViewportColor(RHI::TextureReadback& outReadback);
        // The one place that picks the native API of a first start, for a build with these APIs.
        static RHI::Backend ChooseNativeApi(const ApplicationCommandLineArgs& args, bool hasD3D12, bool hasVulkan);
        // After a start that threw, once the failed Application is gone: true when the next
        // start uses the other native API. That happens once, only for a person's launch, and
        // never when the command line names an API (RENDERER_CAPABILITY_CONTRACT.md).
        static bool FallBackAfterFailedStart(std::string_view reason);
        // Null unless this run uses the other API than the one it had to start with.
        static const RendererStartFallback* GetStartFallback();
        static RendererBackend GetActiveBackend();
        static const char* GetActiveBackendName();
        static const std::vector<RendererBackendOption>& GetBackendOptions();
        static bool RequestBackend(RendererBackend backend);
        static const RendererCapabilities& GetCapabilities();
        static const RHI::DeviceCapabilities* GetDeviceCapabilities();
        static const RendererBuildInfo& GetBuildInfo();
        static const RendererFrameTiming& GetLastFrameTiming();
        static const RendererFrameTiming& GetLastCompletedFrameTiming();
        static bool PublishRenderGraphTimestampScopes(
            const std::vector<RenderGraph::RawTimestampScope>& scopes);
        // The newest finished scene graph, also outside an application frame.
        static const RendererGpuTimingPublication& GetLastRenderGraphTiming();
        static void SetFramePacingPolicy(const ResolvedFramePacingPolicy& policy);
        static ResolvedFramePacingPolicy GetFramePacingPolicy();
        static void SetPresentationPolicy(PresentationPolicy policy);
        static PresentationPolicy GetPresentationPolicy();
        static RendererPresentationPolicyDiagnostics GetPresentationPolicyDiagnostics();
        static bool SetColorPipelineSettings(const RendererColorPipelineSettings& settings);
        static RendererColorPipelineSettings GetColorPipelineSettings();
        // Applied by the scene viewport on its next frame, without a restart.
        // The exposure the scene was last rendered with, in every mode.
        static void PublishSceneExposureEV100(double ev100);
        static double GetSceneExposureEV100();
        static bool SetSceneRenderingSettings(const SceneRenderingSettings& settings);
        static SceneRenderingSettings GetSceneRenderingSettings();
        static void PublishSceneRenderingStatus(SceneRenderingStatus status);
        static const SceneRenderingStatus& GetSceneRenderingStatus();
        static bool SetSceneDebugVisualization(
            const SceneDebugVisualizationSettings& settings);
        static SceneDebugVisualizationPublication GetSceneDebugVisualization();
        static bool RecordInputEvent(u64 applicationFrameIndex, RendererInputEventKind kind,
            int code, bool repeated = false);
        static std::optional<RendererInputSample> RecordInputSample(u64 applicationFrameIndex);
        static bool ScheduleOpticalResponseMarker(const OpticalResponseMarker& marker);
        static std::optional<OpticalResponseMarker> GetOpticalResponseMarker(u64 applicationFrameIndex);
        static void ClearOpticalResponseMarker(u64 applicationFrameIndex);
        static void RecordFrameLifecyclePhase(u64 applicationFrameIndex, RendererFrameLifecyclePhase phase);
        static void RecordFrameWait(u64 applicationFrameIndex, RendererFrameWaitKind kind, bool applied, double milliseconds);
        static void RecordCpuPassTiming(std::string name, double milliseconds);
        static FramePacingWaitResult ApplySmoothFrametimeCandidate(SmoothFrametimeCandidate candidate);
        // Pacing smoke only: from now on the pacer is told how long each frame took. See ScriptedFramePacingClock.
        static void SetScriptedFrameMilliseconds(double milliseconds);
        static void BeginFramePacingBenchmark(size_t capacity, double targetFramesPerSecond, u32 warmupFrames,
            FramePacingBenchmarkIdentity identity = {});
        static std::shared_ptr<const FramePacingBenchmarkSnapshot> GetFramePacingBenchmarkSnapshot();
        static void RecordGpuCompletionObservation(u64 completedApplicationFrameIndex);
        static void PublishSceneRenderSnapshot(SceneRenderSnapshot snapshot);
        static std::shared_ptr<const SceneRenderSnapshot> GetSceneRenderSnapshot();
        // Counts the published views that were cuts, also those no renderer drew.
        static u64 GetSceneCutCount();
        static void PublishArtifactResolvers(const AssetRegistry& registry);
        static void PublishArtifactResolvers(
            const AssetRegistry& registry, const MaterialLibrary& materials);
        // Retains one exact immutable registry/material catalog generation for
        // a prepared frame. New live edits may publish a later generation
        // without invalidating resolution for the already-prepared frame.
        static Ref<const ArtifactResolverSnapshot>
            GetPublishedArtifactResolverSnapshot();
        static u64 GetArtifactResolverSnapshotGeneration(
            const ArtifactResolverSnapshot& snapshot);
        // Compatibility entry point for existing mesh-only tests. Publication
        // is now one atomic mesh+texture catalog generation.
        static void PublishMeshArtifactResolver(const AssetRegistry& registry);
        static bool ResolvePublishedMeshArtifact(AssetHandle asset, MeshArtifact& outArtifact, std::string& outError);
        static bool ResolvePublishedMeshArtifact(
            const ArtifactResolverSnapshot& snapshot, AssetHandle asset,
            MeshArtifact& outArtifact, std::string& outError);
        // Retained-decode entry points. Each decodes a cooked artifact at most
        // once per resolver snapshot (a failure is retained too) and returns
        // the shared immutable result. A newly published snapshot starts with
        // an empty cache, so a registry/material generation change, a hot
        // reload, or a Fab generation swap can never serve stale data from an
        // older snapshot. The by-value overloads above and below always
        // re-read the cooked file.
        static bool ResolvePublishedMeshRecord(
            const ArtifactResolverSnapshot& snapshot, AssetHandle asset,
            PublishedMeshRecord& outRecord, std::string& outError);
        // On a cache miss the decoded variant set is moved into
        // outLoadedVariants (when non-null) so the caller can upload it
        // without a second disk read.
        static bool ResolvePublishedTextureSemantics(
            const ArtifactResolverSnapshot& snapshot, AssetHandle asset,
            TextureTargetProfile preferredTarget,
            PublishedTextureSemantics& outSemantics,
            TextureArtifactVariantSet* outLoadedVariants, std::string& outError);
        static ArtifactResolverCacheStats GetArtifactResolverSnapshotCacheStats(
            const ArtifactResolverSnapshot& snapshot);
        static bool ResolvePublishedTextureArtifact(AssetHandle asset, TextureArtifact& outArtifact, std::string& outError);
        static bool ResolvePublishedTextureArtifactVariantSet(AssetHandle asset,
            TextureTargetProfile preferredTarget, TextureArtifactVariantSet& outVariants,
            std::string& outError);
        static bool ResolvePublishedTextureArtifactVariantSet(AssetHandle asset,
            TextureTargetProfile preferredTarget, TextureArtifactVariantSet& outVariants,
            u64& outCatalogGeneration, std::string& outError);
        static bool ResolvePublishedTextureArtifactVariantSet(
            const ArtifactResolverSnapshot& snapshot, AssetHandle asset,
            TextureTargetProfile preferredTarget,
            TextureArtifactVariantSet& outVariants,
            u64& outCatalogGeneration, std::string& outError);
        static bool ResolvePublishedMaterialAsset(AssetHandle asset,
            MaterialAsset& outMaterial, u64& outCatalogGeneration, std::string& outError);
        static bool ResolvePublishedMaterialAsset(
            const ArtifactResolverSnapshot& snapshot, AssetHandle asset,
            MaterialAsset& outMaterial, u64& outCatalogGeneration,
            std::string& outError);
        static u64 GetPublishedArtifactResolverGeneration();
        // Explicitly clears the immutable catalog. Renderer shutdown invokes
        // this before backend/device destruction.
        static void ClearArtifactResolvers();
        // CPU-only preparation is safe on a FrameTaskGraph worker: it consumes only
        // the immutable scene snapshot and publishes one immutable raster frame.
        static bool PrepareCurrentSceneRasterFrame();
        static std::shared_ptr<const SceneRasterFrame> GetPreparedSceneRasterFrame();
        static void PublishSceneRasterFrame(SceneRasterFrame frame);
        static std::shared_ptr<const SceneRasterFrame> GetLastSceneRasterFrame();

    };

    inline const char* ToString(RendererTimingStatus status)
    {
        switch (status)
        {
            case RendererTimingStatus::Unavailable: return "Unavailable";
            case RendererTimingStatus::Pending: return "Pending";
            case RendererTimingStatus::Ready: return "Ready";
            case RendererTimingStatus::Disjoint: return "Disjoint";
        }

        return "Unknown";
    }

    inline const char* ToString(RendererEffectiveLimitingSource source)
    {
        switch (source)
        {
            case RendererEffectiveLimitingSource::Unresolved: return "Unresolved";
            case RendererEffectiveLimitingSource::RequestedTargetCadence: return "RequestedTargetCadence";
            case RendererEffectiveLimitingSource::CpuActiveWork: return "CpuActiveWork";
            case RendererEffectiveLimitingSource::GpuWork: return "GpuWork";
            case RendererEffectiveLimitingSource::D3D12SynchronizedPresent: return "D3D12SynchronizedPresent";
            case RendererEffectiveLimitingSource::VulkanFifoPresent: return "VulkanFifoPresent";
        }
        return "Unknown";
    }
}
