#include "Engine/Core/Application.h"

#include "Engine/Core/Log.h"
#include "Engine/Diagnostics/CrashHandler.h"
#include "Engine/Events/KeyEvent.h"
#include "Engine/Events/MouseEvent.h"
#include "Engine/Jobs/FrameTaskGraph.h"
#include "Engine/Jobs/JobSystem.h"
#include "Engine/Platform/WindowBackgroundPolicy.h"
#include "Engine/RHI/Device.h"
#include "Engine/Renderer/FramePacingSmoke.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/FramePacingBenchmark.h"
#include "Engine/UI/ImGuiLayer.h"
#include "Engine/UI/UiViewportSmoke.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <thread>

#if defined(GE_PLATFORM_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOGDI
        #define NOGDI
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <Windows.h>
#endif

namespace Engine
{
    namespace
    {
        // Verification runs must not disturb the person at the desk, so no flag is needed.
        // Script children and agent shells are recognised by the window itself.
        bool IsAutomatedRun(const ApplicationCommandLineArgs& args)
        {
            for (int index = 1; index < args.Count; ++index)
            {
                const std::string_view argument = args[index];
                if (argument.rfind("--", 0) != 0)
                    continue;
                const std::string_view name = argument.substr(0, argument.find('='));
                for (const std::string_view marker : { "smoke", "capture", "benchmark" })
                {
                    if (name.find(marker) != std::string_view::npos)
                        return true;
                }
            }
            return false;
        }

        // What is still needed when the Application could not be created.
        struct LaunchFacts
        {
            std::string Name = "Spiral";
            bool Unattended = true;
            // --renderer-fallback-smoke: the rules of a person's launch without a person.
            bool FallbackSmoke = false;
        };
        LaunchFacts s_Launch;

        struct ApplicationFrameInput
        {
            u64 FrameIndex = 0;
            Timestep Delta;
            RendererInputSample InputSample;
        };

        std::string DescribeFrameTaskFailure(const FrameTaskGraphResult& result)
        {
            if (!result.GraphError.empty())
                return result.GraphError;

            for (size_t index = 0; index < result.TaskStatuses.size(); ++index)
            {
                if (result.TaskStatuses[index] == FrameTaskStatus::Failed)
                    return result.TaskErrors[index];
            }
            return "a dependency did not succeed";
        }

        void ApplySmoothFrametimeSmokePolicy(const ApplicationCommandLineArgs& args,
            std::optional<double> targetOverride = std::nullopt)
        {
            if (args.HasFlag("--frame-pacing-benchmark-responsive"))
            {
                ResolvedFramePacingPolicy responsive = Renderer::GetFramePacingPolicy();
                responsive.ProjectMode = FramePacingMode::Responsive;
                responsive.RuntimeOverride = FramePacingOverride::Responsive;
                responsive.EffectiveMode = FramePacingMode::Responsive;
                responsive.SmoothTargetFramesPerSecond.reset();
                responsive.Behavior = "no-intentional-wait";
                Renderer::SetFramePacingPolicy(responsive);
                return;
            }
            if ((!args.HasFlag("--smooth-frametime-candidate-smoke") && !args.HasFlag("--frame-pacing-benchmark"))
                || args.HasFlag("--frame-pacing-benchmark-responsive"))
                return;

            ResolvedFramePacingPolicy policy = Renderer::GetFramePacingPolicy();
            policy.EffectiveMode = FramePacingMode::SmoothFrametime;
            policy.ProjectMode = FramePacingMode::SmoothFrametime;
            policy.RuntimeOverride = FramePacingOverride::SmoothFrametime;
            const std::string_view targetValue = args.GetOptionValue("--smooth-frametime-target-fps");
            const double target = targetOverride.value_or(
                targetValue.empty() ? 5.0 : std::strtod(std::string(targetValue).c_str(), nullptr));
            if (!IsValidSmoothTargetFramesPerSecond(target))
                throw std::runtime_error("Smooth Frametime candidate smoke target is invalid");
            policy.SmoothTargetFramesPerSecond = target;
            const std::string_view candidate = args.GetOptionValue("--smooth-frametime-candidate");
            if (candidate == "submission-gate")
                policy.Candidate = SmoothFrametimeCandidate::SubmissionGate;
            else if (candidate.empty() || candidate == "inter-frame")
                policy.Candidate = SmoothFrametimeCandidate::InterFrame;
            else
                throw std::runtime_error("Smooth Frametime candidate smoke selector is invalid");
            policy.Behavior = policy.Candidate == SmoothFrametimeCandidate::InterFrame
                ? "benchmark-inter-frame" : "benchmark-submission-gate";
            Renderer::SetFramePacingPolicy(policy);
        }

        std::filesystem::path AbsoluteNormalizedPath(std::filesystem::path path)
        {
            std::error_code error;
            const std::filesystem::path absolute = std::filesystem::absolute(std::move(path), error);
            return error ? std::filesystem::path() : absolute.lexically_normal();
        }

#if defined(GE_PLATFORM_WINDOWS)
        std::string ReadTextFile(const std::filesystem::path& path)
        {
            std::ifstream input(path, std::ios::binary);
            return input ? std::string(std::istreambuf_iterator<char>(input), {}) : std::string();
        }

        std::string EscapeJsonString(std::string_view value)
        {
            std::string escaped;
            escaped.reserve(value.size());
            for (const char character : value)
            {
                switch (character)
                {
                    case '\\': escaped += "\\\\"; break;
                    case '"': escaped += "\\\""; break;
                    case '\n': escaped += "\\n"; break;
                    case '\r': escaped += "\\r"; break;
                    case '\t': escaped += "\\t"; break;
                    default: escaped += character; break;
                }
            }
            return escaped;
        }
#endif

        bool WriteOpticalMarkerArtifact(const Application& application, const OpticalResponseMarker& marker,
            const RendererInputSample& input, std::string_view triggerId, bool syntheticTrigger, std::string& error)
        {
            const std::string_view output = application.GetSpecification().CommandLineArgs.GetOptionValue("--optical-input-correlation-marker-output");
            if (output.empty()) { error = "optical marker output path is required"; return false; }
            const std::filesystem::path path = AbsoluteNormalizedPath(std::filesystem::path(output));
            if (path.empty() || std::filesystem::exists(path)) { error = "optical marker output is unresolved or already exists"; return false; }
#if !defined(GE_PLATFORM_WINDOWS)
            (void)marker;
            (void)input;
            (void)triggerId;
            (void)syntheticTrigger;
            error = "optical marker artifact requires Windows process/QPC identity"; return false;
#else
            LARGE_INTEGER frequency {}, tick {}; std::array<char, 32768> executable {};
            if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&tick) || !GetModuleFileNameA(nullptr, executable.data(), static_cast<DWORD>(std::size(executable)))) { error = "could not resolve optical marker process/QPC identity"; return false; }
            const RendererPresentationPolicyDiagnostics presentation = Renderer::GetPresentationPolicyDiagnostics();
            const std::filesystem::path temporary = path.string() + ".tmp." + std::to_string(GetCurrentProcessId());
            std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
            stream << "{\n  \"schema\":1,\n  \"runId\":\"optical-" << GetCurrentProcessId() << "-" << tick.QuadPart << "\",\n  \"processId\":" << GetCurrentProcessId()
                << ",\n  \"executablePath\":\"" << EscapeJsonString(AbsoluteNormalizedPath(executable.data()).string()) << "\",\n  \"qpcFrequency\":" << frequency.QuadPart << ",\n  \"qpcTick\":" << tick.QuadPart
                << ",\n  \"markerId\":\"" << EscapeJsonString(marker.MarkerId) << "\",\n  \"frame\":" << marker.ApplicationFrameIndex << ",\n  \"inputFrame\":" << marker.InputFrameIndex << ",\n  \"inputQpc\":" << input.QpcTick
                << ",\n  \"triggerId\":\"" << EscapeJsonString(triggerId) << "\",\n  \"triggerSource\":\"" << (syntheticTrigger ? "synthetic-smoke" : "physical-mouse-button")
                << "\",\n  \"backend\":\"" << EscapeJsonString(Renderer::GetActiveBackendName()) << "\",\n  \"requestedPresentationMode\":\"" << EscapeJsonString(ToString(presentation.Requested)) << "\",\n  \"actualPresentationMode\":\"" << EscapeJsonString(ToString(presentation.Actual)) << "\",\n  \"presentationGeneration\":" << presentation.SwapchainGeneration
                << ",\n  \"unavailable\":{\"panelCadence\":\"unavailable\",\"vrrActive\":\"unavailable\",\"peripheralInput\":\"unavailable\",\"clickToPhoton\":\"unavailable\"}\n}\n";
            stream.close(); if (!stream) { std::filesystem::remove(temporary); error = "could not write optical marker artifact"; return false; }
            std::error_code ec; std::filesystem::rename(temporary, path, ec); if (ec) { std::filesystem::remove(temporary); error = "could not atomically publish optical marker artifact"; return false; }
            return true;
#endif
        }

#if defined(GE_PLATFORM_WINDOWS)
        u32 AttachmentTimeoutMilliseconds(const ApplicationCommandLineArgs& args)
        {
            const std::string_view value = args.GetOptionValue("--frame-pacing-benchmark-attachment-timeout-ms");
            if (value.empty())
                return 30000;
            const std::string timeoutText(value);
            char* end = nullptr;
            const long parsed = std::strtol(timeoutText.c_str(), &end, 10);
            if (end == timeoutText.c_str() || *end != '\0' || parsed < 100 || parsed > 60000)
                throw std::runtime_error("frame pacing attachment timeout must be in the inclusive 100-60000 ms range");
            return static_cast<u32>(parsed);
        }
#endif

        std::optional<FramePacingBenchmarkIdentity> WaitForFramePacingAttachment(const Application& application)
        {
            const ApplicationCommandLineArgs& args = application.GetSpecification().CommandLineArgs;
            const std::string_view readinessValue = args.GetOptionValue("--frame-pacing-benchmark-attachment-readiness");
            if (readinessValue.empty())
                return std::nullopt;
            if (!args.HasFlag("--frame-pacing-benchmark"))
                throw std::runtime_error("frame pacing attachment requires --frame-pacing-benchmark");
            const std::string_view releaseValue = args.GetOptionValue("--frame-pacing-benchmark-attachment-release");
            const std::string_view artifactValue = args.GetOptionValue("--frame-pacing-benchmark-output");
            if (releaseValue.empty() || artifactValue.empty())
                throw std::runtime_error("frame pacing attachment requires release and benchmark-output paths");
#if !defined(GE_PLATFORM_WINDOWS)
            throw std::runtime_error("frame pacing attachment requires Windows QueryPerformanceCounter identity");
#else
            LARGE_INTEGER frequency {}, tick {};
            if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&tick) || frequency.QuadPart <= 0 || tick.QuadPart <= 0)
                throw std::runtime_error("frame pacing attachment could not query Windows performance counter identity");
            std::array<char, 32768> executable {};
            const DWORD length = GetModuleFileNameA(nullptr, executable.data(), static_cast<DWORD>(std::size(executable)));
            if (length == 0 || length >= std::size(executable))
                throw std::runtime_error("frame pacing attachment could not resolve canonical executable path");
            const std::filesystem::path readinessPath = AbsoluteNormalizedPath(std::filesystem::path(readinessValue));
            const std::filesystem::path releasePath = AbsoluteNormalizedPath(std::filesystem::path(releaseValue));
            const std::filesystem::path artifactPath = AbsoluteNormalizedPath(std::filesystem::path(artifactValue));
            if (readinessPath.empty() || releasePath.empty() || artifactPath.empty())
                throw std::runtime_error("frame pacing attachment paths must be resolvable");
            const u32 processId = static_cast<u32>(GetCurrentProcessId());
            const std::string runId = "frame-pacing-" + std::to_string(processId) + "-" + std::to_string(static_cast<u64>(tick.QuadPart));
            FramePacingBenchmarkCondition condition;
            condition.RunId = runId;
            condition.ProcessId = processId;
            condition.ExecutablePath = AbsoluteNormalizedPath(std::filesystem::path(executable.data())).string();
            condition.QpcFrequency = static_cast<u64>(frequency.QuadPart);
            condition.Backend = Renderer::GetActiveBackendName();
            condition.TargetFramesPerSecond = std::strtod(std::string(args.GetOptionValue("--smooth-frametime-target-fps")).c_str(), nullptr);
            condition.Policy = Renderer::GetFramePacingPolicy();
            const RendererPresentationPolicyDiagnostics presentation = Renderer::GetPresentationPolicyDiagnostics();
            condition.RequestedPresentationPolicy = ToString(presentation.Requested);
            condition.PresentationCapability = presentation.Capability;
            condition.PresentationMode = ToString(presentation.Actual);
            condition.PresentationFallback = presentation.FallbackReason;
            condition.PresentationGeneration = presentation.SwapchainGeneration;
            condition.SyncMode = PresentationSyncEncoding(presentation.Actual);
            condition.VrrMode = "unavailable";
            condition.TearingMode = presentation.PresentAllowsTearing ? "allowed" : "disabled";
            if (const RHI::DeviceCapabilities* capabilities = Renderer::GetDeviceCapabilities())
            {
                condition.Adapter = capabilities->Identity.Name;
                condition.AdapterStableId = capabilities->Identity.StableId;
            }
            FramePacingBenchmarkAttachmentReadiness readiness;
            readiness.RunId = runId;
            readiness.ProcessId = processId;
            readiness.ExecutablePath = condition.ExecutablePath;
            readiness.QpcFrequency = condition.QpcFrequency;
            readiness.QpcTick = static_cast<u64>(tick.QuadPart);
            readiness.BenchmarkArtifactPath = artifactPath.string();
            readiness.Condition = std::move(condition);
            std::string error;
            if (!FramePacingBenchmarkCapture::WriteAttachmentReadiness(readiness, readinessPath, error))
                throw std::runtime_error("frame pacing attachment readiness publish failed: " + error);
            Log::Info("FramePacingAttachmentV1 state=ready runId=", readiness.RunId, " pid=", readiness.ProcessId,
                " qpcFrequency=", readiness.QpcFrequency, " qpcTick=", readiness.QpcTick);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(AttachmentTimeoutMilliseconds(args));
            while (std::chrono::steady_clock::now() < deadline)
            {
                if (std::filesystem::exists(releasePath))
                {
                    if (!FramePacingBenchmarkCapture::IsValidAttachmentRelease(readiness, ReadTextFile(releasePath), error))
                    {
                        Log::Error("FramePacingAttachmentV1 state=rejected reason=", error);
                        throw std::runtime_error("frame pacing attachment release rejected: " + error);
                    }
                    Log::Info("FramePacingAttachmentV1 state=released runId=", readiness.RunId, " pid=", readiness.ProcessId);
                    return FramePacingBenchmarkIdentity { readiness.RunId, readiness.ProcessId, readiness.ExecutablePath, readiness.QpcFrequency };
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Log::Error("FramePacingAttachmentV1 state=timeout runId=", readiness.RunId, " pid=", readiness.ProcessId);
            throw std::runtime_error("frame pacing attachment timed out waiting for supervisor release");
#endif
        }
    }

    Application* Application::s_Instance = nullptr;

    const char* ApplicationCommandLineArgs::operator[](int index) const
    {
        if (index < 0 || index >= Count)
            throw std::out_of_range("Application command-line argument index is out of range");
        return Args[index];
    }

    bool ApplicationCommandLineArgs::HasFlag(std::string_view flag) const
    {
        for (int i = 0; i < Count; ++i)
        {
            if (Args[i] == flag)
                return true;
        }

        return false;
    }

    std::string_view ApplicationCommandLineArgs::GetOptionValue(std::string_view option) const
    {
        const std::string prefix = std::string(option) + "=";
        for (int i = 0; i < Count; ++i)
        {
            const std::string_view argument = Args[i];
            if (argument.starts_with(prefix))
                return argument.substr(prefix.size());
            if (argument == option && i + 1 < Count)
                return Args[i + 1];
        }

        return {};
    }

    namespace
    {
        // Upper bound on one minimized-loop wait. Short enough that CEF pumping
        // and download polling keep a roughly 60 Hz cadence while no window
        // event arrives, long enough that the loop sleeps instead of spinning.
        constexpr double kMinimizedEventWaitSeconds = 0.016;
    }

    Application::Application(ApplicationSpecification specification)
        : m_Specification(std::move(specification))
    {
        if (s_Instance)
            throw std::logic_error("Application already exists");
        s_Instance = this;

        try
        {
            if (!m_Specification.WorkingDirectory.empty())
                std::filesystem::current_path(m_Specification.WorkingDirectory);

            // The detached-window smoke runs a baseline, a measured phase with the
            // window, its destruction and the texture drain, so it needs more frames
            // than the other Vulkan smokes grant. It closes the application itself.
            if (m_Specification.CommandLineArgs.HasFlag("--ui-viewport-smoke") && m_Specification.MaxFrames != 0)
                m_Specification.MaxFrames = std::max<u32>(m_Specification.MaxFrames, UiViewportSmoke::kFrameBudget);

            m_Specification.Window.Title = m_Specification.Name;
            m_Specification.Window.Background = IsAutomatedRun(m_Specification.CommandLineArgs);
            s_Launch = { m_Specification.Name,
                IsUnattendedLaunch(m_Specification, ResolveBackgroundWindow(m_Specification.Window.Background)),
                !m_Specification.CommandLineArgs.GetOptionValue("--renderer-fallback-smoke").empty() };
            m_Window = Window::Create(m_Specification.Window);
            m_Window->SetEventCallback(GE_BIND_EVENT_FN(Application::OnEvent));

            // Until an API runs, a crash report must not name the one that failed before it.
            CrashHandler::SetApplicationName(m_Specification.Name);
            Renderer::Initialize();
            CrashHandler::SetApplicationName(m_Specification.Name + " (" + Renderer::GetActiveBackendName() + ")");
        }
        catch (...)
        {
            s_Instance = nullptr;
            throw;
        }
    }

    Application::~Application()
    {
        // Layers may need the live window, renderer, and Application singleton
        // while releasing cursor capture and native UI resources.
        m_LayerStack.Clear();
        m_ImGuiLayer = nullptr;
        Renderer::Shutdown();
        s_Instance = nullptr;
    }

    bool Application::IsUnattended()
    {
        return s_Launch.Unattended;
    }

    bool IsUnattendedLaunch(const ApplicationSpecification& specification, bool backgroundWindow)
    {
        return specification.Window.Headless || backgroundWindow || IsAutomatedRun(specification.CommandLineArgs);
    }

    Application* StartApplication(ApplicationCommandLineArgs args, Application* (*create)(ApplicationCommandLineArgs))
    {
        try
        {
            return create(args);
        }
        catch (const std::exception& failure)
        {
            if (!Renderer::FallBackAfterFailedStart(failure.what()))
                throw;
        }
        return create(args);
    }

    void ShowFailureToPerson(std::string_view reason, bool started)
    {
        const std::string text = s_Launch.Name + (started ? " has to close." : " could not start.") + "\n\n" + std::string(reason);
        if (s_Launch.FallbackSmoke)
        {
            // A test must not open the window, so it checks the decision and the text.
            std::string line = text;
            std::replace(line.begin(), line.end(), '\n', '|');
            Log::Info("FailureMessageV1 decision=show title=", s_Launch.Name, " text=", line);
            return;
        }
        if (s_Launch.Unattended)
            return;
#if defined(GE_PLATFORM_WINDOWS)
        const auto widen = [](const std::string& value)
        {
            const int size = static_cast<int>(value.size());
            std::wstring wide(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, value.data(), size, nullptr, 0)), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, value.data(), size, wide.data(), static_cast<int>(wide.size()));
            return wide;
        };
        MessageBoxW(nullptr, widen(text).c_str(), widen(s_Launch.Name).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#endif
    }

    void DestroyApplicationThenShutdownJobs(Application* application)
    {
        delete application;
        JobSystem::Get().Shutdown();
    }

    Application& Application::Get()
    {
        if (!s_Instance)
            throw std::logic_error("Application has not been created");
        return *s_Instance;
    }

    void Application::Run()
    {
        Log::Info("Running application: ", m_Specification.Name);

        auto lastFrameTime = std::chrono::steady_clock::now();
        std::optional<FramePacingSmoke> pacingSmoke;

        while (m_Running && !m_Window->ShouldClose())
        {
            ApplySmoothFrametimeSmokePolicy(m_Specification.CommandLineArgs,
                m_SmoothFrametimeTargetChangeApplied
                    ? std::optional<double>(m_SmoothFrametimeNewTargetFramesPerSecond) : std::nullopt);
            if (!m_FramePacingAttachmentCheckResolved)
            {
                m_FramePacingAttachmentCheckResolved = true;
                if (const std::optional<FramePacingBenchmarkIdentity> identity = WaitForFramePacingAttachment(*this))
                {
                    m_FramePacingAttachmentReleased = true;
                    m_FramePacingAttachmentRunId = identity->RunId;
                    m_FramePacingAttachmentProcessId = identity->ProcessId;
                    m_FramePacingAttachmentExecutablePath = identity->ExecutablePath;
                    m_FramePacingAttachmentQpcFrequency = identity->QpcFrequency;
                }
            }
            constexpr u32 benchmarkWarmupFrames = 30;
            if (m_Specification.CommandLineArgs.HasFlag("--frame-pacing-benchmark") && !m_FramePacingBenchmarkStarted && m_FrameIndex >= benchmarkWarmupFrames)
            {
                const std::string_view targetValue = m_Specification.CommandLineArgs.GetOptionValue("--smooth-frametime-target-fps");
                const size_t sampleCount = ResolveFramePacingBenchmarkSampleCount(
                    m_Specification.CommandLineArgs.GetOptionValue("--frame-pacing-benchmark-frames"));
                Renderer::BeginFramePacingBenchmark(sampleCount, targetValue.empty() ? 0.0 : std::strtod(std::string(targetValue).c_str(), nullptr), benchmarkWarmupFrames,
                    { m_FramePacingAttachmentRunId, m_FramePacingAttachmentProcessId,
                        m_FramePacingAttachmentExecutablePath, m_FramePacingAttachmentQpcFrequency });
                m_FramePacingBenchmarkStarted = true;
            }
            if (!pacingSmoke && m_Specification.CommandLineArgs.HasFlag("--smooth-frametime-candidate-smoke"))
                pacingSmoke.emplace(Renderer::GetFramePacingPolicy().SmoothTargetFramesPerSecond.value());
            const bool targetChangeSmoke = m_Specification.CommandLineArgs.HasFlag("--smooth-frametime-target-change-smoke");
            if (targetChangeSmoke && !m_SmoothFrametimeTargetChangeApplied && m_FrameIndex == 2)
            {
                ResolvedFramePacingPolicy policy = Renderer::GetFramePacingPolicy();
                const std::string_view targetValue = m_Specification.CommandLineArgs.GetOptionValue("--smooth-frametime-target-change-fps");
                const double newTarget = targetValue.empty() ? 1000.0 : std::strtod(std::string(targetValue).c_str(), nullptr);
                if (!policy.SmoothTargetFramesPerSecond || !IsValidSmoothTargetFramesPerSecond(newTarget))
                    throw std::runtime_error("Smooth Frametime target-change smoke requires valid old and new targets");
                m_SmoothFrametimeOldTargetFramesPerSecond = *policy.SmoothTargetFramesPerSecond;
                m_SmoothFrametimeNewTargetFramesPerSecond = newTarget;
                policy.SmoothTargetFramesPerSecond = newTarget;
                Renderer::SetFramePacingPolicy(policy);
                m_SmoothFrametimeTargetChangeApplied = true;
                Log::Info("SmoothFrametimeTargetChangeV1 state=published oldTargetFps=", m_SmoothFrametimeOldTargetFramesPerSecond,
                    " newTargetFps=", m_SmoothFrametimeNewTargetFramesPerSecond, " applicationFrame=", m_FrameIndex,
                    " firstControlPoint=next-valid-frame-boundary");
            }
            // The smoke's own record of the target: the renderer's could ignore the change.
            const double pacingSmokeTarget = m_SmoothFrametimeTargetChangeApplied ? m_SmoothFrametimeNewTargetFramesPerSecond
                : pacingSmoke ? pacingSmoke->FirstTargetFramesPerSecond : 0.0;
            if (pacingSmoke)
                Renderer::SetScriptedFrameMilliseconds(pacingSmoke->NextFrameMilliseconds(pacingSmokeTarget));
            const FramePacingWaitResult preFramePacing = Renderer::WaitForInterFrameBeforeFrame();
            const auto now = std::chrono::steady_clock::now();
            const std::chrono::duration<float> delta = now - lastFrameTime;
            lastFrameTime = now;
            Timestep timestep(delta.count());

            // Latch the minimized state once. The poll inside either branch can
            // deliver a resize synchronously and flip m_Minimized, and every later
            // decision of this iteration (renderer frame, ImGui frame, OnUiRender)
            // must agree with the branch that was actually taken.
            const bool renderedFrame = !m_Minimized;
            if (renderedFrame)
            {
                Renderer::BeginFrame(m_FrameIndex, preFramePacing);
                m_OpticalTriggerArmed = !m_OpticalCapturePublished
                    && (m_Specification.CommandLineArgs.HasFlag("--optical-input-correlation-smoke")
                        || !m_Specification.CommandLineArgs.GetOptionValue("--optical-input-correlation-marker-output").empty());
                m_Window->PollEvents();
                const std::optional<RendererInputSample> inputSample = Renderer::RecordInputSample(m_FrameIndex);
                if (!inputSample)
                    throw std::logic_error("input sample did not preserve the active frame lifecycle invariant");
                if (m_Specification.CommandLineArgs.HasFlag("--optical-input-correlation-smoke") && m_FrameIndex == 1 && m_OpticalTriggerId.empty())
                { m_OpticalTriggerSynthetic = true; m_OpticalTriggerId = "synthetic-smoke-" + std::to_string(++m_OpticalTriggerSequence); }
                if (!m_OpticalTriggerId.empty())
                {
                    OpticalResponseMarker marker;
                    marker.MarkerId = "optical-smoke-frame-" + std::to_string(m_FrameIndex);
                    marker.ApplicationFrameIndex = m_FrameIndex;
                    marker.InputFrameIndex = inputSample->FrameIndex;
                    marker.InputQpcTick = inputSample->QpcTick;
                    if (!Renderer::ScheduleOpticalResponseMarker(marker))
                        throw std::runtime_error("optical response marker rejected its exact input/frame identity");
                    std::string artifactError;
                    if (!WriteOpticalMarkerArtifact(*this, marker, *inputSample, m_OpticalTriggerId, m_OpticalTriggerSynthetic, artifactError))
                        throw std::runtime_error("optical marker artifact publication failed: " + artifactError);
                    m_OpticalCapturePublished = true;
                    Log::Info("OpticalInputCorrelationSmokeV1 markerId=", marker.MarkerId,
                        " frame=", marker.ApplicationFrameIndex, " inputFrame=", marker.InputFrameIndex,
                        " panelCadence=unavailable vrr=unavailable peripheralInput=unavailable clickToPhoton=unavailable result=armed");
                    m_OpticalTriggerId.clear(); m_OpticalTriggerArmed = false;
                }

                FramePublication<ApplicationFrameInput> frameInput;
                FrameTaskGraph frameTasks;

                FrameTaskDescription publishInput;
                publishInput.Name = "Frame.PublishInput";
                publishInput.Lane = FrameTaskLane::CallingThread;
                publishInput.Execute = [&]() { frameInput.Stage({ m_FrameIndex, timestep, *inputSample }); };
                publishInput.Publication = frameInput.GetState();
                const FrameTaskId publishInputTask = frameTasks.AddTask(std::move(publishInput));

                FrameTaskDescription updateLayers;
                updateLayers.Name = "Frame.UpdateLayers";
                updateLayers.Lane = FrameTaskLane::CallingThread;
                updateLayers.Dependencies = { publishInputTask };
                updateLayers.Execute = [&]()
                {
                    Renderer::RecordFrameLifecyclePhase(m_FrameIndex, RendererFrameLifecyclePhase::InputSimulation);
                    const std::shared_ptr<const ApplicationFrameInput> input = frameInput.Read();
                    if (!input)
                        throw std::logic_error("frame input was not published");
                    for (auto& layer : m_LayerStack)
                        layer->OnUpdate(input->Delta);
                };
                const FrameTaskId updateTask = frameTasks.AddTask(std::move(updateLayers));

                FrameTaskDescription prepareSceneRaster;
                prepareSceneRaster.Name = "Frame.PrepareSceneRaster";
                prepareSceneRaster.Dependencies = { updateTask };
                prepareSceneRaster.Lane = FrameTaskLane::Worker;
                prepareSceneRaster.Execute = []()
                {
                    if (!Renderer::PrepareCurrentSceneRasterFrame())
                        throw std::logic_error("scene raster preparation did not receive a scene snapshot");
                };
                const FrameTaskId prepareSceneRasterTask = frameTasks.AddTask(std::move(prepareSceneRaster));

                FrameTaskDescription renderLayers;
                renderLayers.Name = "Frame.RenderLayers";
                renderLayers.Lane = FrameTaskLane::CallingThread;
                renderLayers.Dependencies = { prepareSceneRasterTask };
                renderLayers.Execute = [&]()
                {
                    // Editor settings publish during InputSimulation. Reapply the
                    // explicit benchmark condition before render/submission so the
                    // recorded condition cannot silently drift to project UI state.
                    ApplySmoothFrametimeSmokePolicy(m_Specification.CommandLineArgs,
                        m_SmoothFrametimeTargetChangeApplied
                            ? std::optional<double>(m_SmoothFrametimeNewTargetFramesPerSecond) : std::nullopt);
                    for (auto& layer : m_LayerStack)
                        layer->OnRender();
                };
                frameTasks.AddTask(std::move(renderLayers));

                size_t completedProfileEvents = 0;
                FrameTaskExecutionOptions taskOptions;
                taskOptions.FrameIndex = m_FrameIndex;
                taskOptions.Mode = m_Specification.CommandLineArgs.HasFlag("--frame-task-single-thread")
                    ? FrameTaskExecutionMode::DeterministicSingleThread
                    : FrameTaskExecutionMode::Parallel;
                const bool sceneRasterPreparationSmoke = m_Specification.CommandLineArgs.HasFlag("--scene-raster-preparation-smoke");
                std::optional<FrameTaskProfileEvent> sceneRasterPreparationEvent;
                if (m_Specification.CommandLineArgs.HasFlag("--frame-task-graph-smoke") || sceneRasterPreparationSmoke)
                {
                    taskOptions.ProfileHook = [&](const FrameTaskProfileEvent& event)
                    {
                        if (event.Phase == FrameTaskProfilePhase::End)
                            ++completedProfileEvents;
                        if (event.Phase == FrameTaskProfilePhase::End && event.Task == prepareSceneRasterTask)
                            sceneRasterPreparationEvent = event;
                    };
                }

                const FrameTaskGraphResult taskResult = frameTasks.Execute(JobSystem::Get(), taskOptions);
                if (!taskResult.Succeeded())
                    throw std::runtime_error("CPU frame task graph failed: " + DescribeFrameTaskFailure(taskResult));
                if (m_Specification.CommandLineArgs.HasFlag("--frame-task-graph-smoke") && m_FrameIndex == 0)
                {
                    const std::shared_ptr<const ApplicationFrameInput> publishedInput = frameInput.Read();
                    if (!publishedInput || publishedInput->FrameIndex != m_FrameIndex || completedProfileEvents != frameTasks.GetTaskCount())
                        throw std::runtime_error("CPU frame task graph smoke did not publish or profile every task");
                    Log::Info("CPU frame task graph smoke passed: frame=", m_FrameIndex,
                        ", tasks=", frameTasks.GetTaskCount(),
                        ", mode=", taskOptions.Mode == FrameTaskExecutionMode::DeterministicSingleThread ? "single-thread" : "parallel");
                }
                if (sceneRasterPreparationSmoke && m_FrameIndex == 0)
                {
                    const std::shared_ptr<const SceneRenderSnapshot> snapshot = Renderer::GetSceneRenderSnapshot();
                    const std::shared_ptr<const SceneRasterFrame> prepared = Renderer::GetPreparedSceneRasterFrame();
                    const bool expectedWorker = taskOptions.Mode == FrameTaskExecutionMode::Parallel;
                    if (!snapshot || !prepared || !sceneRasterPreparationEvent
                        || prepared->SnapshotFrameIndex != snapshot->FrameIndex
                        // In parallel the caller may run it only as the graph's fallback for busy workers.
                        || (expectedWorker && sceneRasterPreparationEvent->WorkerIndex == kInvalidJobWorkerIndex
                            && !sceneRasterPreparationEvent->CallerFallback)
                        || (!expectedWorker && sceneRasterPreparationEvent->WorkerIndex != kInvalidJobWorkerIndex))
                    {
                        throw std::runtime_error("scene raster preparation smoke did not use the declared task lane or publish its immutable frame");
                    }
                    Log::Info("SceneRasterPreparationV1 mode=",
                        expectedWorker ? "parallel" : "single-thread",
                        " task=Frame.PrepareSceneRaster worker=",
                        sceneRasterPreparationEvent->WorkerIndex == kInvalidJobWorkerIndex ? "caller" : std::to_string(sceneRasterPreparationEvent->WorkerIndex),
                        " snapshot=", prepared->SnapshotFrameIndex,
                        " instances=", prepared->Instances.size(),
                        " result=pass");
                }

                Renderer::EndFrame();
            }
            else
            {
                // A minimized window has no active renderer timing frame, but it
                // must still dispatch resize and close callbacks. Block on the
                // platform event queue for a bounded interval instead of spinning:
                // nothing presents, so no vsync or swapchain wait paces this loop.
                m_Window->WaitEvents(kMinimizedEventWaitSeconds);
            }

            // One decision per iteration: the UI phase runs only when this
            // iteration rendered a frame and the window is still drawable after
            // the poll, so Begin, OnUiRender and End always agree and no layer
            // draws ImGui outside a frame scope.
            const bool uiFrameActive = renderedFrame && !m_Minimized;
            if (uiFrameActive)
            {
                if (m_ImGuiLayer)
                    m_ImGuiLayer->Begin();

                for (auto& layer : m_LayerStack)
                    layer->OnUiRender();

                if (m_ImGuiLayer)
                    m_ImGuiLayer->End();
            }
            else
            {
                // Pages, downloads and other background services keep running
                // while the window is minimized.
                for (auto& layer : m_LayerStack)
                    layer->OnBackgroundUpdate();
            }

            if (pacingSmoke && uiFrameActive)
            {
                const std::string problem = pacingSmoke->Check(Renderer::GetLastFrameTiming(), pacingSmokeTarget,
                    Renderer::GetLastCompletedFrameTiming().GpuMilliseconds);
                if (!problem.empty())
                    throw std::runtime_error("Smooth Frametime candidate smoke, frame " + std::to_string(m_FrameIndex) + ": " + problem);
            }

            if (const RendererFrameTiming& timing = Renderer::GetLastFrameTiming();
                (m_Specification.CommandLineArgs.HasFlag("--frame-lifecycle-telemetry-smoke")
                    || m_Specification.CommandLineArgs.HasFlag("--smooth-frametime-candidate-smoke"))
                && !m_FrameLifecycleTelemetrySmokeComplete
                && (!pacingSmoke || pacingSmoke->IsComplete())
                && Renderer::GetLastFrameTiming().HasGpuCompletionObservation
                && (!targetChangeSmoke || (m_SmoothFrametimeTargetChangeApplied
                    && timing.FramePacingPolicy.SmoothTargetFramesPerSecond
                    && *timing.FramePacingPolicy.SmoothTargetFramesPerSecond == m_SmoothFrametimeNewTargetFramesPerSecond)))
            {
                const bool d3d12 = Renderer::GetActiveBackend() == RendererBackend::NVRHID3D12;
                const bool vulkan = Renderer::GetActiveBackend() == RendererBackend::NVRHIVulkan;
                if (!HasValidFrameLifecycleTelemetry(timing, d3d12, vulkan))
                {
                    throw std::runtime_error("frame lifecycle telemetry smoke did not preserve the required trace/fallback contract");
                }
                if (pacingSmoke)
                    Log::Info("SmoothFrametimeScriptedFramesV1 backend=", Renderer::GetActiveBackendName(),
                        " candidate=", ToString(timing.FramePacingPolicy.Candidate), " ", pacingSmoke->Describe(), " result=pass");
                Log::Info(pacingSmoke ? "SmoothFrametimeCandidateSmokeV1 backend=" : "FrameLifecycleTelemetryV1 backend=", Renderer::GetActiveBackendName(),
                    " frame=", timing.FrameIndex,
                    " phases=frame-start,input-sample,input-simulation,render-submission,present-begin,present-end",
                    " candidate=", ToString(timing.FramePacingPolicy.Candidate),
                    " intentionalWait=", pacingSmoke ? std::to_string(timing.IntentionalPacingMilliseconds) : "not-applied:0",
                    " startToStartMs=", timing.StartToStartMilliseconds,
                    " cpuActiveMs=", timing.CpuActiveMilliseconds,
                    " gpuCompletion=observed completedFrame=", timing.LastGpuCompletionObservedFrameIndex,
                    " completionSwapchainGeneration=", timing.Presentation.SwapchainGeneration,
                    " requestedTargetFps=", timing.FramePacingPolicy.SmoothTargetFramesPerSecond.value_or(0.0),
                    " cadencePreviousFrame=", timing.CadencePreviousFrameIndex ? std::to_string(*timing.CadencePreviousFrameIndex) : "unavailable",
                    " effectiveLimiter=", ToString(timing.EffectiveLimitingSource),
                    " limitingSourceFrame=", timing.EffectiveLimitingSourceFrameIndex ? std::to_string(*timing.EffectiveLimitingSourceFrameIndex) : "unavailable",
                    " inputLatencySourceFrame=", timing.InputLatencySourceFrameIndex ? std::to_string(*timing.InputLatencySourceFrameIndex) : "unavailable",
                    " inputToSimulationMs=", timing.InputToSimulationMilliseconds ? std::to_string(*timing.InputToSimulationMilliseconds) : "unavailable",
                    " inputToSubmitMs=", timing.InputToRenderSubmissionMilliseconds ? std::to_string(*timing.InputToRenderSubmissionMilliseconds) : "unavailable",
                    " inputToPresentMs=", timing.InputToPresentMilliseconds ? std::to_string(*timing.InputToPresentMilliseconds) : "unavailable",
                    targetChangeSmoke ? " targetChange=applied" : " targetChange=not-requested",
                    targetChangeSmoke ? " oldTargetFps=" + std::to_string(m_SmoothFrametimeOldTargetFramesPerSecond) : std::string(),
                    targetChangeSmoke ? " newTargetFps=" + std::to_string(m_SmoothFrametimeNewTargetFramesPerSecond) : std::string(),
                    " mandatoryWaits=", d3d12 ? "dxgi-latency" : "vulkan-acquire+fence",
                    " inputToDisplay=unavailable clickToPhoton=unavailable inputLatency=unavailable display=unavailable replacementDrop=unavailable result=pass");
                m_FrameLifecycleTelemetrySmokeComplete = true;
            }

            if (m_Specification.CommandLineArgs.HasFlag("--vulkan-render-smoke") && m_FrameIndex == 0)
            {
                const u32 resizedWidth = m_Window->GetWidth() > 128 ? m_Window->GetWidth() - 64 : m_Window->GetWidth();
                const u32 resizedHeight = m_Window->GetHeight() > 128 ? m_Window->GetHeight() - 64 : m_Window->GetHeight();
                m_Window->SetSize(resizedWidth, resizedHeight);
                Log::Info("Vulkan render smoke requested window resize to ", resizedWidth, "x", resizedHeight);
            }

            if (m_Specification.CommandLineArgs.HasFlag("--vulkan-render-smoke"))
            {
                const RendererPresentationTiming& presentation = Renderer::GetLastFrameTiming().Presentation;
                const bool requiresLifecycleObservation = m_Specification.CommandLineArgs.HasFlag("--frame-lifecycle-telemetry-smoke")
                    || m_Specification.CommandLineArgs.HasFlag("--smooth-frametime-candidate-smoke");
                const bool requiresPresentationPolicySmoke = m_Specification.CommandLineArgs.HasFlag("--presentation-policy-smoke");
                const bool requiresGraphGpuTiming = m_Specification.CommandLineArgs.HasFlag("--scene-viewport-render-graph-smoke");
                const bool graphGpuTimingComplete = !requiresGraphGpuTiming
                    || Renderer::GetLastCompletedFrameTiming().GpuStatus == RendererTimingStatus::Ready;
                if (Renderer::GetActiveBackend() == RendererBackend::NVRHIVulkan
                    && (!m_ImGuiLayer || !m_ImGuiLayer->IsViewportSmokePending())
                    && (!requiresLifecycleObservation || m_FrameLifecycleTelemetrySmokeComplete)
                    && (!requiresPresentationPolicySmoke || m_FrameIndex >= 5)
                    && graphGpuTimingComplete
                    && presentation.SwapchainGeneration >= 2
                    && presentation.LastSuccessfulPresentGeneration == presentation.SwapchainGeneration)
                {
                    Close();
                }
            }

            ++m_FrameIndex;
            if (m_Specification.MaxFrames != 0 && m_FrameIndex >= m_Specification.MaxFrames)
                Close();
        }

        if (m_Specification.CommandLineArgs.HasFlag("--ui-viewport-smoke") && (!m_ImGuiLayer || !m_ImGuiLayer->HasViewportSmokeFinished()))
            throw std::runtime_error("UI viewport smoke did not finish within its frame budget");
        if (m_Specification.CommandLineArgs.HasFlag("--vulkan-render-smoke"))
        {
            const RendererFrameTiming& timing = Renderer::GetLastFrameTiming();
            if (Renderer::GetActiveBackend() != RendererBackend::NVRHIVulkan
                || timing.Presentation.SwapchainGeneration < 2
                || timing.Presentation.LastSuccessfulPresentGeneration != timing.Presentation.SwapchainGeneration)
            {
                Log::Error("Vulkan render smoke stopped at swapchain generation ",
                    timing.Presentation.SwapchainGeneration,
                    " with last successful present generation ",
                    timing.Presentation.LastSuccessfulPresentGeneration);
                throw std::runtime_error("Vulkan render smoke did not complete a successful presentation after resize");
            }
            Log::Info("Vulkan render smoke verified native ImGui presentation after resize");
        }
        if ((m_Specification.CommandLineArgs.HasFlag("--frame-lifecycle-telemetry-smoke")
                || m_Specification.CommandLineArgs.HasFlag("--smooth-frametime-candidate-smoke")) && !m_FrameLifecycleTelemetrySmokeComplete)
            throw std::runtime_error("frame lifecycle telemetry smoke did not observe GPU completion within its frame budget");
        if (m_Specification.CommandLineArgs.HasFlag("--frame-pacing-benchmark"))
        {
            const std::shared_ptr<const FramePacingBenchmarkSnapshot> snapshot = Renderer::GetFramePacingBenchmarkSnapshot();
            const std::string_view output = m_Specification.CommandLineArgs.GetOptionValue("--frame-pacing-benchmark-output");
            std::string error;
            if (!snapshot || snapshot->Frames.size() < 2 || output.empty() || !FramePacingBenchmarkCapture::WriteArtifacts(*snapshot, std::filesystem::path(output), error))
                throw std::runtime_error("frame pacing benchmark capture did not produce a complete artifact: " + error);
            const size_t gpuHeadroomFrames = static_cast<size_t>(std::count_if(snapshot->Frames.begin(), snapshot->Frames.end(), [](const RendererFrameTiming& timing)
                { return timing.GpuHeadroomMilliseconds.has_value(); }));
            Log::Info("FramePacingBenchmarkV1 frames=", snapshot->Frames.size(), " p99Ms=", snapshot->Summary.StartToStartP99Milliseconds,
                " display=unavailable inputLatency=unavailable gpuHeadroomFrames=", gpuHeadroomFrames, " result=pass");
            if (m_Specification.CommandLineArgs.HasFlag("--renderer-frame-trace"))
            {
                std::map<std::string, std::vector<double>> passSamples;
                std::vector<double> unaccountedSamples;
                for (const RendererFrameTiming& timing : snapshot->Frames)
                {
                    double accountedMilliseconds = 0.0;
                    for (const RendererPassTiming& pass : timing.Passes)
                    {
                        passSamples[pass.Name].push_back(pass.CpuMilliseconds);
                        accountedMilliseconds += pass.CpuMilliseconds;
                    }
                    unaccountedSamples.push_back(std::max(0.0, timing.CpuActiveMilliseconds - accountedMilliseconds));
                }
                const auto percentile = [](std::vector<double> samples, double quantile)
                {
                    std::sort(samples.begin(), samples.end());
                    const size_t index = static_cast<size_t>(std::floor(static_cast<double>(samples.size() - 1) * quantile));
                    return samples[index];
                };
                for (const auto& [name, samples] : passSamples)
                    Log::Info("RendererFrameTraceSummaryV1 scope=", name, " samples=", samples.size(),
                        " p50Ms=", percentile(samples, 0.50), " p95Ms=", percentile(samples, 0.95));
                Log::Info("RendererFrameTraceSummaryV1 scope=UnaccountedEditorAndFrameWork samples=", unaccountedSamples.size(),
                    " p50Ms=", percentile(unaccountedSamples, 0.50), " p95Ms=", percentile(unaccountedSamples, 0.95));
            }
        }

        Log::Info("Application stopped after ", m_FrameIndex, " frame(s)");
    }

    void Application::OnEvent(Event& event)
    {
        if (event.GetEventType() == EventType::KeyPressed)
        {
            const auto& key = static_cast<const KeyPressedEvent&>(event);
            Renderer::RecordInputEvent(m_FrameIndex, RendererInputEventKind::KeyPressed,
                key.GetKeyCode(), key.IsRepeat());
        }
        else if (event.GetEventType() == EventType::KeyReleased)
        {
            Renderer::RecordInputEvent(m_FrameIndex, RendererInputEventKind::KeyReleased,
                static_cast<const KeyReleasedEvent&>(event).GetKeyCode());
        }
        else if (event.GetEventType() == EventType::MouseMoved)
        {
            Renderer::RecordInputEvent(m_FrameIndex, RendererInputEventKind::MouseMoved, 0);
        }
        else if (event.GetEventType() == EventType::MouseButtonPressed)
        {
            Renderer::RecordInputEvent(m_FrameIndex, RendererInputEventKind::MouseButtonPressed,
                static_cast<const MouseButtonPressedEvent&>(event).GetMouseButton());
        }
        else if (event.GetEventType() == EventType::MouseButtonReleased)
        {
            Renderer::RecordInputEvent(m_FrameIndex, RendererInputEventKind::MouseButtonReleased,
                static_cast<const MouseButtonReleasedEvent&>(event).GetMouseButton());
        }
        if (m_OpticalTriggerArmed && m_OpticalTriggerId.empty() && event.GetEventType() == EventType::MouseButtonPressed)
        {
            m_OpticalTriggerSynthetic = false;
            const int button = static_cast<const MouseButtonPressedEvent&>(event).GetMouseButton();
            m_OpticalTriggerId = "mouse-button-" + std::to_string(button) + "-" + std::to_string(++m_OpticalTriggerSequence);
        }
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<WindowResizeEvent>(GE_BIND_EVENT_FN(Application::OnWindowResize));

        for (auto it = m_LayerStack.rbegin(); it != m_LayerStack.rend(); ++it)
        {
            if (event.Handled)
                break;

            (*it)->OnEvent(event);
        }

        // Layers go first so that one can refuse a window close (unsaved work).
        if (event.GetEventType() == EventType::WindowClose)
        {
            if (event.Handled)
                m_Window->CancelClose();
            else
                dispatcher.Dispatch<WindowCloseEvent>(GE_BIND_EVENT_FN(Application::OnWindowClose));
        }
        // A refused session end brings the window up so its question can be answered.
        if (event.GetEventType() == EventType::SessionEndQuery && event.Handled)
            m_Window->CancelClose();
    }

    Layer* Application::PushLayer(Scope<Layer> layer)
    {
        return m_LayerStack.PushLayer(std::move(layer));
    }

    Layer* Application::PushOverlay(Scope<Layer> layer)
    {
        return m_LayerStack.PushOverlay(std::move(layer));
    }

    void Application::SetImGuiLayer(ImGuiLayer* layer)
    {
        m_ImGuiLayer = layer;
    }

    void Application::Close()
    {
        m_Running = false;
        m_Window->RequestClose();
    }

    bool Application::OnWindowClose(WindowCloseEvent& event)
    {
        (void)event;
        Close();
        return true;
    }

    bool Application::OnWindowResize(WindowResizeEvent& event)
    {
        m_Minimized = event.GetWidth() == 0 || event.GetHeight() == 0;
        return false;
    }
}
