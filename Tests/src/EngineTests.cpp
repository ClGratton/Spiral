#if defined(_WIN32)
    #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0A00
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
#endif

#include "Engine/Core/Application.h"
#include "Engine/Platform/WindowBackgroundPolicy.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/LongPaths.h"
#include "Engine/Core/LayerStack.h"
#include "Engine/Core/Sha256.h"
#include "Engine/Diagnostics/CrashHandler.h"
#include "Engine/Jobs/FrameTaskGraph.h"
#include "Engine/Jobs/JobSystem.h"
#include "Engine/Math/WorldGrid.h"
#include "Engine/RenderGraph/RenderGraph.h"
#include "Engine/RHI/Device.h"
#include "Engine/RHI/SubmissionDependency.h"
#include "Engine/RHI/BufferOwnership.h"
#include "Engine/RHI/TextureOwnership.h"
#include "Engine/RHI/TextureBindingTable.h"
#include "Engine/RHI/NVRHI/NVRHID3D12Device.h"
#include "Engine/RHI/NVRHI/VulkanCompletionGarbageCollection.h"
#include "Engine/RHI/NVRHI/VulkanQueueAdmission.h"
#include "Engine/Renderer/CapabilityDiagnostics.h"
#include "Engine/Renderer/ClusteredLightGrid.h"
#include "Engine/Renderer/ColorPipelineSettings.h"
#include "Engine/Renderer/FramePacingPolicy.h"
#include "Engine/Renderer/FramePacingBenchmark.h"
#include "Engine/Renderer/FramePacingSmoke.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/AsyncShaderPackageService.h"
#include "Engine/Renderer/NVRHI/D3D12ViewportShaderReloadCoordinator.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Renderer/SceneDebugOverlayPass.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSkyAtmosphere.h"
#include "Engine/Renderer/SceneShadowMap.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/SceneLightPayload.h"
#include "Engine/Renderer/SceneMultisampling.h"
#include "Engine/Renderer/SceneRenderingSettings.h"
#include "Engine/Renderer/SpatialAntialiasingPass.h"
#include "Engine/Renderer/MeshGpuResourceCache.h"
#include "Engine/Renderer/TextureArtifactUploadPlan.h"
#include "Engine/Renderer/TextureGpuResourceCache.h"
#include "Engine/Renderer/TextureTablePublication.h"
#include "Engine/Renderer/TextureRuntimePublication.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/GltfImporter.h"
#include "Engine/Assets/LocalPackageSnapshot.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Scene/Scene.h"
#include "ExternalUrlTests.h"
#include "FabImmutableAssetTests.h"
#include "FabArchiveTests.h"
#include "CommonImageTests.h"
#include "AssetReviewFixTests.h"
#include "RendererReviewFixTests.h"
#include "Engine/Core/Window.h"
#include "CoreReviewFixTests.h"
#include "SceneReviewFixTests.h"
#include "FabGltfCookTests.h"
#include "FabProjectCommitTests.h"
#include "ProjectManifestTests.h"
#include "FabBrowserCoreTests.h"
#include "EditorHistoryStateTests.h"
#include "RecoveryCopyTests.h"
#include "HistoryStoreTests.h"
#include "CommandsCoreTests.h"
#include "SelectionLayoutTests.h"
#include "SceneExposureTests.h"
#include "SkyScatteringTests.h"
#include "MaterialSlotTests.h"
#include "SceneTransparencyTests.h"
#include "SurfaceTangentTests.h"
#include "GizmoInteractionTests.h"
#include "GizmoSessionTests.h"
#include "MathRayTests.h"
#include "GizmoSnapTests.h"
#include "LogSinkTests.h"
#include "MeshBoundsTests.h"
#include "PickingMathTests.h"
#include "PanelVisibilityTests.h"
#include "ScenePrerequisiteTests.h"
#include "DefaultScene.h"
#include "BrowserPanelTests.h"
#include "FabSafeguardTests.h"
#include "BrowserSigninPolicyTests.h"
#include "FabImportControllerTests.h"
#include "TestSupport.h"
#include "ThreadCpuTime.h"
#include "UiTextureServiceTests.h"
#include "UiViewportTests.h"
#include "InputEventTests.h"
#include "RhiTextureWriteTests.h"
#include "FabImportReceiptTests.h"
#include "TestSupport/GeneratedTest.h"
#include "TestSupport/PrivateTempFolder.h"
#include "TestSupport/StructuredFuzz.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <exception>
#include <cerrno>
#include <cstring>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(GE_PLATFORM_LINUX)
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/prctl.h>
    #include <sys/resource.h>
    #include <sys/stat.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <unistd.h>
#elif defined(GE_PLATFORM_WINDOWS)
    #include <Windows.h>
    #include <crtdbg.h>
    #include <cstdlib>
    #include <Aclapi.h>
    #include <winioctl.h>

    // Keep the Windows SDK spelling aliases from rewriting engine test types and locals.
    #ifdef DeviceCapabilities
        #undef DeviceCapabilities
    #endif
    #ifdef near
        #undef near
    #endif
    #ifdef far
        #undef far
    #endif
#endif

namespace
{
    enum class TestTier
    {
        Fast,
        Integration
    };

    using TestFunction = bool (*)();

    struct TestCase
    {
        std::string_view Name;
        TestFunction Function;
        TestTier Tier;
    };

    struct TestResult
    {
        const TestCase* Test = nullptr;
        bool Passed = false;
        double DurationMs = 0.0;
        std::string SkipReason;
    };

    std::string g_SkipReason;

    // Keeps what a test writes to stderr, so a failure can repeat it beside the test's name.
    class StderrCapture final : public std::streambuf
    {
    public:
        StderrCapture() : m_Previous(std::cerr.rdbuf(this)) {}
        ~StderrCapture() override { std::cerr.rdbuf(m_Previous); }
        StderrCapture(const StderrCapture&) = delete;
        StderrCapture& operator=(const StderrCapture&) = delete;

        std::string Take()
        {
            const std::lock_guard lock(m_Mutex);
            return std::exchange(m_Text, {});
        }

    private:
        int_type overflow(int_type character) override
        {
            if (traits_type::eq_int_type(character, traits_type::eof()))
                return traits_type::not_eof(character);
            const char value = traits_type::to_char_type(character);
            return xsputn(&value, 1) == 1 ? character : traits_type::eof();
        }

        std::streamsize xsputn(const char* text, std::streamsize size) override
        {
            const std::lock_guard lock(m_Mutex);
            m_Text.append(text, static_cast<size_t>(size));
            return m_Previous->sputn(text, size);
        }

        int sync() override
        {
            const std::lock_guard lock(m_Mutex);
            return m_Previous->pubsync();
        }

        std::streambuf* m_Previous;
        std::mutex m_Mutex;
        std::string m_Text;
    };

    void PrintFailureReason(const std::string& captured)
    {
        // The last lines: a hostile-input test can log hundreds before the check that failed.
        constexpr size_t maximumLines = 40;
        std::vector<std::string> lines;
        std::istringstream input(captured);
        for (std::string line; std::getline(input, line);)
            lines.push_back(std::move(line));
        if (lines.empty())
            lines.push_back("the test printed no reason");
        for (size_t index = lines.size() > maximumLines ? lines.size() - maximumLines : 0; index < lines.size(); ++index)
            std::cout << "    " << lines[index] << '\n';
    }

    enum class SelectionKind
    {
        Tier,
        ExactName,
        Filter
    };

    struct RunnerOptions
    {
        SelectionKind Selection = SelectionKind::Tier;
        TestTier Tier = TestTier::Integration;
        std::string Value = "integration";
        std::optional<unsigned long long> BudgetMs;
        std::optional<std::filesystem::path> ReportPath;
        std::uint64_t Seed = 0x53504952414c2026ull;
        std::optional<Spiral::Tests::ChoiceTrace> ReplayTrace;
        std::filesystem::path FailureDirectory = "output/test-failures";
        bool SeedSpecified = false;
        bool FailureDirectorySpecified = false;
        bool List = false;
        bool Help = false;
    };

    std::uint64_t g_GeneratedSeed = 0x53504952414c2026ull;
    std::optional<Spiral::Tests::ChoiceTrace> g_GeneratedReplay;
    std::filesystem::path g_GeneratedFailureDirectory = "output/test-failures";
    std::string g_TestExecutable = "EngineTests";

    const char* ToString(TestTier tier)
    {
        return tier == TestTier::Fast ? "Fast" : "Integration";
    }

    void PrintRunnerUsage(const char* executable)
    {
        std::cout << "Usage: " << executable << " [--tier fast|integration | --test exact-name | --filter substring]"
            << " [--budget-ms positive-integer] [--report-json path] [--seed unsigned-integer]"
            << " [--replay-trace comma-separated-u64 --failure-dir path]\n"
            << "       " << executable << " --list\n";
    }

    bool ParsePositiveInteger(std::string_view text, unsigned long long& value)
    {
        if (text.empty())
            return false;

        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        return error == std::errc {} && end == text.data() + text.size() && value > 0;
    }

    bool ParseRunnerOptions(int argc, char** argv, RunnerOptions& options, std::string& error)
    {
        bool hasSelection = false;
        for (int index = 1; index < argc; ++index)
        {
            const std::string_view argument = argv[index];
            const auto requireValue = [&](std::string_view option, std::string_view& value) -> bool
            {
                if (++index >= argc)
                {
                    error = std::string(option) + " requires a value";
                    return false;
                }
                value = argv[index];
                return true;
            };

            if (argument == "--help")
            {
                if (options.Help)
                {
                    error = "duplicate --help";
                    return false;
                }
                options.Help = true;
            }
            else if (argument == "--list")
            {
                if (options.List)
                {
                    error = "duplicate --list";
                    return false;
                }
                options.List = true;
            }
            else if (argument == "--tier" || argument == "--test" || argument == "--filter")
            {
                std::string_view value;
                if (!requireValue(argument, value))
                    return false;
                if (hasSelection)
                {
                    error = "duplicate or conflicting test selector";
                    return false;
                }
                hasSelection = true;
                if (argument == "--tier")
                {
                    if (value == "fast")
                        options.Tier = TestTier::Fast;
                    else if (value == "integration")
                        options.Tier = TestTier::Integration;
                    else
                    {
                        error = "unknown tier: " + std::string(value);
                        return false;
                    }
                    options.Selection = SelectionKind::Tier;
                    options.Value = std::string(value);
                }
                else
                {
                    if (value.empty())
                    {
                        error = std::string(argument) + " requires a nonempty value";
                        return false;
                    }
                    options.Selection = argument == "--test" ? SelectionKind::ExactName : SelectionKind::Filter;
                    options.Value = std::string(value);
                }
            }
            else if (argument == "--budget-ms")
            {
                if (options.BudgetMs)
                {
                    error = "duplicate --budget-ms";
                    return false;
                }
                std::string_view value;
                unsigned long long budget = 0;
                if (!requireValue(argument, value) || !ParsePositiveInteger(value, budget))
                {
                    if (error.empty()) error = "--budget-ms requires a positive integer";
                    return false;
                }
                options.BudgetMs = budget;
            }
            else if (argument == "--report-json")
            {
                if (options.ReportPath)
                {
                    error = "duplicate --report-json";
                    return false;
                }
                std::string_view value;
                if (!requireValue(argument, value) || value.empty())
                {
                    if (error.empty()) error = "--report-json requires a nonempty path";
                    return false;
                }
                options.ReportPath = std::filesystem::path(value);
            }
            else if (argument == "--seed")
            {
                if (options.SeedSpecified)
                {
                    error = "duplicate --seed";
                    return false;
                }
                std::string_view value;
                if (!requireValue(argument, value)) return false;
                std::uint64_t seed = 0;
                const auto [parsedEnd, parseError] = std::from_chars(value.data(), value.data() + value.size(), seed);
                if (value.empty() || parseError != std::errc {} || parsedEnd != value.data() + value.size())
                {
                    error = "--seed requires an unsigned integer";
                    return false;
                }
                options.Seed = seed;
                options.SeedSpecified = true;
            }
            else if (argument == "--replay-trace")
            {
                if (options.ReplayTrace)
                {
                    error = "duplicate --replay-trace";
                    return false;
                }
                std::string_view value;
                Spiral::Tests::ChoiceTrace trace;
                if (!requireValue(argument, value) || !Spiral::Tests::ParseTrace(value, trace))
                {
                    if (error.empty()) error = "--replay-trace requires comma-separated unsigned integers";
                    return false;
                }
                options.ReplayTrace = std::move(trace);
            }
            else if (argument == "--failure-dir")
            {
                if (options.FailureDirectorySpecified)
                {
                    error = "duplicate --failure-dir";
                    return false;
                }
                std::string_view value;
                if (!requireValue(argument, value) || value.empty())
                {
                    if (error.empty()) error = "--failure-dir requires a nonempty path";
                    return false;
                }
                options.FailureDirectory = std::filesystem::path(value);
                options.FailureDirectorySpecified = true;
            }
            else
            {
                error = "unknown argument: " + std::string(argument);
                return false;
            }
        }

        if (options.Help && (argc != 2))
        {
            error = "--help cannot be combined with other arguments";
            return false;
        }
        if (options.List && (hasSelection || options.BudgetMs || options.ReportPath || options.ReplayTrace
            || options.SeedSpecified || options.FailureDirectorySpecified))
        {
            error = "--list cannot be combined with test selection, budget, reporting, or replay";
            return false;
        }
        if (options.ReplayTrace && options.Selection != SelectionKind::ExactName)
        {
            error = "--replay-trace requires one exact --test selection";
            return false;
        }
        return true;
    }

    bool MatchesSelection(const TestCase& test, const RunnerOptions& options)
    {
        switch (options.Selection)
        {
        case SelectionKind::Tier:
            return options.Tier == TestTier::Integration || test.Tier == TestTier::Fast;
        case SelectionKind::ExactName:
            return test.Name == options.Value;
        case SelectionKind::Filter:
            return test.Name.find(options.Value) != std::string_view::npos;
        }
        return false;
    }

    std::string SelectionDescription(const RunnerOptions& options)
    {
        switch (options.Selection)
        {
        case SelectionKind::Tier: return "tier:" + options.Value;
        case SelectionKind::ExactName: return "test:" + options.Value;
        case SelectionKind::Filter: return "filter:" + options.Value;
        }
        return {};
    }

    std::string EscapeJson(std::string_view value)
    {
        std::string escaped;
        escaped.reserve(value.size());
        for (const unsigned char character : value)
        {
            switch (character)
            {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\b': escaped += "\\b"; break;
            case '\f': escaped += "\\f"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (character < 0x20)
                {
                    constexpr char hex[] = "0123456789abcdef";
                    escaped += "\\u00";
                    escaped += hex[character >> 4];
                    escaped += hex[character & 0x0f];
                }
                else
                    escaped += static_cast<char>(character);
                break;
            }
        }
        return escaped;
    }

    bool WriteJsonReport(const std::filesystem::path& path, std::string_view selection,
        unsigned long long budgetMs, std::uint64_t seed, double totalMs, const std::vector<TestResult>& results,
        size_t failures, bool budgetExceeded, std::string& error)
    {
        std::error_code filesystemError;
        const std::filesystem::path parent = path.parent_path();
        if (!parent.empty())
        {
            std::filesystem::create_directories(parent, filesystemError);
            if (filesystemError)
            {
                error = "could not create report directory: " + filesystemError.message();
                return false;
            }
        }

        const std::filesystem::path temporary = path.string() + ".tmp-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const auto cleanup = [&]() { std::filesystem::remove(temporary, filesystemError); };
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            error = "could not open temporary report";
            cleanup();
            return false;
        }

        output << std::fixed << std::setprecision(3)
            << "{\n  \"schema\":1,\n  \"selection\":\"" << EscapeJson(selection)
            << "\",\n  \"budgetMs\":" << budgetMs
            << ",\n  \"seed\":" << seed
            << ",\n  \"totalMs\":" << totalMs
            << ",\n  \"selectedCount\":" << results.size()
            << ",\n  \"failures\":" << failures
            << ",\n  \"budgetExceeded\":" << (budgetExceeded ? "true" : "false")
            << ",\n  \"results\":[\n";
        for (size_t index = 0; index < results.size(); ++index)
        {
            const TestResult& result = results[index];
            output << "    {\"name\":\"" << EscapeJson(result.Test->Name)
                << "\",\"tier\":\"" << ToString(result.Test->Tier)
                << "\",\"status\":\"" << (!result.Passed ? "failed" : result.SkipReason.empty() ? "passed" : "skipped")
                << "\",\"durationMs\":" << result.DurationMs << "}";
            output << (index + 1 == results.size() ? "\n" : ",\n");
        }
        output << "  ]\n}\n";
        output.close();
        if (!output)
        {
            error = "could not write temporary report";
            cleanup();
            return false;
        }

        if (std::filesystem::exists(path, filesystemError))
        {
            if (filesystemError || !std::filesystem::remove(path, filesystemError))
            {
                error = "could not replace existing report: " + filesystemError.message();
                cleanup();
                return false;
            }
        }
        filesystemError.clear();
        std::filesystem::rename(temporary, path, filesystemError);
        if (filesystemError)
        {
            error = "could not rename temporary report: " + filesystemError.message();
            cleanup();
            return false;
        }
        return true;
    }

    bool RunGeneratedProperty(std::string_view testName, const Spiral::Tests::Property& property,
        size_t iterations = 256)
    {
        Spiral::Tests::CampaignOptions options;
        options.Seed = g_GeneratedSeed;
        options.Iterations = iterations;
        options.Replay = g_GeneratedReplay;
        Spiral::Tests::Counterexample failure;
        if (Spiral::Tests::RunCampaign(options, property, failure)) return true;

        const std::string minimized = Spiral::Tests::SerializeTrace(failure.MinimizedTrace);
        const std::string rerun = "\"" + g_TestExecutable + "\" --test \"" + std::string(testName)
            + "\" --seed " + std::to_string(failure.Seed) + " --replay-trace \"" + minimized + "\"";
        const std::filesystem::path artifact = g_GeneratedFailureDirectory /
            ("counterexample-" + std::to_string(std::hash<std::string_view> {}(testName)) + ".json");
        std::string artifactError;
        const bool artifactWritten = Spiral::Tests::WriteCounterexample(
            artifact, testName, failure, rerun, artifactError);
        std::cerr << "  Generated property failed: " << failure.Message
            << " seed=" << failure.Seed
            << " iteration=" << failure.Iteration
            << " originalTrace=" << Spiral::Tests::SerializeTrace(failure.OriginalTrace)
            << " minimizedTrace=" << minimized << '\n'
            << "  Rerun: " << rerun << '\n';
        if (artifactWritten)
            std::cerr << "  Counterexample: " << artifact.string() << '\n';
        else
            std::cerr << "  Counterexample write failed: " << artifactError << '\n';
        return false;
    }

    bool Expect(bool condition, std::string_view message)
    {
        if (!condition)
            std::cerr << "  Expected: " << message << '\n';
        return condition;
    }

#if defined(GE_PLATFORM_LINUX)
    constexpr std::string_view kLinuxFatalSignalProbeArgument = "--internal-linux-fatal-signal-probe";

    // Unbounded recursion that cannot be turned into a loop: each frame keeps a
    // live buffer. The SIGSEGV it ends in has no stack left to run a handler on.
    volatile int g_StackProbeDepthLimit = 0; // never set: keeps the recursion from being diagnosed as infinite

    __attribute__((noinline)) int ProbeOverflowStack(int depth)
    {
        if (g_StackProbeDepthLimit != 0 && depth > g_StackProbeDepthLimit)
            return depth;
        volatile char frame[4096];
        frame[0] = static_cast<char>(depth);
        const int below = ProbeOverflowStack(depth + 1);
        return below + frame[0];
    }

    int RunLinuxFatalSignalProbe(int argc, char** argv)
    {
        if (argc != 4 || std::string_view(argv[1]) != kLinuxFatalSignalProbeArgument)
            return 120;
        if (::chdir(argv[3]) != 0)
            return 121;

        const struct rlimit coreLimit = { 0, 0 };
        if (::setrlimit(RLIMIT_CORE, &coreLimit) != 0)
            return 122;
        // RLIMIT_CORE of zero only truncates the dump: with a piped core_pattern
        // (systemd-coredump) the kernel still starts the helper, which records
        // a journal entry and raises a desktop "Process crashed" notification
        // for these deliberate crashes. A non-dumpable process is never handed
        // to the helper. The terminating signal and receipt are unaffected.
        if (::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0)
            return 126;

        Engine::Log::Init();
        Engine::CrashHandler::Install();
        const std::string_view mode = argv[2];
        if (mode == "normal")
        {
            Engine::CrashHandler::Shutdown();
            for (const int signal : { SIGABRT, SIGFPE, SIGILL, SIGSEGV })
            {
                struct sigaction action = {};
                if (::sigaction(signal, nullptr, &action) != 0 || action.sa_handler != SIG_DFL)
                    return 125;
            }
            Engine::Log::Shutdown();
            return 0;
        }

        if (mode == "glfw")
        {
            // No display server is reachable from here, so glfwInit fails. Exit codes:
            // 0 = the thrown message names GLFW's own cause, 40 = bare message,
            // 41/42 = this host initialized GLFW anyway (nothing to assert).
            ::unsetenv("DISPLAY");
            ::unsetenv("WAYLAND_DISPLAY");
            ::unsetenv("WAYLAND_SOCKET");
            Engine::WindowSpecification windowSpecification;
            try
            {
                const Engine::Scope<Engine::Window> window = Engine::Window::Create(windowSpecification);
                return 41;
            }
            catch (const std::exception& exception)
            {
                const std::string_view message = exception.what();
                constexpr std::string_view prefix = "Could not initialize GLFW: ";
                if (message.rfind(prefix, 0) == 0 && message.size() > prefix.size())
                    return 0;
                return message == "Could not initialize GLFW" ? 40 : 42;
            }
        }
        if (mode == "terminate")
            std::terminate();
        if (mode == "stack")
            return ProbeOverflowStack(0);
        if (mode == "cwd")
        {
            // The Application constructor may change the working directory after
            // Install. Reports and the receipt must stay in the tree Install chose.
            std::error_code directoryError;
            std::filesystem::create_directories("moved", directoryError);
            if (directoryError || ::chdir("moved") != 0)
                return 127;
            Engine::CrashHandler::WriteReport("probe report after chdir", "details");
            Engine::CrashHandler::Shutdown();
            Engine::Log::Shutdown();
            return 0;
        }

        int signal = 0;
        if (mode == "abrt") signal = SIGABRT;
        else if (mode == "segv") signal = SIGSEGV;
        else if (mode == "bus") signal = SIGBUS;
        else if (mode == "term") signal = SIGTERM;
        else return 123;

        ::raise(signal);
        return 124;
    }

    struct LinuxFatalSignalProbeResult
    {
        int Status = 0;
        bool Waited = false;
        bool TimedOut = false;
        bool ProcessGroupCleaned = false;
        std::filesystem::path Directory;
        std::vector<std::filesystem::path> ReceiptFiles;
        std::vector<std::filesystem::path> RichReportFiles;
    };

    LinuxFatalSignalProbeResult RunLinuxFatalSignalChild(std::string_view mode)
    {
        LinuxFatalSignalProbeResult result;
        result.Directory = std::filesystem::temp_directory_path() / ("spiral-fatal-signal-" +
            std::string(mode) + "-" + std::to_string(::getpid()) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code filesystemError;
        std::filesystem::remove_all(result.Directory, filesystemError);
        std::filesystem::create_directories(result.Directory, filesystemError);
        if (filesystemError)
            return result;

        const std::string executable = std::filesystem::absolute(g_TestExecutable).string();
        const std::string modeText(mode);
        const std::string directory = result.Directory.string();
        const pid_t child = ::fork();
        if (child == 0)
        {
            ::setpgid(0, 0);
            char* const arguments[] = {
                const_cast<char*>(executable.c_str()),
                const_cast<char*>(kLinuxFatalSignalProbeArgument.data()),
                const_cast<char*>(modeText.c_str()),
                const_cast<char*>(directory.c_str()),
                nullptr
            };
            ::execv(executable.c_str(), arguments);
            ::_exit(126);
        }
        if (child < 0)
            return result;

        if (::setpgid(child, child) != 0 && errno != EACCES && errno != ESRCH)
        {
            ::kill(child, SIGKILL);
            ::waitpid(child, &result.Status, 0);
            result.Waited = true;
            return result;
        }

        const auto deadline = std::chrono::steady_clock::now() + SpiralTests::kHangGuard;
        while (std::chrono::steady_clock::now() < deadline)
        {
            const pid_t waited = ::waitpid(child, &result.Status, WNOHANG);
            if (waited == child)
            {
                result.Waited = true;
                break;
            }
            if (waited < 0)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        if (!result.Waited)
        {
            result.TimedOut = true;
            ::kill(-child, SIGKILL);
            ::kill(child, SIGKILL);
            if (::waitpid(child, &result.Status, 0) == child)
                result.Waited = true;
        }

        const auto cleanupDeadline = std::chrono::steady_clock::now() + SpiralTests::kHangGuard;
        while (std::chrono::steady_clock::now() < cleanupDeadline)
        {
            if (::kill(-child, 0) != 0 && errno == ESRCH)
            {
                result.ProcessGroupCleaned = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        const std::filesystem::path crashDirectory = result.Directory / "output" / "crashes";
        if (std::filesystem::exists(crashDirectory))
        {
            for (const auto& entry : std::filesystem::directory_iterator(crashDirectory))
            {
                if (entry.path().extension() == ".receipt")
                    result.ReceiptFiles.push_back(entry.path());
                else if (entry.path().extension() == ".txt")
                    result.RichReportFiles.push_back(entry.path());
            }
        }
        return result;
    }

    bool ValidateLinuxFatalSignalReceipt(const LinuxFatalSignalProbeResult& result, int expectedSignal,
        std::string_view expectedReceipt, std::string_view label, size_t expectedRichReports = 0)
    {
        if (!Expect(result.Waited && !result.TimedOut, std::string(label) + " child terminates before its deadline")
            || !Expect(WIFSIGNALED(result.Status) && WTERMSIG(result.Status) == expectedSignal,
                std::string(label) + " child terminates through its original signal")
            || !Expect(result.ProcessGroupCleaned, std::string(label) + " owned process group is fully cleaned")
            || !Expect(result.ReceiptFiles.size() == 1, std::string(label) + " creates exactly one receipt slot")
            || !Expect(result.RichReportFiles.size() == expectedRichReports,
                std::string(label) + (expectedRichReports == 0
                    ? " creates no legacy rich signal report" : " writes its rich report before terminating")))
            return false;

        struct stat metadata = {};
        if (::stat(result.ReceiptFiles.front().c_str(), &metadata) != 0)
            return Expect(false, std::string(label) + " receipt metadata is readable");
        std::ifstream input(result.ReceiptFiles.front(), std::ios::binary);
        const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        return Expect((metadata.st_mode & 0777) == 0600, std::string(label) + " receipt permissions are exactly 0600")
            && Expect(!contents.empty() && contents == expectedReceipt,
                std::string(label) + " receipt is nonempty exact schema-1 data");
    }

    // GLFW documents its error callback as valid before glfwInit, and an init
    // failure reports its only diagnosis through it. The child runs without a
    // display server; a host that initializes GLFW anyway asserts nothing.
    bool TestGlfwInitFailureReportsItsCause()
    {
        const LinuxFatalSignalProbeResult result = RunLinuxFatalSignalChild("glfw");
        std::error_code filesystemError;
        std::filesystem::remove_all(result.Directory, filesystemError);
        return Expect(result.Waited && !result.TimedOut && WIFEXITED(result.Status), "the GLFW init probe exits normally")
            && Expect(WEXITSTATUS(result.Status) != 40,
                "a GLFW init failure names GLFW's own error instead of the bare 'Could not initialize GLFW'")
            && Expect(WEXITSTATUS(result.Status) != 120 && WEXITSTATUS(result.Status) != 123,
                "the GLFW init probe ran its mode");
    }

    bool TestLinuxFatalSignalSafety()
    {
        constexpr std::string_view abortReceipt =
            "SpiralFatalSignalReceiptV1 signal=SIGABRT disposition=reset-reraise enrichment=none\n";
        constexpr std::string_view segmentationReceipt =
            "SpiralFatalSignalReceiptV1 signal=SIGSEGV disposition=reset-reraise enrichment=none\n";

        LinuxFatalSignalProbeResult abortResult = RunLinuxFatalSignalChild("abrt");
        LinuxFatalSignalProbeResult segmentationResult = RunLinuxFatalSignalChild("segv");
        LinuxFatalSignalProbeResult terminationResult = RunLinuxFatalSignalChild("term");
        LinuxFatalSignalProbeResult normalResult = RunLinuxFatalSignalChild("normal");
        constexpr std::string_view busReceipt =
            "SpiralFatalSignalReceiptV1 signal=SIGBUS disposition=reset-reraise enrichment=none\n";
        LinuxFatalSignalProbeResult terminateResult = RunLinuxFatalSignalChild("terminate");
        LinuxFatalSignalProbeResult stackResult = RunLinuxFatalSignalChild("stack");
        LinuxFatalSignalProbeResult busResult = RunLinuxFatalSignalChild("bus");
        LinuxFatalSignalProbeResult cwdResult = RunLinuxFatalSignalChild("cwd");

        bool passed = ValidateLinuxFatalSignalReceipt(abortResult, SIGABRT, abortReceipt, "SIGABRT")
            && ValidateLinuxFatalSignalReceipt(segmentationResult, SIGSEGV, segmentationReceipt, "SIGSEGV")
            // std::terminate must end in SIGABRT (core policy and signal status
            // preserved, receipt published) after writing its rich report; the old
            // handler ended in _Exit(1), bypassing both.
            && ValidateLinuxFatalSignalReceipt(terminateResult, SIGABRT, abortReceipt, "std::terminate", 1)
            // A stack overflow needs the alternate signal stack to reach the handler.
            && ValidateLinuxFatalSignalReceipt(stackResult, SIGSEGV, segmentationReceipt, "stack overflow")
            && ValidateLinuxFatalSignalReceipt(busResult, SIGBUS, busReceipt, "SIGBUS")
            && Expect(cwdResult.Waited && !cwdResult.TimedOut && WIFEXITED(cwdResult.Status) && WEXITSTATUS(cwdResult.Status) == 0,
                "the working-directory probe exits normally")
            && Expect(cwdResult.ReceiptFiles.empty(),
                "a clean shutdown after a working-directory change removes the armed receipt it created")
            && Expect(cwdResult.RichReportFiles.size() == 1
                    && !std::filesystem::exists(cwdResult.Directory / "moved" / "output"),
                "reports written after a working-directory change land in the tree Install chose")
            && Expect(terminationResult.Waited && !terminationResult.TimedOut
                    && WIFSIGNALED(terminationResult.Status) && WTERMSIG(terminationResult.Status) == SIGTERM,
                "SIGTERM retains default non-crash signal termination")
            && Expect(terminationResult.ProcessGroupCleaned, "SIGTERM owned process group is fully cleaned")
            && Expect(terminationResult.RichReportFiles.empty(), "SIGTERM creates no rich crash report")
            && Expect(terminationResult.ReceiptFiles.size() == 1
                    && std::filesystem::file_size(terminationResult.ReceiptFiles.front()) == 0,
                "SIGTERM leaves only an empty armed slot, never a generated receipt")
            && Expect(normalResult.Waited && !normalResult.TimedOut
                    && WIFEXITED(normalResult.Status) && WEXITSTATUS(normalResult.Status) == 0,
                "normal install and shutdown exits successfully")
            && Expect(normalResult.ProcessGroupCleaned, "normal child owned process group is fully cleaned")
            && Expect(normalResult.ReceiptFiles.empty() && normalResult.RichReportFiles.empty(),
                "normal shutdown removes its unused receipt slot");

        for (const LinuxFatalSignalProbeResult* result : { &abortResult, &segmentationResult, &terminationResult, &normalResult,
                 &terminateResult, &stackResult, &busResult, &cwdResult })
        {
            std::error_code filesystemError;
            std::filesystem::remove_all(result->Directory, filesystemError);
        }

        if (passed)
            std::cout << "LinuxFatalSignalSafetyV1 abrt=pass segv=pass term=default normalCleanup=pass defaultRestored=pass receipts=schema-1 permissions=0600 processTree=clean result=pass\n";
        return passed;
    }
#endif

    bool TestGeneratedTestSupportReplaysAndMinimizes()
    {
        using namespace Spiral::Tests;
        const ChoiceTrace original { 123, 456, 999 };
        const Property property = [](ChoiceStream& choices, std::string& message)
        {
            const std::uint64_t first = choices.Next();
            const std::uint64_t second = choices.Next();
            if (first >= 10 && second >= 20)
            {
                message = "synthetic two-choice invariant";
                return false;
            }
            return true;
        };
        CampaignOptions options;
        options.Seed = 7;
        options.Replay = original;
        Counterexample failure;
        const bool counterexampleFound = !RunCampaign(options, property, failure);
        ChoiceTrace parsed;
        const bool roundTrip = ParseTrace(SerializeTrace(failure.MinimizedTrace), parsed)
            && parsed == failure.MinimizedTrace;
        ChoiceStream first(42), second(42);
        const std::vector<std::int64_t> boundaries { -1, 0, 1 };
        const std::int64_t firstValue = first.NextI64(-100, 100, boundaries);
        const std::int64_t secondValue = second.NextI64(-100, 100, boundaries);
        return Expect(counterexampleFound && failure.OriginalTrace == original,
                "generated support replays the caller-supplied serialized choice trace")
            && Expect(failure.MinimizedTrace.size() == 2 && roundTrip,
                "counterexample minimization removes irrelevant choices and preserves replay serialization")
            && Expect(firstValue == secondValue && first.Trace() == second.Trace(),
                "stable seeds reproduce boundary-weighted generated values and their trace");
    }

    bool TestGeneratedWorldGridNormalizationProperties()
    {
        constexpr std::string_view name = "Generated world-grid normalization preserves canonical reference results";
        const Spiral::Tests::Property property = [](Spiral::Tests::ChoiceStream& choices, std::string& message)
        {
            using namespace Engine::Math;
            const std::vector<std::int64_t> sectorBoundaries { -1000000, -1, 0, 1, 1000000 };
            const std::vector<std::int64_t> localQuarterBoundaries {
                -16384, -8193, -8192, -8191, -1, 0, 1, 8191, 8192, 8193, 16384
            };
            const std::int64_t sourceSector = choices.NextI64(-1000000, 1000000, sectorBoundaries);
            const std::int64_t localQuarters = choices.NextI64(-16384, 16384, localQuarterBoundaries);
            const double local = static_cast<double>(localQuarters) * 0.25;
            const WorldGridPolicy policy;
            SectorLocalPosition source;
            source.Sector.X = sourceSector;
            source.Local.X = local;
            SectorLocalPosition normalized;
            const std::int64_t carry = static_cast<std::int64_t>(std::floor(
                (local + policy.SectorExtent * 0.5) / policy.SectorExtent));
            const std::int64_t expectedSector = sourceSector + carry;
            const double expectedLocal = local - static_cast<double>(carry) * policy.SectorExtent;
            if (!TryNormalizeSectorLocal(source, policy, normalized)
                || !IsCanonical(normalized, policy)
                || normalized.Sector.X != expectedSector
                || normalized.Local.X != expectedLocal)
            {
                message = "normalization diverged from the independent centered-half-open carry model";
                return false;
            }
            return true;
        };
        return Expect(RunGeneratedProperty(name, property, 512),
            "boundary-weighted generated world-grid values match the independent carry model");
    }

    std::filesystem::path TestFilePath(std::string_view name)
    {
        return std::filesystem::temp_directory_path() / ("spiral-" + std::string(name));
    }

    bool TestCoreSha256VectorsAndStreaming()
    {
        using Engine::Sha256Builder;
        const bool knownVectors = Sha256Builder::HashString("")
                == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
            && Sha256Builder::HashString("abc")
                == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
            && Sha256Builder::HashString("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
                == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";

        std::string millionA(1'000'000, 'a');
        const bool millionVector = Sha256Builder::HashString(millionA)
            == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";

        std::string boundaryInput;
        boundaryInput.resize(4097);
        for (size_t index = 0; index < boundaryInput.size(); ++index)
            boundaryInput[index] = static_cast<char>((index * 37 + 11) & 0xff);
        const std::string oneShot = Sha256Builder::HashString(boundaryInput);
        const auto chunkedHash = [&](size_t chunkBytes)
        {
            Sha256Builder builder;
            for (size_t offset = 0; offset < boundaryInput.size(); offset += chunkBytes)
                builder.Update(std::string_view(boundaryInput).substr(offset,
                    std::min(chunkBytes, boundaryInput.size() - offset)));
            const std::string firstFinalization = builder.FinalizeHex();
            return firstFinalization == builder.FinalizeHex() ? firstFinalization : std::string {};
        };
        const bool chunkBoundaries = chunkedHash(1) == oneShot
            && chunkedHash(63) == oneShot
            && chunkedHash(64) == oneShot
            && chunkedHash(65) == oneShot
            && chunkedHash(257) == oneShot;
        const bool rendererCompatibility = Engine::PortableShaderContract::Sha256(boundaryInput) == oneShot;
        return Expect(knownVectors && millionVector,
                "Core SHA-256 matches independent empty, short, multiblock, and million-byte vectors")
            && Expect(chunkBoundaries && rendererCompatibility,
                "Core streaming SHA-256 is chunk-boundary invariant and preserves the portable shader API output");
    }

#if defined(GE_PLATFORM_LINUX) || defined(GE_PLATFORM_WINDOWS)
    class ScopedPackageTestRoot
    {
    public:
        ScopedPackageTestRoot()
        {
            static std::atomic<Engine::u64> sequence { 1 };
#if defined(GE_PLATFORM_WINDOWS)
            const Engine::u64 processId = static_cast<Engine::u64>(::GetCurrentProcessId());
#else
            const Engine::u64 processId = static_cast<Engine::u64>(getpid());
#endif
            Root = std::filesystem::temp_directory_path()
                / ("spiral-package-snapshot-test-" + std::to_string(processId)
                    + '-' + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            std::error_code error;
            std::filesystem::remove_all(Root, error);
            std::filesystem::create_directories(Root, error);
            std::filesystem::permissions(Root, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, error);
        }

        ~ScopedPackageTestRoot()
        {
            std::error_code error;
            std::filesystem::remove_all(Root, error);
        }

        std::filesystem::path Root;
    };

    bool WritePackageText(const std::filesystem::path& path, std::string_view contents)
    {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        return !error && !!output;
    }

    std::string ReadPackageText(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    std::string MinimalGltf(std::string_view bufferUri = {}, size_t byteLength = 0)
    {
        if (bufferUri.empty())
            return R"({"asset":{"version":"2.0"}})";
        return "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"uri\":\""
            + std::string(bufferUri) + "\",\"byteLength\":" + std::to_string(byteLength) + "}]}";
    }

    std::string MinimalGlb(std::string json = MinimalGltf(), std::string_view binary = {})
    {
        while (json.size() % 4 != 0)
            json.push_back(' ');
        std::string result;
        const size_t paddedBinaryBytes = (binary.size() + 3) & ~size_t(3);
        result.reserve(20 + json.size() + (binary.empty() ? 0 : 8 + paddedBinaryBytes));
        const auto appendU32 = [&](Engine::u32 value)
        {
            for (size_t byte = 0; byte < 4; ++byte)
                result.push_back(static_cast<char>(value >> (byte * 8)));
        };
        appendU32(0x46546c67u);
        appendU32(2);
        appendU32(static_cast<Engine::u32>(20 + json.size()
            + (binary.empty() ? 0 : 8 + paddedBinaryBytes)));
        appendU32(static_cast<Engine::u32>(json.size()));
        appendU32(0x4e4f534au);
        result.append(json);
        if (!binary.empty())
        {
            appendU32(static_cast<Engine::u32>(paddedBinaryBytes));
            appendU32(0x004e4942u);
            result.append(binary);
            result.append(paddedBinaryBytes - binary.size(), '\0');
        }
        return result;
    }

    size_t DirectoryEntryCount(const std::filesystem::path& path)
    {
        std::error_code error;
        size_t count = 0;
        for (std::filesystem::directory_iterator iterator(path, error), end; !error && iterator != end; ++iterator)
            ++count;
        return error ? std::numeric_limits<size_t>::max() : count;
    }

#if defined(GE_PLATFORM_WINDOWS)
    bool MakePackageTestDirectoryPrivate(const std::filesystem::path& path)
    {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        DWORD required = 0;
        ::GetTokenInformation(token, TokenUser, nullptr, 0, &required);
        std::vector<unsigned char> tokenBytes(required);
        const bool queried = required != 0 && ::GetTokenInformation(
            token, TokenUser, tokenBytes.data(), required, &required) != FALSE;
        ::CloseHandle(token);
        if (!queried)
            return false;
        const auto* user = reinterpret_cast<const TOKEN_USER*>(tokenBytes.data());
        EXPLICIT_ACCESSW access {};
        access.grfAccessPermissions = GENERIC_ALL;
        access.grfAccessMode = SET_ACCESS;
        access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        ::BuildTrusteeWithSidW(&access.Trustee, user->User.Sid);
        PACL dacl = nullptr;
        const DWORD aclResult = ::SetEntriesInAclW(1, &access, nullptr, &dacl);
        if (aclResult != ERROR_SUCCESS || !dacl)
            return false;
        const DWORD setResult = ::SetNamedSecurityInfoW(
            const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, dacl, nullptr);
        ::LocalFree(dacl);
        return setResult == ERROR_SUCCESS;
    }

    bool MakePackageTestDirectoryPublic(const std::filesystem::path& path)
    {
        std::array<unsigned char, SECURITY_MAX_SID_SIZE> everyoneSid {};
        DWORD sidBytes = static_cast<DWORD>(everyoneSid.size());
        if (!::CreateWellKnownSid(WinWorldSid, nullptr, everyoneSid.data(), &sidBytes))
            return false;
        EXPLICIT_ACCESSW access {};
        access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        access.grfAccessMode = GRANT_ACCESS;
        access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        ::BuildTrusteeWithSidW(&access.Trustee, everyoneSid.data());
        PACL dacl = nullptr;
        const DWORD aclResult = ::SetEntriesInAclW(1, &access, nullptr, &dacl);
        if (aclResult != ERROR_SUCCESS || !dacl)
            return false;
        const DWORD setResult = ::SetNamedSecurityInfoW(
            const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, dacl, nullptr);
        ::LocalFree(dacl);
        return setResult == ERROR_SUCCESS;
    }

    bool MakePackageTestFileWritable(const std::filesystem::path& path)
    {
        // Never use a NULL DACL in a hostile-input fixture: it grants every
        // principal full access and can turn a fixture setup bug into a pass.
        return MakePackageTestDirectoryPrivate(path)
            && ::SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE;
    }

    bool CreatePackageTestJunction(
        const std::filesystem::path& junction,
        const std::filesystem::path& target)
    {
        std::error_code filesystemError;
        std::filesystem::create_directory(junction, filesystemError);
        const std::filesystem::path absoluteTarget = std::filesystem::absolute(target, filesystemError);
        if (filesystemError)
            return false;
        HANDLE handle = ::CreateFileW(junction.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return false;

        const std::wstring printName = absoluteTarget.wstring();
        const std::wstring substituteName = L"\\??\\" + printName;
        struct JunctionReparseBuffer
        {
            DWORD ReparseTag;
            WORD ReparseDataLength;
            WORD Reserved;
            WORD SubstituteNameOffset;
            WORD SubstituteNameLength;
            WORD PrintNameOffset;
            WORD PrintNameLength;
            wchar_t PathBuffer[32768];
        };
        JunctionReparseBuffer buffer {};
        buffer.ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
        buffer.SubstituteNameLength = static_cast<WORD>(substituteName.size() * sizeof(wchar_t));
        buffer.PrintNameOffset = static_cast<WORD>(buffer.SubstituteNameLength + sizeof(wchar_t));
        buffer.PrintNameLength = static_cast<WORD>(printName.size() * sizeof(wchar_t));
        if (buffer.PrintNameOffset + buffer.PrintNameLength + sizeof(wchar_t) > sizeof(buffer.PathBuffer))
        {
            ::CloseHandle(handle);
            return false;
        }
        std::memcpy(buffer.PathBuffer, substituteName.c_str(),
            buffer.SubstituteNameLength + sizeof(wchar_t));
        std::memcpy(reinterpret_cast<unsigned char*>(buffer.PathBuffer) + buffer.PrintNameOffset,
            printName.c_str(), buffer.PrintNameLength + sizeof(wchar_t));
        buffer.ReparseDataLength = static_cast<WORD>(
            8 + buffer.SubstituteNameLength + sizeof(wchar_t)
            + buffer.PrintNameLength + sizeof(wchar_t));
        DWORD returned = 0;
        const DWORD inputBytes = static_cast<DWORD>(8 + buffer.ReparseDataLength);
        const bool created = ::DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT,
            &buffer, inputBytes, nullptr, 0, &returned, nullptr) != FALSE;
        ::CloseHandle(handle);
        return created;
    }
#endif

    bool TestLocalPackageSnapshotCopiesDeterministically()
    {
#if !defined(GE_PLATFORM_LINUX) && !defined(GE_PLATFORM_WINDOWS)
        SpiralTests::ReportSkipped("local package snapshots are implemented only on Windows and Linux");
        return true;
#endif
        using namespace Engine;
        ScopedPackageTestRoot fixture;
        const std::filesystem::path source = fixture.Root / "source";
        const std::filesystem::path staging = fixture.Root / "private-staging";
        const std::filesystem::path outside = fixture.Root / "outside.keep";
        std::error_code filesystemError;
        std::filesystem::create_directories(source / "Buffers", filesystemError);
        std::filesystem::create_directories(staging, filesystemError);
        std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, filesystemError);
#if defined(GE_PLATFORM_WINDOWS)
        const bool stagingPrepared = MakePackageTestDirectoryPrivate(staging);
#else
        const bool stagingPrepared = true;
#endif
        const std::string gltf = MinimalGltf("Buffers/data.bin", 3);
        const bool fixtureWritten = stagingPrepared
            && WritePackageText(source / "scene.gltf", gltf)
            && WritePackageText(source / "Buffers/data.bin", "abc")
            && WritePackageText(source / "source.keep", "source sentinel")
            && WritePackageText(source / "texture.png", "")
            && WritePackageText(outside, "outside sentinel");

        LocalPackageSnapshot first;
        LocalPackageSnapshot second;
        std::string error;
        std::string firstError;
        std::string secondError;
        const bool firstCreated = fixtureWritten && LocalPackageSnapshot::Create(
            source, staging, {}, first, firstError);
        const bool secondCreated = firstCreated && LocalPackageSnapshot::Create(
            source, staging, {}, second, secondError);
#if defined(GE_PLATFORM_WINDOWS)
        if (!firstCreated)
            std::cerr << "  Windows snapshot deterministic-create failure: " << firstError << '\n';
        if (firstCreated && !secondCreated)
            std::cerr << "  Windows snapshot repeated-create failure: " << secondError << '\n';
#endif
        const std::vector<std::string> expectedPaths {
            "Buffers/data.bin", "scene.gltf", "source.keep", "texture.png"
        };
        std::vector<std::string> actualPaths;
        for (const LocalPackageSnapshotEntry& entry : first.GetEntries())
            actualPaths.push_back(entry.RelativePath);
        const auto dataEntry = std::find_if(first.GetEntries().begin(), first.GetEntries().end(), [](const auto& entry)
        {
            return entry.RelativePath == "Buffers/data.bin";
        });
        const auto emptyEntry = std::find_if(first.GetEntries().begin(), first.GetEntries().end(), [](const auto& entry)
        {
            return entry.RelativePath == "texture.png";
        });
#if defined(GE_PLATFORM_WINDOWS)
        const DWORD stagingAttributes = firstCreated
            ? ::GetFileAttributesW(first.GetDirectory().c_str()) : INVALID_FILE_ATTRIBUTES;
        const DWORD copiedFileAttributes = firstCreated
            ? ::GetFileAttributesW((first.GetDirectory() / "Buffers/data.bin").c_str())
            : INVALID_FILE_ATTRIBUTES;
        HANDLE writableFile = firstCreated
            ? ::CreateFileW((first.GetDirectory() / "Buffers/data.bin").c_str(), GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr)
            : INVALID_HANDLE_VALUE;
        const bool stagingPrivate = stagingAttributes != INVALID_FILE_ATTRIBUTES
            && (stagingAttributes & FILE_ATTRIBUTE_READONLY) != 0
            && copiedFileAttributes != INVALID_FILE_ATTRIBUTES
            && (copiedFileAttributes & FILE_ATTRIBUTE_READONLY) != 0
            && writableFile == INVALID_HANDLE_VALUE;
        if (writableFile != INVALID_HANDLE_VALUE)
            ::CloseHandle(writableFile);
#else
        struct stat stagingStatus {};
        struct stat copiedFileStatus {};
        const bool stagingPrivate = firstCreated && stat(first.GetDirectory().c_str(), &stagingStatus) == 0
            && (stagingStatus.st_mode & 0777) == 0500
            && stat((first.GetDirectory() / "Buffers/data.bin").c_str(), &copiedFileStatus) == 0
            && (copiedFileStatus.st_mode & 0777) == 0400;
#endif
        const bool descriptorPrivate = firstCreated
            && first.RetainedOwnershipIsNonInheritableForTesting();
        const bool exactInventory = firstCreated && secondCreated && actualPaths == expectedPaths
            && dataEntry != first.GetEntries().end() && dataEntry->SizeBytes == 3
            && dataEntry->Sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
            && emptyEntry != first.GetEntries().end()
            && emptyEntry->Sha256 == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
        const bool deterministic = first.GetTreeSha256()
                == "41dd4d94e48ef524cb53ad59a97016603a2fc7503c0a14409f087e9515256293"
            && first.GetTreeSha256() == second.GetTreeSha256();
        std::string streamedRoot;
        std::string streamedBuffer;
        std::string streamError;
        const bool copiedBytes = first.StreamFile("scene.gltf", [&](std::span<const u8> bytes)
            { streamedRoot.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); return true; }, streamError)
            && first.StreamFile("Buffers/data.bin", [&](std::span<const u8> bytes)
            { streamedBuffer.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); return true; }, streamError)
            && streamedRoot == gltf && streamedBuffer == "abc"
            && first.GetRootRelativePath() == "scene.gltf"
            && first.GetRootPath() == first.GetDirectory() / "scene.gltf";
        const std::filesystem::path preservedDirectory = first.GetDirectory();
        const std::string preservedTree = first.GetTreeSha256();
        LocalPackageSnapshotOptions rejectingOptions;
        rejectingOptions.Limits.MaximumFileCount = 0;
        std::string preservedRootBytes;
        const bool rejectedReplacementPreservesSnapshot = !LocalPackageSnapshot::Create(
            source, staging, rejectingOptions, first, error)
            && first.GetDirectory() == preservedDirectory && first.GetTreeSha256() == preservedTree
            && first.StreamFile("scene.gltf", [&](std::span<const u8> bytes)
                { preservedRootBytes.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); return true; }, error)
            && preservedRootBytes == gltf;
        const std::filesystem::path releasedDirectory = first.GetDirectory();
        first = LocalPackageSnapshot {};
        const bool lifetime = !std::filesystem::exists(releasedDirectory)
            && std::filesystem::exists(second.GetDirectory());
        second = LocalPackageSnapshot {};
        const bool sentinels = ReadPackageText(source / "source.keep") == "source sentinel"
            && ReadPackageText(outside) == "outside sentinel" && DirectoryEntryCount(staging) == 0;
        return Expect(exactInventory && deterministic && copiedBytes && stagingPrivate && descriptorPrivate
                    && rejectedReplacementPreservesSnapshot,
                "directory snapshot copies exact sorted bytes and hashes into a private deterministic tree")
            && Expect(lifetime && sentinels,
                "snapshot RAII owns only its unique staging directory and preserves source/outside sentinels");
    }

    bool TestLocalPackageSnapshotRejectsHostileInputs()
    {
#if !defined(GE_PLATFORM_LINUX) && !defined(GE_PLATFORM_WINDOWS)
        SpiralTests::ReportSkipped("local package snapshots are implemented only on Windows and Linux");
        return true;
#endif
        using namespace Engine;
        ScopedPackageTestRoot fixture;
        const std::filesystem::path staging = fixture.Root / "private-staging";
        const std::filesystem::path outside = fixture.Root / "outside.keep";
        std::error_code filesystemError;
        std::filesystem::create_directories(staging, filesystemError);
        std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, filesystemError);
#if defined(GE_PLATFORM_WINDOWS)
        const bool stagingPrepared = MakePackageTestDirectoryPrivate(staging);
#else
        const bool stagingPrepared = true;
#endif
        WritePackageText(outside, "outside sentinel");

        const auto rejects = [&](const std::filesystem::path& source)
        {
            const size_t before = DirectoryEntryCount(staging);
            LocalPackageSnapshot snapshot;
            std::string error;
            const bool rejected = !LocalPackageSnapshot::Create(source, staging, {}, snapshot, error)
                && !snapshot.IsValid() && !error.empty();
            return rejected && DirectoryEntryCount(staging) == before;
        };
        const auto makeSource = [&](std::string_view name)
        {
            const std::filesystem::path source = fixture.Root / std::string(name);
            std::filesystem::create_directories(source, filesystemError);
            return source;
        };

        const std::filesystem::path missingRoot = makeSource("missing-root");
        WritePackageText(missingRoot / "data.bin", "abc");
        const std::filesystem::path ambiguousRoot = makeSource("ambiguous-root");
        WritePackageText(ambiguousRoot / "a.gltf", MinimalGltf());
        WritePackageText(ambiguousRoot / "b.GLB", "not a GLB");
        const std::filesystem::path corruptGlb = makeSource("corrupt-glb");
        WritePackageText(corruptGlb / "root.glb", "glTF\x02\x00\x00\x00\x0c\x00\x00\x00");
        const bool rootsRejected = rejects(missingRoot) && rejects(ambiguousRoot) && rejects(corruptGlb);

        const std::filesystem::path validGlb = makeSource("valid-glb");
        WritePackageText(validGlb / "root.glb", MinimalGlb());
        LocalPackageSnapshot glbSnapshot;
        std::string glbError;
        const bool validGlbAccepted = stagingPrepared && LocalPackageSnapshot::Create(
            validGlb, staging, {}, glbSnapshot, glbError)
            && glbSnapshot.GetRootRelativePath() == "root.glb";
#if defined(GE_PLATFORM_WINDOWS)
        if (!validGlbAccepted)
            std::cerr << "  Windows snapshot valid-GLB create failure: " << glbError << '\n';
#endif
        const std::filesystem::path missingDependency = makeSource("missing-dependency");
        WritePackageText(missingDependency / "root.gltf", MinimalGltf("missing.bin", 3));
        const std::filesystem::path shortDependency = makeSource("short-dependency");
        WritePackageText(shortDependency / "root.gltf", MinimalGltf("short.bin", 4));
        WritePackageText(shortDependency / "short.bin", "x");
        const std::filesystem::path missingGlbBinary = makeSource("missing-glb-binary");
        WritePackageText(missingGlbBinary / "root.glb", MinimalGlb(
            R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":4}]})"));
        const std::filesystem::path shortGlbBinary = makeSource("short-glb-binary");
        WritePackageText(shortGlbBinary / "root.glb", MinimalGlb(
            R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":5}]})", "1234"));
        const std::filesystem::path multipleGlbBuffers = makeSource("multiple-glb-buffers");
        WritePackageText(multipleGlbBuffers / "root.glb", MinimalGlb(
            R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":4},{"byteLength":4}]})", "12345678"));
        const bool dependencyClosureRejected = rejects(missingDependency)
            && rejects(shortDependency) && rejects(missingGlbBinary)
            && rejects(shortGlbBinary) && rejects(multipleGlbBuffers);

        const std::filesystem::path traversal = makeSource("traversal");
        WritePackageText(traversal / "root.gltf", MinimalGltf("../outside.keep", 16));
        const std::filesystem::path encodedTraversal = makeSource("encoded-traversal");
        WritePackageText(encodedTraversal / "root.gltf", MinimalGltf("%2e%2e/outside.keep", 16));
        const std::filesystem::path encodedSeparator = makeSource("encoded-separator");
        WritePackageText(encodedSeparator / "root.gltf", MinimalGltf("..%2foutside.keep", 16));
        const bool traversalRejected = rejects(traversal) && rejects(encodedTraversal) && rejects(encodedSeparator);

        const std::filesystem::path rootTarget = makeSource("root-target");
        WritePackageText(rootTarget / "root.gltf", MinimalGltf());
        const std::filesystem::path linkedRoot = fixture.Root / "linked-root";
#if defined(GE_PLATFORM_WINDOWS)
        const bool rootSymlinkCreated = ::CreateSymbolicLinkW(
            linkedRoot.c_str(), rootTarget.c_str(),
            SYMBOLIC_LINK_FLAG_DIRECTORY | 0x2u) != FALSE;
        const DWORD rootSymlinkError = rootSymlinkCreated ? ERROR_SUCCESS : ::GetLastError();
#else
        filesystemError.clear();
        std::filesystem::create_directory_symlink(rootTarget, linkedRoot, filesystemError);
        const bool rootSymlinkCreated = !filesystemError;
#endif
        const std::filesystem::path childSymlink = makeSource("child-symlink");
        WritePackageText(childSymlink / "root.gltf", MinimalGltf());
#if defined(GE_PLATFORM_WINDOWS)
        const bool childSymlinkCreated = ::CreateSymbolicLinkW(
            (childSymlink / "escape.bin").c_str(), outside.c_str(), 0x2u) != FALSE;
        const DWORD childSymlinkError = childSymlinkCreated ? ERROR_SUCCESS : ::GetLastError();
#else
        filesystemError.clear();
        std::filesystem::create_symlink(outside, childSymlink / "escape.bin", filesystemError);
        const bool childSymlinkCreated = !filesystemError;
#endif
        const std::filesystem::path hardlink = makeSource("hardlink");
        WritePackageText(hardlink / "root.gltf", MinimalGltf());
        filesystemError.clear();
        std::filesystem::create_hard_link(outside, hardlink / "aliased.bin", filesystemError);
        const bool hardlinkCreated = !filesystemError;
#if defined(GE_PLATFORM_LINUX)
        const std::filesystem::path fifo = makeSource("fifo");
        WritePackageText(fifo / "root.gltf", MinimalGltf());
        const bool fifoCreated = mkfifo((fifo / "pipe").c_str(), 0600) == 0;
        const bool objectTypesRejected = rootSymlinkCreated && childSymlinkCreated && hardlinkCreated && fifoCreated
            && rejects(linkedRoot) && rejects(childSymlink) && rejects(hardlink) && rejects(fifo);
#else
        const bool symlinkPrivilegeUnavailable = !rootSymlinkCreated && !childSymlinkCreated
            && rootSymlinkError == ERROR_PRIVILEGE_NOT_HELD
            && childSymlinkError == ERROR_PRIVILEGE_NOT_HELD;
        if (symlinkPrivilegeUnavailable)
            std::cout << "[  SKIPPED ] Windows package snapshot symlink reparse subcase: privilege unavailable\n";
        const bool symlinksRejected = rootSymlinkCreated && childSymlinkCreated
            && rejects(linkedRoot) && rejects(childSymlink);
        const bool reparseProbe = symlinkPrivilegeUnavailable || symlinksRejected;
        if (rootSymlinkCreated)
            ::RemoveDirectoryW(linkedRoot.c_str());
        if (childSymlinkCreated)
            ::DeleteFileW((childSymlink / "escape.bin").c_str());
        const std::filesystem::path childJunction = makeSource("child-junction");
        WritePackageText(childJunction / "root.gltf", MinimalGltf());
        const bool junctionCreated = CreatePackageTestJunction(
            childJunction / "escape-directory", rootTarget);
        const bool junctionRejected = junctionCreated && rejects(childJunction);
        if (junctionCreated)
            ::RemoveDirectoryW((childJunction / "escape-directory").c_str());
        const bool objectTypesRejected = reparseProbe && junctionRejected
            && hardlinkCreated && rejects(hardlink);
#endif

        const std::filesystem::path collision = makeSource("case-collision");
#if defined(GE_PLATFORM_WINDOWS)
        HANDLE collisionDirectory = ::CreateFileW(collision.c_str(),
            FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        struct CaseSensitiveDirectoryInfo { DWORD Flags; };
        CaseSensitiveDirectoryInfo caseSensitiveInfo { 1 };
        // FILE_INFO_BY_HANDLE_CLASS value 23 is FileCaseSensitiveInfo; spell it
        // numerically so this optional fixture also compiles against older SDKs.
        const bool collisionFixtureAvailable = collisionDirectory != INVALID_HANDLE_VALUE
            && ::SetFileInformationByHandle(collisionDirectory,
                static_cast<FILE_INFO_BY_HANDLE_CLASS>(23),
                &caseSensitiveInfo, sizeof(caseSensitiveInfo)) != FALSE;
        if (collisionDirectory != INVALID_HANDLE_VALUE)
            ::CloseHandle(collisionDirectory);
        if (!collisionFixtureAvailable)
            std::cout << "[  SKIPPED ] Windows package snapshot portable-collision subcase: case-sensitive fixture unavailable\n";
#endif
        WritePackageText(collision / "root.gltf", MinimalGltf());
        WritePackageText(collision / "Texture.bin", "A");
        WritePackageText(collision / "texture.BIN", "B");
#if defined(GE_PLATFORM_WINDOWS)
        const bool collisionRejected = !collisionFixtureAvailable || rejects(collision);
#else
        const bool collisionRejected = rejects(collision);
#endif
        const std::filesystem::path embeddedData = makeSource("embedded-data");
        WritePackageText(embeddedData / "root.gltf",
            MinimalGltf("data:application/octet-stream;base64,YWJj", 3));
        const std::filesystem::path trailingJson = makeSource("trailing-json");
        std::string nulJson = MinimalGltf();
        nulJson.append("\0{}", 3);
        WritePackageText(trailingJson / "root.gltf", nulJson);
        const std::filesystem::path malformedLiteral = makeSource("malformed-literal");
        WritePackageText(malformedLiteral / "root.gltf",
            R"({"asset":{"version":"2.0"},"invalid":truE})");
        const std::filesystem::path trailingComma = makeSource("trailing-comma");
        WritePackageText(trailingComma / "root.gltf", R"({"asset":{"version":"2.0"},})");
        const std::filesystem::path nestedArchive = makeSource("nested-archive");
        WritePackageText(nestedArchive / "root.gltf", MinimalGltf());
        WritePackageText(nestedArchive / "renamed.bin", "PK\x03\x04payload");
        const std::filesystem::path scriptPayload = makeSource("script-payload");
        WritePackageText(scriptPayload / "root.gltf", MinimalGltf());
        WritePackageText(scriptPayload / "install.sh", "echo unsafe");
        const std::filesystem::path executablePayload = makeSource("executable-payload");
        WritePackageText(executablePayload / "root.gltf", MinimalGltf());
        WritePackageText(executablePayload / "tool.bin", "ordinary bytes");
#if defined(GE_PLATFORM_LINUX)
        chmod((executablePayload / "tool.bin").c_str(), 0700);
        const bool alternateStreamRejected = true;
#else
        WritePackageText(executablePayload / "tool.exe", "ordinary bytes");
        const std::filesystem::path alternateStream = makeSource("alternate-stream");
        WritePackageText(alternateStream / "root.gltf", MinimalGltf());
        WritePackageText(alternateStream / "carrier.bin", "ordinary bytes");
        const std::wstring streamPath = (alternateStream / "carrier.bin").wstring() + L":hidden";
        HANDLE stream = ::CreateFileW(streamPath.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const bool alternateStreamFixtureAvailable = stream != INVALID_HANDLE_VALUE;
        if (stream != INVALID_HANDLE_VALUE)
            ::CloseHandle(stream);
        if (!alternateStreamFixtureAvailable)
            std::cout << "[  SKIPPED ] Windows package snapshot alternate-stream subcase: filesystem support unavailable\n";
        const bool alternateStreamRejected = !alternateStreamFixtureAvailable
            || rejects(alternateStream);
#endif
        const bool unsupportedRejected = rejects(embeddedData) && rejects(trailingJson)
            && rejects(malformedLiteral) && rejects(trailingComma)
            && rejects(nestedArchive) && rejects(scriptPayload) && rejects(executablePayload)
            && alternateStreamRejected;
        const std::filesystem::path publicStaging = fixture.Root / "public-staging";
        std::filesystem::create_directories(publicStaging, filesystemError);
#if defined(GE_PLATFORM_LINUX)
        chmod(publicStaging.c_str(), 0755);
#else
        const bool publicAclApplied = MakePackageTestDirectoryPublic(publicStaging);
#endif
        LocalPackageSnapshot publicSnapshot;
        std::string publicError;
        const bool publicStagingRejected = !LocalPackageSnapshot::Create(
            rootTarget, publicStaging, {}, publicSnapshot, publicError)
#if defined(GE_PLATFORM_WINDOWS)
            && publicAclApplied
#endif
            && !publicSnapshot.IsValid() && !publicError.empty();
#if defined(GE_PLATFORM_WINDOWS)
        MakePackageTestFileWritable(publicStaging);
#endif
        const bool sentinelPreserved = ReadPackageText(outside) == "outside sentinel";
        return Expect(validGlbAccepted && rootsRejected && traversalRejected && dependencyClosureRejected,
                "snapshot accepts a minimal GLB and rejects missing/ambiguous roots, corrupt GLB, missing dependencies, and plain or encoded traversal")
            && Expect(objectTypesRejected && collisionRejected && unsupportedRejected
                    && publicStagingRejected && sentinelPreserved,
                "snapshot rejects links, special objects, portable collisions, unsafe payloads, and non-private staging without touching outside data");
    }

#if defined(GE_PLATFORM_LINUX)
    // A regular file swapped for a FIFO after the inventory used to block openat(2) forever
    // (no writer ever arrives), wedging the import worker where Cancel cannot reach. The
    // snapshot must now reject the substituted object in bounded time. A watchdog opens the
    // FIFO read-write when the worker is still stuck, so a regression fails instead of hanging.
    bool TestLocalPackageSnapshotRejectsFifoSwapWithoutBlocking()
    {
        using namespace Engine;
        ScopedPackageTestRoot fixture;
        const std::filesystem::path source = fixture.Root / "source";
        const std::filesystem::path staging = fixture.Root / "private-staging";
        std::error_code filesystemError;
        std::filesystem::create_directories(source, filesystemError);
        std::filesystem::create_directories(staging, filesystemError);
        std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, filesystemError);
        WritePackageText(source / "root.gltf", MinimalGltf("d.bin", 3));
        WritePackageText(source / "d.bin", "abc");

        std::atomic<bool> swapped { false };
        std::atomic<bool> finished { false };
        std::atomic<bool> created { true };
        std::string error;
        LocalPackageSnapshotOptions options;
        options.TestHook = [&](LocalPackageSnapshotHookPoint point, std::string_view)
        {
            // The inventory is complete and the copy phase has not opened a file yet.
            if (point == LocalPackageSnapshotHookPoint::InventoryComplete && !swapped.exchange(true))
            {
                std::error_code removeError;
                std::filesystem::remove(source / "d.bin", removeError);
                if (removeError || ::mkfifo((source / "d.bin").c_str(), 0600) != 0)
                    swapped = false;
            }
        };
        LocalPackageSnapshot snapshot;
        std::thread worker([&]
        {
            created = LocalPackageSnapshot::Create(source, staging, options, snapshot, error);
            finished = true;
        });
        const auto deadline = std::chrono::steady_clock::now() + SpiralTests::kHangGuard;
        while (!finished && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const bool blocked = !finished;
        if (blocked)
        {
            // Release a worker stuck in open(2) so the join below cannot hang the suite.
            const int release = ::open((source / "d.bin").c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (release >= 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                ::close(release);
            }
        }
        worker.join();
        return Expect(swapped, "FIFO swap fixture ran")
            && Expect(!blocked, "snapshot does not block on a FIFO swapped in after the inventory")
            && Expect(!created && !snapshot.IsValid() && !error.empty(),
                "snapshot rejects the FIFO that replaced a regular file")
            && Expect(DirectoryEntryCount(staging) == 0, "rejected snapshot leaves no staging residue");
    }
#endif

    bool TestLocalPackageSnapshotLimitsRacesAndCancellation()
    {
#if !defined(GE_PLATFORM_LINUX) && !defined(GE_PLATFORM_WINDOWS)
        SpiralTests::ReportSkipped("local package snapshots are implemented only on Windows and Linux");
        return true;
#endif
        using namespace Engine;
        ScopedPackageTestRoot fixture;
        const std::filesystem::path source = fixture.Root / "source";
        const std::filesystem::path staging = fixture.Root / "private-staging";
        const std::filesystem::path outside = fixture.Root / "outside.keep";
        std::error_code filesystemError;
        std::filesystem::create_directories(source, filesystemError);
        std::filesystem::create_directories(staging, filesystemError);
        std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, filesystemError);
#if defined(GE_PLATFORM_WINDOWS)
        const bool stagingPrepared = MakePackageTestDirectoryPrivate(staging);
#else
        const bool stagingPrepared = true;
#endif
        const std::string gltf = MinimalGltf("d.bin", 3);
        WritePackageText(source / "root.gltf", gltf);
        WritePackageText(source / "d.bin", "abc");
        WritePackageText(outside, "outside sentinel");

        const auto createsWith = [&](const LocalPackageSnapshotOptions& options)
        {
            LocalPackageSnapshot snapshot;
            std::string error;
            return LocalPackageSnapshot::Create(source, staging, options, snapshot, error);
        };
        const auto boundary = [&](u64 exact, const std::function<void(LocalPackageSnapshotOptions&, u64)>& setLimit)
        {
            LocalPackageSnapshotOptions below;
            setLimit(below, exact - 1);
            LocalPackageSnapshotOptions at;
            setLimit(at, exact);
            LocalPackageSnapshotOptions above;
            setLimit(above, exact + 1);
            return !createsWith(below) && createsWith(at) && createsWith(above)
                && DirectoryEntryCount(staging) == 0;
        };
        const u64 longestPath = std::max<u64>(std::string_view("root.gltf").size(), std::string_view("d.bin").size());
        const u64 largestFile = std::max<u64>(gltf.size(), 3);
        const u64 aggregate = static_cast<u64>(gltf.size()) + 3;
        const bool boundaries = boundary(2, [](auto& options, u64 value) { options.Limits.MaximumFileCount = value; })
            && boundary(1, [](auto& options, u64 value) { options.Limits.MaximumDepth = value; })
            && boundary(longestPath, [](auto& options, u64 value) { options.Limits.MaximumPathBytes = value; })
            && boundary(longestPath, [](auto& options, u64 value) { options.Limits.MaximumSegmentBytes = value; })
            && boundary(largestFile, [](auto& options, u64 value) { options.Limits.MaximumFileBytes = value; })
            && boundary(aggregate, [](auto& options, u64 value) { options.Limits.MaximumAggregateBytes = value; })
            && boundary(gltf.size(), [](auto& options, u64 value) { options.Limits.MaximumGltfJsonBytes = value; });
        const bool preparedBoundaries = stagingPrepared && boundaries;
#if defined(GE_PLATFORM_WINDOWS)
        if (!preparedBoundaries)
            std::cerr << "  Windows snapshot limit-boundary setup failure: staging-private="
                << (stagingPrepared ? "yes" : "no")
                << " boundaries=" << (boundaries ? "pass" : "fail") << '\n';
#endif

        bool changedHookAttempted = false;
        bool changedHookRan = false;
        LocalPackageSnapshotOptions changedOptions;
        changedOptions.TestHook = [&](LocalPackageSnapshotHookPoint point, std::string_view relativePath)
        {
            if (!changedHookRan && point == LocalPackageSnapshotHookPoint::BeforeFileCopy
                && relativePath == "d.bin")
            {
                changedHookAttempted = true;
                changedHookRan = WritePackageText(source / "d.bin", "xyz");
            }
        };
        LocalPackageSnapshot changedSnapshot;
        std::string changedError;
        const bool changedCreated = LocalPackageSnapshot::Create(
            source, staging, changedOptions, changedSnapshot, changedError);
        const bool changedRejectedOrPrevented = changedHookAttempted
            && (changedHookRan
                ? (!changedCreated && !changedSnapshot.IsValid())
                : (changedCreated && changedSnapshot.IsValid()
                    && ReadPackageText(source / "d.bin") == "abc"));
        changedSnapshot = LocalPackageSnapshot {};
        const bool changedCleanup = DirectoryEntryCount(staging) == 0;
        WritePackageText(source / "d.bin", "abc");

        const std::filesystem::path replacedFile = source / "d.replaced";
        bool identityHookAttempted = false;
        bool identityHookRan = false;
        LocalPackageSnapshotOptions identityOptions;
        identityOptions.TestHook = [&](LocalPackageSnapshotHookPoint point, std::string_view relativePath)
        {
            if (identityHookRan || point != LocalPackageSnapshotHookPoint::BeforeFileCopy
                || relativePath != "d.bin")
                return;
            identityHookAttempted = true;
            filesystemError.clear();
            std::filesystem::rename(source / "d.bin", replacedFile, filesystemError);
            identityHookRan = !filesystemError && WritePackageText(source / "d.bin", "abc");
        };
        LocalPackageSnapshot identitySnapshot;
        std::string identityError;
        const bool identityCreated = LocalPackageSnapshot::Create(
            source, staging, identityOptions, identitySnapshot, identityError);
        const bool identityReplacementRejectedOrPrevented = identityHookAttempted
            && (identityHookRan
                ? (!identityCreated && !identitySnapshot.IsValid())
                : (identityCreated && identitySnapshot.IsValid()
                    && ReadPackageText(source / "d.bin") == "abc"));
        identitySnapshot = LocalPackageSnapshot {};
        const bool identityCleanup = DirectoryEntryCount(staging) == 0;
        std::filesystem::remove(replacedFile, filesystemError);
        WritePackageText(source / "d.bin", "abc");

        const std::filesystem::path directorySource = fixture.Root / "directory-identity-source";
        WritePackageText(directorySource / "root.gltf", MinimalGltf());
        WritePackageText(directorySource / "folder/payload.bin", "abc");
        const std::filesystem::path replacedDirectory = directorySource / "folder.replaced";
        bool directoryIdentityHookAttempted = false;
        bool directoryIdentityHookRan = false;
        LocalPackageSnapshotOptions directoryIdentityOptions;
        directoryIdentityOptions.TestHook = [&](LocalPackageSnapshotHookPoint point,
            std::string_view relativePath)
        {
            if (directoryIdentityHookRan
                || point != LocalPackageSnapshotHookPoint::InventoryEntry
                || relativePath != "folder")
                return;
            directoryIdentityHookAttempted = true;
            filesystemError.clear();
            std::filesystem::rename(
                directorySource / "folder", replacedDirectory, filesystemError);
            if (!filesystemError)
            {
                std::filesystem::create_directory(
                    directorySource / "folder", filesystemError);
                directoryIdentityHookRan = !filesystemError;
            }
        };
        LocalPackageSnapshot directoryIdentitySnapshot;
        std::string directoryIdentityError;
        const bool directoryIdentityCreated = LocalPackageSnapshot::Create(
            directorySource, staging, directoryIdentityOptions,
            directoryIdentitySnapshot, directoryIdentityError);
        const bool directoryIdentityReplacementRejectedOrPrevented = directoryIdentityHookAttempted
            && (directoryIdentityHookRan
                ? (!directoryIdentityCreated && !directoryIdentitySnapshot.IsValid())
                : (directoryIdentityCreated && directoryIdentitySnapshot.IsValid()
                    && ReadPackageText(directorySource / "folder/payload.bin") == "abc"));
        directoryIdentitySnapshot = LocalPackageSnapshot {};
        const bool directoryIdentityCleanup = DirectoryEntryCount(staging) == 0;

        const auto cancelsAt = [&](LocalPackageSnapshotHookPoint cancellationPoint)
        {
            bool cancelled = false;
            LocalPackageSnapshotOptions options;
            options.TestHook = [&](LocalPackageSnapshotHookPoint point, std::string_view)
            {
                if (point == cancellationPoint)
                    cancelled = true;
            };
            options.IsCancelled = [&]() { return cancelled; };
            LocalPackageSnapshot snapshot;
            std::string error;
            return !LocalPackageSnapshot::Create(source, staging, options, snapshot, error)
                && cancelled && !snapshot.IsValid() && DirectoryEntryCount(staging) == 0;
        };
        LocalPackageSnapshotOptions immediateOptions;
        immediateOptions.IsCancelled = []() { return true; };
        const bool cancellations = !createsWith(immediateOptions)
            && cancelsAt(LocalPackageSnapshotHookPoint::StagingCreated)
            && cancelsAt(LocalPackageSnapshotHookPoint::InventoryEntry)
            && cancelsAt(LocalPackageSnapshotHookPoint::InventoryComplete)
            && cancelsAt(LocalPackageSnapshotHookPoint::BeforeFileCopy)
            && cancelsAt(LocalPackageSnapshotHookPoint::AfterFileCopy)
            && cancelsAt(LocalPackageSnapshotHookPoint::BeforeReenumeration)
            && cancelsAt(LocalPackageSnapshotHookPoint::BeforeDependencyValidation)
            && cancelsAt(LocalPackageSnapshotHookPoint::BeforeCommit);

        LocalPackageSnapshotOptions throwingOptions;
        throwingOptions.TestHook = [](LocalPackageSnapshotHookPoint point, std::string_view)
        {
            if (point == LocalPackageSnapshotHookPoint::InventoryComplete)
                throw std::runtime_error("injected snapshot callback failure");
        };
        LocalPackageSnapshot throwingSnapshot;
        std::string throwingError;
        const bool throwingCallbackRejected = !LocalPackageSnapshot::Create(
            source, staging, throwingOptions, throwingSnapshot, throwingError)
            && !throwingSnapshot.IsValid() && !throwingError.empty()
            && DirectoryEntryCount(staging) == 0;

        LocalPackageSnapshotOptions tamperedOptions;
        bool stagedFileReplaced = false;
        tamperedOptions.TestHook = [&](LocalPackageSnapshotHookPoint point, std::string_view)
        {
            if (point != LocalPackageSnapshotHookPoint::BeforeCommit || stagedFileReplaced)
                return;
            for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(staging))
            {
                const std::filesystem::path stagedRoot = entry.path() / "root.gltf";
                if (!std::filesystem::exists(stagedRoot))
                    continue;
#if defined(GE_PLATFORM_WINDOWS)
                const bool madeWritable = MakePackageTestFileWritable(stagedRoot);
                stagedFileReplaced = madeWritable && WritePackageText(stagedRoot, MinimalGltf());
#else
                std::filesystem::permissions(stagedRoot, std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace, filesystemError);
                stagedFileReplaced = !filesystemError && WritePackageText(stagedRoot, MinimalGltf());
#endif
                break;
            }
        };
        LocalPackageSnapshot tamperedSnapshot;
        std::string tamperedError;
        const bool stagedTamperingRejected = !LocalPackageSnapshot::Create(
            source, staging, tamperedOptions, tamperedSnapshot, tamperedError)
            && stagedFileReplaced && !tamperedSnapshot.IsValid()
            && DirectoryEntryCount(staging) == 0;

        LocalPackageSnapshot retainedSnapshot;
        const std::filesystem::path movedStaging = fixture.Root / "moved-private-staging";
        std::string retainedError;
        std::string retainedBytes;
        const bool retainedIdentity = LocalPackageSnapshot::Create(
            source, staging, {}, retainedSnapshot, retainedError);
        filesystemError.clear();
        std::filesystem::rename(staging, movedStaging, filesystemError);
        const bool stagingParentRenamed = !filesystemError;
        if (stagingParentRenamed)
        {
            std::filesystem::create_directories(staging, filesystemError);
            std::filesystem::permissions(staging, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, filesystemError);
        }
        const bool stagingParentReplaced = stagingParentRenamed && !filesystemError
            && WritePackageText(staging / "replacement.keep", "replacement sentinel");
        const bool stagingParentReplacementPrevented = !stagingParentRenamed
            && std::filesystem::is_directory(staging)
            && !std::filesystem::exists(movedStaging);
        const bool retainedStreamed = retainedIdentity
            && (stagingParentReplaced || stagingParentReplacementPrevented)
            && retainedSnapshot.StreamFile("root.gltf", [&](std::span<const u8> bytes)
                { retainedBytes.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); return true; }, retainedError);
        const bool replacementSentinelPreserved = stagingParentReplacementPrevented
            || (stagingParentReplaced
                && ReadPackageText(staging / "replacement.keep") == "replacement sentinel");
        const bool retainedAfterReplacement = retainedStreamed
            && retainedBytes == gltf && replacementSentinelPreserved;
        retainedSnapshot = LocalPackageSnapshot {};
        const size_t ownedParentEntries = DirectoryEntryCount(
            stagingParentRenamed ? movedStaging : staging);
        const bool retainedCleanup = ownedParentEntries == 0
            && (stagingParentReplacementPrevented
                || ReadPackageText(staging / "replacement.keep") == "replacement sentinel");
        const bool sentinels = ReadPackageText(source / "d.bin") == "abc"
            && ReadPackageText(outside) == "outside sentinel";
        const bool raceAndLifecycleChecks = changedRejectedOrPrevented && changedCleanup
            && identityReplacementRejectedOrPrevented && identityCleanup
            && directoryIdentityReplacementRejectedOrPrevented && directoryIdentityCleanup
            && cancellations && throwingCallbackRejected && stagedTamperingRejected
            && retainedAfterReplacement && retainedCleanup && sentinels;
#if defined(GE_PLATFORM_WINDOWS)
        if (!raceAndLifecycleChecks)
            std::cerr << "  Windows snapshot race/lifecycle failure: changed="
                << (changedRejectedOrPrevented && changedCleanup ? "pass" : "fail")
                << " fileIdentity="
                << (identityReplacementRejectedOrPrevented && identityCleanup ? "pass" : "fail")
                << " directoryIdentity="
                << (directoryIdentityReplacementRejectedOrPrevented && directoryIdentityCleanup ? "pass" : "fail")
                << " cancellations=" << (cancellations ? "pass" : "fail")
                << " throw=" << (throwingCallbackRejected ? "pass" : "fail")
                << " tamper=" << (stagedTamperingRejected ? "pass" : "fail")
                << " retained=" << (retainedAfterReplacement && retainedCleanup ? "pass" : "fail")
                << "{identity=" << (retainedIdentity ? "pass" : "fail")
                << ",parent-replaced=" << (stagingParentReplaced ? "pass" : "fail")
                << ",replacement-prevented=" << (stagingParentReplacementPrevented ? "pass" : "fail")
                << ",stream=" << (retainedStreamed ? "pass" : "fail")
                << ",stream-error=" << retainedError
                << ",bytes=" << (retainedBytes == gltf ? "pass" : "fail")
                << ",replacement-sentinel=" << (replacementSentinelPreserved ? "pass" : "fail")
                << ",cleanup-count=" << ownedParentEntries << "}"
                << " sentinels=" << (sentinels ? "pass" : "fail") << '\n';
#endif
        return Expect(preparedBoundaries,
                "snapshot enforces B-1/B/B+1 file-count, depth, path, segment, per-file, and aggregate limits")
            && Expect(raceAndLifecycleChecks,
                "snapshot detects or prevents source replacement, cancels at every exposed boundary, retains exact identity across or prevents parent replacement, and cleans only owned staging");
    }
#endif

    bool TestGeneratedCounterexampleArtifactPreservesReplayData()
    {
        using namespace Spiral::Tests;
        const std::filesystem::path path = TestFilePath("generated-counterexample.json");
        std::error_code filesystemError;
        std::filesystem::remove(path, filesystemError);

        Counterexample failure;
        failure.Seed = 42;
        failure.Iteration = 7;
        failure.Message = "synthetic artifact invariant";
        failure.OriginalTrace = { 9, 8, 7 };
        failure.MinimizedTrace = { 9, 8 };
        const std::string rerun = "EngineTests --test generated --seed 42 --replay-trace 9,8";
        std::string error;
        const bool written = WriteCounterexample(path, "generated artifact test", failure, rerun, error);
        std::ifstream input(path, std::ios::binary);
        const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        std::filesystem::remove(path, filesystemError);
        return Expect(written && error.empty(), "counterexample artifact publishes atomically")
            && Expect(contents.find("\"seed\":42") != std::string::npos
                    && contents.find("\"originalTrace\":\"9,8,7\"") != std::string::npos
                    && contents.find("\"minimizedTrace\":\"9,8\"") != std::string::npos
                    && contents.find("--replay-trace 9,8") != std::string::npos,
                "counterexample artifact retains exact seed, original/minimized traces, and rerun command");
    }

    std::filesystem::path FindStructuredFuzzCorpus()
    {
        const auto search = [](std::filesystem::path root)
        {
            for (int depth = 0; depth < 8 && !root.empty(); ++depth)
            {
                const std::filesystem::path candidate = root / "Tests/Corpus/Fuzz";
                if (std::filesystem::is_directory(candidate)) return candidate;
                root = root.parent_path();
            }
            return std::filesystem::path {};
        };
        if (const std::filesystem::path fromWorkingDirectory = search(std::filesystem::current_path());
            !fromWorkingDirectory.empty()) return fromWorkingDirectory;
        return search(std::filesystem::absolute(g_TestExecutable).parent_path());
    }

    bool TestStructuredFuzzCorpusReplay()
    {
        const std::filesystem::path corpus = FindStructuredFuzzCorpus();
        std::string error;
        const bool replayed = Spiral::Tests::ReplayStructuredCorpus(
            corpus, g_GeneratedFailureDirectory / "structured-fuzz", error);
        if (!replayed) std::cerr << "  Structured fuzz replay failed: " << error << '\n';
        return Expect(replayed,
            "checked-in Scene and portable-shader corpus replays valid generation, field corruption, truncation, version edits, bit flips, and crossover");
    }

    bool TestFramePacingPolicyResolutionAndValidation()
    {
        const Engine::FramePacingPolicy responsiveProject {};
        Engine::GameFramePacingSettings gameSettings;
        const Engine::ResolvedFramePacingPolicy inherited = gameSettings.Resolve(responsiveProject);

        Engine::FramePacingPolicy smoothProject;
        smoothProject.Mode = Engine::FramePacingMode::SmoothFrametime;
        smoothProject.SmoothTargetFramesPerSecond = 120.0;
        const bool smoothProjectValid = Engine::IsValidFramePacingPolicy(smoothProject);
        const bool invalidTargetRejected = !Engine::IsValidSmoothTargetFramesPerSecond(0.0);
        const bool smoothOverrideApplied = gameSettings.SetRuntimeOverride(
            Engine::FramePacingOverride::SmoothFrametime, smoothProject);
        const Engine::ResolvedFramePacingPolicy overridden = gameSettings.Resolve(responsiveProject);
        gameSettings.ClearRuntimeOverride();
        const Engine::ResolvedFramePacingPolicy cleared = gameSettings.Resolve(smoothProject);
        const Engine::ResolvedFramePacingPolicy interFrameSnapshot = gameSettings.Resolve(smoothProject);
        gameSettings.SetRuntimeOverride(Engine::FramePacingOverride::Responsive, smoothProject);
        const Engine::ResolvedFramePacingPolicy nextFrameSnapshot = gameSettings.Resolve(smoothProject);

        Engine::FramePacingPolicy invalidSmoothProject = smoothProject;
        invalidSmoothProject.SmoothTargetFramesPerSecond = 0.0;
        const Engine::FramePacingOverride beforeRejectedUpdate = gameSettings.GetRuntimeOverride();
        const bool invalidOverrideRejected = !gameSettings.SetRuntimeOverride(
            Engine::FramePacingOverride::SmoothFrametime, invalidSmoothProject);

        return Expect(inherited.EffectiveMode == Engine::FramePacingMode::Responsive
                && !inherited.SmoothTargetFramesPerSecond
                && std::string_view(inherited.Behavior) == "no-intentional-wait",
                "Responsive project default resolves without an intentional wait or engine target")
            && Expect(smoothProjectValid && invalidTargetRejected,
                "Smooth Frametime target validation accepts maintainable targets and rejects invalid targets")
            && Expect(smoothOverrideApplied
                    && overridden.EffectiveMode == Engine::FramePacingMode::SmoothFrametime
                    && overridden.SmoothTargetFramesPerSecond
                    && *overridden.SmoothTargetFramesPerSecond == 60.0,
                "runtime Smooth Frametime override deterministically uses the project target")
            && Expect(cleared.RuntimeOverride == Engine::FramePacingOverride::InheritProject
                    && cleared.EffectiveMode == Engine::FramePacingMode::SmoothFrametime
                    && cleared.SmoothTargetFramesPerSecond
                    && *cleared.SmoothTargetFramesPerSecond == 120.0,
                "clearing the runtime override restores the project default")
            && Expect(interFrameSnapshot.Candidate == Engine::SmoothFrametimeCandidate::InterFrame
                    && interFrameSnapshot.EffectiveMode == Engine::FramePacingMode::SmoothFrametime
                    && nextFrameSnapshot.Candidate == Engine::SmoothFrametimeCandidate::InterFrame
                    && nextFrameSnapshot.EffectiveMode == Engine::FramePacingMode::Responsive,
                "game Smooth resolves only to InterFrame across runtime changes")
            && Expect(invalidOverrideRejected
                    && gameSettings.GetRuntimeOverride() == beforeRejectedUpdate,
                "invalid Smooth Frametime override updates leave the prior runtime state unchanged");
    }

    bool TestRendererColorPipelineSettingsValidateExposureAndPostToneMapGrade()
    {
        using namespace Engine;

        const RendererColorPipelineSettings defaults;
        const bool defaultValid = IsValidRendererColorPipelineSettings(defaults)
            && defaults.ManualExposureEV100 == 0.0
            && defaults.PostToneMapSaturation == 1.0
            && defaults.PostToneMapContrast == 1.0
            && defaults.ExposureMode == RendererExposureMode::ManualEV100
            && defaults.CameraApertureFNumber == 1.0
            && defaults.CameraShutterSeconds == 1.0
            && defaults.CameraISO == 100.0
            && EffectiveExposureEV100(defaults) == 0.0
            && ManualExposureScale(defaults) == 1.0;

        const RendererColorPipelineSettings minimum { kMinimumManualExposureEV100 };
        const RendererColorPipelineSettings maximum { kMaximumManualExposureEV100 };
        const bool boundsAccepted = IsValidRendererColorPipelineSettings(minimum)
            && IsValidRendererColorPipelineSettings(maximum);
        const bool belowRejected = !IsValidRendererColorPipelineSettings(
            { kMinimumManualExposureEV100 - 0.25 });
        const bool aboveRejected = !IsValidRendererColorPipelineSettings(
            { kMaximumManualExposureEV100 + 0.25 });
        const bool nanRejected = !IsValidRendererColorPipelineSettings(
            { std::numeric_limits<double>::quiet_NaN() });
        const bool infinityRejected = !IsValidRendererColorPipelineSettings(
            { std::numeric_limits<double>::infinity() });
        const bool saturationBoundsAccepted = IsValidRendererColorPipelineSettings(
            { 0.0, kMinimumPostToneMapSaturation, 1.0 })
            && IsValidRendererColorPipelineSettings({ 0.0, kMaximumPostToneMapSaturation, 1.0 });
        const bool saturationBoundsRejected = !IsValidRendererColorPipelineSettings(
            { 0.0, kMinimumPostToneMapSaturation - 0.01, 1.0 })
            && !IsValidRendererColorPipelineSettings({ 0.0, kMaximumPostToneMapSaturation + 0.01, 1.0 });
        const bool saturationNonfiniteRejected = !IsValidRendererColorPipelineSettings(
            { 0.0, std::numeric_limits<double>::quiet_NaN(), 1.0 });
        const bool contrastBoundsAccepted = IsValidRendererColorPipelineSettings(
            { 0.0, 1.0, kMinimumPostToneMapContrast })
            && IsValidRendererColorPipelineSettings({ 0.0, 1.0, kMaximumPostToneMapContrast });
        const bool contrastBoundsRejected = !IsValidRendererColorPipelineSettings(
            { 0.0, 1.0, kMinimumPostToneMapContrast - 0.01 })
            && !IsValidRendererColorPipelineSettings({ 0.0, 1.0, kMaximumPostToneMapContrast + 0.01 });
        const bool contrastNonfiniteRejected = !IsValidRendererColorPipelineSettings(
            { 0.0, 1.0, std::numeric_limits<double>::infinity() });

        const RendererColorPipelineSettings brighter { -2.0 };
        const RendererColorPipelineSettings darker { 2.0 };
        const bool signConvention = ManualExposureScale(brighter) == 4.0
            && ManualExposureScale(darker) == 0.25;

        ScenePreExposureState defaultPreExposure;
        ScenePreExposureState darkerPreExposure;
        ScenePreExposureState brightestPreExposure;
        ScenePreExposureState darkestPreExposure;
        const bool preExposureResolved = TryResolveScenePreExposure(
                defaults, defaultPreExposure)
            && TryResolveScenePreExposure(darker, darkerPreExposure)
            && TryResolveScenePreExposure(minimum, brightestPreExposure)
            && TryResolveScenePreExposure(maximum, darkestPreExposure)
            && defaultPreExposure == ScenePreExposureState {}
            && darkerPreExposure.EffectiveExposureEV100 == 2.0
            && darkerPreExposure.Scale == 0.25f
            && darkerPreExposure.MaximumSceneLinearChannel == 262016.0f
            && brightestPreExposure.Scale == 65536.0f
            && darkestPreExposure.Scale == 1.0f / 65536.0f
            && IsValidScenePreExposureState(defaultPreExposure)
            && IsValidScenePreExposureState(darkerPreExposure)
            && IsValidScenePreExposureState(brightestPreExposure)
            && IsValidScenePreExposureState(darkestPreExposure);
        Math::Vec3 preExposedSentinel { 9.0f, 8.0f, 7.0f };
        Math::Vec3 preExposed = preExposedSentinel;
        const bool finiteStorageBound = TryPreExposeSceneLinear(
                { 2.0f, 1.0f, 0.5f }, brightestPreExposure, preExposed)
            && preExposed.X == kMaximumFiniteRgba16Float
            && preExposed.Y == kMaximumFiniteRgba16Float
            && preExposed.Z == 32768.0f;
        Math::Vec3 onceExposed;
        const bool exposureAppliedOnce = TryPreExposeSceneLinear(
                { 0.5f, -1.0f, 1.0f }, darkerPreExposure, onceExposed)
            && onceExposed.X == 0.125f && onceExposed.Y == 0.0f
            && onceExposed.Z == 0.25f
            && onceExposed.X != 0.5f * darkerPreExposure.Scale
                * darkerPreExposure.Scale;
        ScenePreExposureState retainedPreExposure { 3.0, 4.0f, 5.0f };
        const ScenePreExposureState preExposureBeforeReject = retainedPreExposure;
        RendererColorPipelineSettings invalidPreExposureSettings = defaults;
        invalidPreExposureSettings.ManualExposureEV100 =
            std::numeric_limits<double>::quiet_NaN();
        ScenePreExposureState forgedPreExposure = defaultPreExposure;
        forgedPreExposure.Scale = 2.0f;
        const Math::Vec3 outputBeforeReject = preExposedSentinel;
        preExposed = outputBeforeReject;
        const bool preExposureRejectsTransactionally =
            !TryResolveScenePreExposure(invalidPreExposureSettings, retainedPreExposure)
            && retainedPreExposure == preExposureBeforeReject
            && !TryPreExposeSceneLinear({ 1.0f, 1.0f, 1.0f },
                forgedPreExposure, preExposed)
            && preExposed.X == outputBeforeReject.X
            && preExposed.Y == outputBeforeReject.Y
            && preExposed.Z == outputBeforeReject.Z
            && !TryPreExposeSceneLinear(
                { std::numeric_limits<float>::infinity(), 1.0f, 1.0f },
                defaultPreExposure, preExposed)
            && preExposed.X == outputBeforeReject.X
            && preExposed.Y == outputBeforeReject.Y
            && preExposed.Z == outputBeforeReject.Z;

        // Contract 15C for the clear colour: the sky-off background keeps every boundary but exposure.
        Math::Vec3 screenClear;
        Math::Vec3 litClear;
        Math::Vec3 rejectedClear = preExposedSentinel;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float infinity = std::numeric_limits<float>::infinity();
        const bool clearColorBoundary =
            TryPrepareSceneClearColor({ -2.0f, 0.5f, 1.0e30f }, false, darkerPreExposure, screenClear)
            && screenClear.X == 0.0f && screenClear.Y == 0.5f && screenClear.Z == kMaximumFiniteRgba16Float
            && TryPrepareSceneClearColor({ -2.0f, 0.5f, 1.0e30f }, true, darkerPreExposure, litClear)
            && litClear.X == 0.0f && litClear.Y == 0.125f && litClear.Z == kMaximumFiniteRgba16Float
            && !TryPrepareSceneClearColor({ nan, 0.0f, 0.0f }, false, darkerPreExposure, rejectedClear)
            && !TryPrepareSceneClearColor({ 0.0f, infinity, 0.0f }, false, darkerPreExposure, rejectedClear)
            && !TryPrepareSceneClearColor({ 0.0f, 0.0f, -infinity }, true, darkerPreExposure, rejectedClear)
            && rejectedClear.X == preExposedSentinel.X && rejectedClear.Y == preExposedSentinel.Y;

        const auto independentCameraEV100 = [](double apertureFNumber, double shutterSeconds, double iso)
        {
            const double exposureValue = (apertureFNumber * apertureFNumber) / shutterSeconds * (100.0 / iso);
            return std::log(exposureValue) / std::log(2.0);
        };

        RendererColorPipelineSettings calibrated;
        calibrated.ExposureMode = RendererExposureMode::CameraCalibration;
        calibrated.CameraApertureFNumber = 2.0;
        calibrated.CameraShutterSeconds = 0.25;
        calibrated.CameraISO = 200.0;
        RendererColorPipelineSettings calibratedBright = calibrated;
        calibratedBright.CameraApertureFNumber = 1.0;
        calibratedBright.CameraShutterSeconds = 4.0;
        calibratedBright.CameraISO = 200.0;
        RendererColorPipelineSettings invalidAperture = calibrated;
        invalidAperture.CameraApertureFNumber = kMinimumCameraApertureFNumber - 0.01;
        RendererColorPipelineSettings invalidShutter = calibrated;
        invalidShutter.CameraShutterSeconds = kMaximumCameraShutterSeconds + 1.0;
        RendererColorPipelineSettings invalidISO = calibrated;
        invalidISO.CameraISO = std::numeric_limits<double>::infinity();
        RendererColorPipelineSettings invalidEffective = calibrated;
        invalidEffective.CameraApertureFNumber = 64.0;
        invalidEffective.CameraShutterSeconds = 1.0 / 8000.0;
        invalidEffective.CameraISO = 1.0;
        const double calibratedEV100 = independentCameraEV100(
            calibrated.CameraApertureFNumber, calibrated.CameraShutterSeconds, calibrated.CameraISO);
        const double calibratedBrightEV100 = independentCameraEV100(
            calibratedBright.CameraApertureFNumber, calibratedBright.CameraShutterSeconds, calibratedBright.CameraISO);
        const bool calibratedExposure =
            IsValidRendererColorPipelineSettings(calibrated)
            && std::abs(calibratedEV100 - 3.0) < 0.0001
            && std::abs(CameraCalibrationExposureEV100(2.0, 0.25, 200.0) - calibratedEV100) < 0.0001
            && std::abs(EffectiveExposureEV100(calibrated) - calibratedEV100) < 0.0001
            && std::abs(ManualExposureScale(calibrated) - std::pow(2.0, -calibratedEV100)) < 0.0001
            && IsValidRendererColorPipelineSettings(calibratedBright)
            && std::abs(calibratedBrightEV100 + 3.0) < 0.0001
            && std::abs(EffectiveExposureEV100(calibratedBright) - calibratedBrightEV100) < 0.0001
            && !IsValidRendererColorPipelineSettings(invalidAperture)
            && !IsValidRendererColorPipelineSettings(invalidShutter)
            && !IsValidRendererColorPipelineSettings(invalidISO)
            && !IsValidRendererColorPipelineSettings(invalidEffective);
        ScenePreExposureState calibratedPreExposure;
        const bool calibratedPreExposureResolved = TryResolveScenePreExposure(
                calibrated, calibratedPreExposure)
            && calibratedPreExposure.EffectiveExposureEV100 == calibratedEV100
            && calibratedPreExposure.Scale == 0.125f
            && IsValidScenePreExposureState(calibratedPreExposure);

        const RendererColorPipelineSettings previous = Renderer::GetColorPipelineSettings();
        RendererColorPipelineSettings graded { -1.0, 0.5, 1.5 };
        graded.ExposureMode = RendererExposureMode::CameraCalibration;
        graded.CameraApertureFNumber = 1.0;
        graded.CameraShutterSeconds = 0.5;
        graded.CameraISO = 100.0;
        const bool published = Renderer::SetColorPipelineSettings(graded)
            && Renderer::GetColorPipelineSettings() == graded;
        const bool invalidPublicationRejected = !Renderer::SetColorPipelineSettings({ 17.0, 1.0, 1.0 })
            && !Renderer::SetColorPipelineSettings({ 0.0, 2.5, 1.0 })
            && !Renderer::SetColorPipelineSettings({ 0.0, 1.0, std::numeric_limits<double>::quiet_NaN() })
            && !Renderer::SetColorPipelineSettings(invalidAperture)
            && Renderer::GetColorPipelineSettings() == graded;
        const bool restored = Renderer::SetColorPipelineSettings(previous)
            && Renderer::GetColorPipelineSettings() == previous;

        return Expect(defaultValid && boundsAccepted && belowRejected && aboveRejected
                && nanRejected && infinityRejected && saturationBoundsAccepted
                && saturationBoundsRejected && saturationNonfiniteRejected
                && contrastBoundsAccepted && contrastBoundsRejected && contrastNonfiniteRejected
                && signConvention && preExposureResolved && finiteStorageBound
                && exposureAppliedOnce && preExposureRejectsTransactionally && clearColorBoundary
                && calibratedExposure && calibratedPreExposureResolved
                && published && invalidPublicationRejected && restored,
            "manual and calibrated EV100 resolve one transactional pre-exposure state, clamp scene-linear RGB to finite RGBA16F, and preserve post-tone-map controls");
    }

    class FakeFramePacingClock final : public Engine::FramePacingClock
    {
    public:
        double NowMilliseconds() override { return Now; }
        void WaitUntilMilliseconds(double deadlineMilliseconds) override
        {
            Waits.push_back(deadlineMilliseconds);
            Now = deadlineMilliseconds + OvershootMilliseconds;
        }

        double Now = 0.0;
        double OvershootMilliseconds = 0.0;
        std::vector<double> Waits;
    };

    class FakeDeadlineWaiterPlatform final : public Engine::Platform::DeadlineWaiterPlatform
    {
    public:
        bool SupportsHighResolutionTimer() const override { return HighResolutionTimerAvailable; }
        void* CreateHighResolutionTimer() override
        {
            ++CreateCalls;
            return CreateSucceeds ? reinterpret_cast<void*>(1) : nullptr;
        }
        void CloseTimer(void* timer) override
        {
            if (timer)
                ++CloseCalls;
        }
        bool ArmTimer(void*, std::chrono::steady_clock::duration relativeDelay) override
        {
            ArmedDelays.push_back(relativeDelay);
            return ArmSucceeds;
        }
        bool WaitTimer(void*) override
        {
            if (WaitIndex >= WaitSucceeds.size() || !WaitSucceeds[WaitIndex])
            {
                ++WaitIndex;
                return false;
            }
            NowPoint += WakeAdvances[WaitIndex++];
            return true;
        }
        std::chrono::steady_clock::time_point Now() override { return NowPoint; }
        double ProcessCpuMilliseconds() override
        {
            return std::chrono::duration<double, std::milli>(NowPoint.time_since_epoch()).count();
        }
        void PortableWaitUntil(std::chrono::steady_clock::time_point deadline) override
        {
            ++PortableWaitCalls;
            NowPoint = deadline;
        }
        void ActiveTailUntil(std::chrono::steady_clock::time_point deadline) override
        {
            ++ActiveTailCalls;
            ActiveTailBudget = deadline - NowPoint;
            NowPoint = deadline;
        }

        bool HighResolutionTimerAvailable = true;
        bool CreateSucceeds = true;
        bool ArmSucceeds = true;
        std::vector<bool> WaitSucceeds { true };
        std::vector<std::chrono::steady_clock::duration> WakeAdvances { std::chrono::milliseconds(1) };
        std::chrono::steady_clock::time_point NowPoint {};
        std::vector<std::chrono::steady_clock::duration> ArmedDelays;
        std::chrono::steady_clock::duration ActiveTailBudget {};
        size_t WaitIndex = 0;
        int CreateCalls = 0;
        int CloseCalls = 0;
        int PortableWaitCalls = 0;
        int ActiveTailCalls = 0;
    };

    bool TestMonotonicDeadlineWaiterDeterministicFailureAndTailPaths()
    {
        const auto deadline = std::chrono::steady_clock::time_point {} + std::chrono::milliseconds(10);

        FakeDeadlineWaiterPlatform earlyWake;
        earlyWake.WakeAdvances = { std::chrono::milliseconds(2), std::chrono::microseconds(7500) };
        earlyWake.WaitSucceeds = { true, true };
        Engine::Platform::DeadlineWaitTelemetry earlyTelemetry;
        {
            Engine::Platform::MonotonicDeadlineWaiter waiter(earlyWake);
            earlyTelemetry = waiter.WaitUntil(deadline);
        }

        FakeDeadlineWaiterPlatform creationFailure;
        creationFailure.CreateSucceeds = false;
        Engine::Platform::DeadlineWaitTelemetry creationTelemetry;
        {
            Engine::Platform::MonotonicDeadlineWaiter waiter(creationFailure);
            creationTelemetry = waiter.WaitUntil(deadline);
        }

        FakeDeadlineWaiterPlatform armFailure;
        armFailure.ArmSucceeds = false;
        Engine::Platform::DeadlineWaitTelemetry armTelemetry;
        {
            Engine::Platform::MonotonicDeadlineWaiter waiter(armFailure);
            armTelemetry = waiter.WaitUntil(deadline);
        }

        FakeDeadlineWaiterPlatform waitFailure;
        waitFailure.WaitSucceeds = { false };
        Engine::Platform::DeadlineWaitTelemetry waitTelemetry;
        {
            Engine::Platform::MonotonicDeadlineWaiter waiter(waitFailure);
            waitTelemetry = waiter.WaitUntil(deadline);
        }

        const bool earlyWakeRetried = earlyTelemetry.Primitive == Engine::Platform::DeadlineWaitPrimitive::WindowsHighResolutionWaitableTimer
            && !earlyTelemetry.FellBack && earlyWake.ArmedDelays.size() == 2
            && earlyWake.ActiveTailCalls == 1 && earlyWake.ActiveTailBudget <= std::chrono::microseconds(500)
            && earlyTelemetry.ActiveTailBudgetMilliseconds == 0.5 && earlyTelemetry.ActiveTailMilliseconds == 0.5
            && earlyTelemetry.TimerWaitMilliseconds == 9.5 && earlyTelemetry.PortableWaitMilliseconds == 0.0
            && earlyWake.CloseCalls == 1;
        const bool creationFallsBack = creationTelemetry.FellBack
            && creationTelemetry.FallbackReason == Engine::Platform::DeadlineWaitFallbackReason::CreationFailed
            && creationTelemetry.TimerWaitMilliseconds == 0.0 && creationTelemetry.PortableWaitMilliseconds == 10.0
            && creationFailure.PortableWaitCalls == 1 && creationFailure.CloseCalls == 0;
        const bool armFallsBack = armTelemetry.FellBack
            && armTelemetry.FallbackReason == Engine::Platform::DeadlineWaitFallbackReason::ArmFailed
            && armFailure.PortableWaitCalls == 1 && armFailure.CloseCalls == 1;
        const bool waitFallsBack = waitTelemetry.FellBack
            && waitTelemetry.FallbackReason == Engine::Platform::DeadlineWaitFallbackReason::WaitFailed
            && waitFailure.PortableWaitCalls == 1 && waitFailure.CloseCalls == 1;

        return Expect(earlyWakeRetried,
                "deadline waiter retries early timer wakes and bounds the final active tail")
            && Expect(creationFallsBack && armFallsBack && waitFallsBack,
                "deadline waiter exposes creation arm and wait fallback reasons and closes created timers");
    }

    bool TestSmoothFrametimePacerDeadlinesAndModeSwitch()
    {
        Engine::ResolvedFramePacingPolicy policy;
        policy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
        policy.SmoothTargetFramesPerSecond = 100.0;
        policy.Candidate = Engine::SmoothFrametimeCandidate::InterFrame;
        Engine::SmoothFrametimePacer pacer;
        FakeFramePacingClock clock;

        const Engine::FramePacingWaitResult first = pacer.Apply(policy, policy.Candidate, clock);
        clock.Now = 2.0;
        clock.OvershootMilliseconds = 0.5;
        const Engine::FramePacingWaitResult waited = pacer.Apply(policy, policy.Candidate, clock);
        clock.Now = 30.0;
        const Engine::FramePacingWaitResult late = pacer.Apply(policy, policy.Candidate, clock);
        policy.EffectiveMode = Engine::FramePacingMode::Responsive;
        const Engine::FramePacingWaitResult responsive = pacer.Apply(policy, policy.Candidate, clock);
        policy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
        const Engine::FramePacingWaitResult afterReset = pacer.Apply(policy, policy.Candidate, clock);
        policy.Candidate = Engine::SmoothFrametimeCandidate::SubmissionGate;
        const Engine::FramePacingWaitResult separateGate = pacer.Apply(policy, policy.Candidate, clock);
        policy.Candidate = Engine::SmoothFrametimeCandidate::InterFrame;
        policy.SmoothTargetFramesPerSecond = 200.0;
        clock.Now = 31.0;
        const Engine::FramePacingWaitResult faster = pacer.Apply(policy, policy.Candidate, clock);
        policy.SmoothTargetFramesPerSecond = 50.0;
        clock.Now = 36.0;
        const Engine::FramePacingWaitResult slower = pacer.Apply(policy, policy.Candidate, clock);

        return Expect(!first.Applied && clock.Waits.size() == 3 && waited.Applied
                && waited.WaitMilliseconds == 8.5 && !waited.DeadlineMissed,
                "Smooth Frametime waits deterministically until the target deadline")
            && Expect(late.DeadlineMissed && !late.Applied && late.WaitMilliseconds == 0.0,
                "late Smooth Frametime frames do not wait or discard work")
            && Expect(!responsive.Applied && !afterReset.Applied && !separateGate.Applied,
                "Responsive resets pacing state and submission gate keeps an independent deadline")
            && Expect(faster.Applied && faster.RequestedDeadlineMilliseconds == 35.0
                    && slower.Applied && slower.RequestedDeadlineMilliseconds == 55.5,
                "target and candidate changes rebase from the last release without reusing stale deadlines");
    }

    // Behavior: the live pacing smoke passes a correct pacer however late the computer delivers, and
    // rejects a missing wait, a wait in the wrong place and an ignored target change.
    // Oracle: the production pacer on the scripted clock, with one defect put into its record.
    bool TestFramePacingSmokeRejectsEachDefect()
    {
        enum class Defect { None, NoWait, WaitNotPassed, WrongPlace, IgnoredTarget, WrongLimiter };
        // Returns whether every frame passed. `lateness` is what a busy computer adds to each interval.
        const auto run = [](Engine::SmoothFrametimeCandidate candidate, double newTarget, double lateness, Defect defect)
        {
            using Phase = Engine::RendererFrameLifecyclePhase;
            const bool interFrame = candidate == Engine::SmoothFrametimeCandidate::InterFrame;
            FakeFramePacingClock real;
            Engine::ScriptedFramePacingClock clock(real);
            Engine::SmoothFrametimePacer pacer;
            Engine::FramePacingSmoke smoke(5.0);
            Engine::RendererFrameTiming previous;
            double previousInterval = 0.0;
            bool passed = true;
            for (Engine::u64 frame = 0; frame < Engine::FramePacingSmoke::kScriptedFrames; ++frame)
            {
                const double target = frame >= 2 ? newTarget : 5.0;
                Engine::RendererFrameTiming timing;
                timing.FrameIndex = frame;
                timing.FramePacingPolicy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
                timing.FramePacingPolicy.Candidate = candidate;
                timing.FramePacingPolicy.SmoothTargetFramesPerSecond = defect == Defect::IgnoredTarget ? 5.0 : target;
                clock.SetFrameMilliseconds(smoke.NextFrameMilliseconds(target));
                const double realStart = real.Now;
                Engine::FramePacingWaitResult result = pacer.Apply(timing.FramePacingPolicy, candidate, clock);
                const double interval = real.Now - realStart + lateness;
                timing.StartToStartMilliseconds = frame == 0 ? 0.0 : interFrame ? interval : previousInterval;
                previousInterval = interval;
                if (frame > 0)
                    timing.CadencePreviousFrameIndex = frame - 1;
                if (defect == Defect::NoWait)
                    result = {};
                const double passedMs = defect == Defect::WaitNotPassed ? 0.0 : result.WaitMilliseconds;
                double released = interFrame ? -0.5 : 3.0 + passedMs;
                if (defect == Defect::WrongPlace)
                    released += interFrame ? 1.0 : 5.0;
                timing.Waits.push_back({ Engine::RendererFrameWaitKind::IntentionalPacing, false, 0.0 });
                Engine::RendererFrameWaitTiming wait(Engine::RendererFrameWaitKind::IntentionalPacing, result.Applied,
                    result.WaitMilliseconds, candidate, result.DeadlineMissed);
                wait.BeganMillisecondsFromFrameStart = released - passedMs;
                wait.ReleasedMillisecondsFromFrameStart = released;
                timing.Waits.push_back(wait);
                const double submitted = interFrame ? 4.0 : 4.0 + passedMs;
                timing.Lifecycle = { { Phase::FrameStart, 0.0 }, { Phase::InputSimulation, 2.0 },
                    { Phase::RenderSubmission, submitted }, { Phase::PresentEnd, submitted + 1.0 } };
                timing.Presentation.PresentSucceeded = true;
                timing.Presentation.ApplicationFrameIndex = frame;
                const auto limiter = Engine::ClassifyEffectiveLimitingSource(timing, frame ? &previous : nullptr,
                    Engine::RendererBackend::NVRHID3D12);
                timing.EffectiveLimitingSource = defect == Defect::WrongLimiter
                    ? Engine::RendererEffectiveLimitingSource::Unresolved : limiter.Source;
                timing.EffectiveLimitingSourceFrameIndex = limiter.SourceFrameIndex;
                passed = smoke.Check(timing, target, 0.0).empty() && passed;
                previous = timing;
            }
            return passed && smoke.IsComplete();
        };

        bool ok = true;
        for (const auto candidate : { Engine::SmoothFrametimeCandidate::InterFrame, Engine::SmoothFrametimeCandidate::SubmissionGate })
        {
            const std::string name = Engine::ToString(candidate);
            for (const double newTarget : { 5.0, 2.0, 10.0, 1000.0 })
                for (const double lateness : { 0.0, 40.0, 5000.0 })
                    ok = Expect(run(candidate, newTarget, lateness, Defect::None), name + " correct pacing passes at "
                        + std::to_string(newTarget) + " fps, " + std::to_string(lateness) + " ms late") && ok;
            for (const double lateness : { 0.0, 5000.0 })
            {
                ok = Expect(!run(candidate, 5.0, lateness, Defect::NoWait), name + " without a wait is rejected") && ok;
                ok = Expect(!run(candidate, 5.0, lateness, Defect::WaitNotPassed), name + " wait that did not pass is rejected") && ok;
                ok = Expect(!run(candidate, 5.0, lateness, Defect::WrongPlace), name + " wait in the wrong place is rejected") && ok;
                ok = Expect(!run(candidate, 2.0, lateness, Defect::IgnoredTarget)
                    && !run(candidate, 1000.0, lateness, Defect::IgnoredTarget), name + " ignored target change is rejected") && ok;
            }
            ok = Expect(!run(candidate, 5.0, 0.0, Defect::WrongLimiter), name + " unnamed limiter of an on-time frame is rejected") && ok;
        }
        return ok;
    }

    // Behavior: the interval that ends with the first frame after a target change is judged against the
    // new target. Failure hypothesis: the old target was used, so the longer interval of a lowered
    // target was also blamed on Present, and two sources gave none.
    bool TestFrameLimiterFollowsTheNewTargetAtOnce()
    {
        Engine::RendererFrameTiming source, cadence;
        source.FrameIndex = 1;
        source.CpuActiveMilliseconds = 27.0;
        source.FramePacingPolicy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
        source.FramePacingPolicy.SmoothTargetFramesPerSecond = 5.0;
        source.Presentation.PresentSucceeded = true;
        source.Presentation.ApplicationFrameIndex = 1;
        cadence.FrameIndex = 2;
        cadence.CadencePreviousFrameIndex = 1;
        cadence.FramePacingPolicy = source.FramePacingPolicy;
        cadence.FramePacingPolicy.SmoothTargetFramesPerSecond = 2.0;
        cadence.StartToStartMilliseconds = 500.008;
        cadence.Waits = { { Engine::RendererFrameWaitKind::IntentionalPacing, true, 466.9742 } };
        const auto lowered = Engine::ClassifyEffectiveLimitingSource(cadence, &source, Engine::RendererBackend::NVRHIVulkan);
        cadence.FramePacingPolicy.SmoothTargetFramesPerSecond = 1000.0;
        cadence.StartToStartMilliseconds = 50.0;
        cadence.Waits.clear();
        const auto raised = Engine::ClassifyEffectiveLimitingSource(cadence, &source, Engine::RendererBackend::NVRHIVulkan);
        return Expect(lowered.Source == Engine::RendererEffectiveLimitingSource::RequestedTargetCadence && lowered.SourceFrameIndex == 2,
                "a lowered target limits its first interval")
            && Expect(raised.Source == Engine::RendererEffectiveLimitingSource::VulkanFifoPresent && raised.SourceFrameIndex == 1,
                "a raised target that is missed names the present of the previous frame");
    }

    bool TestFrameLifecycleTelemetryOrderAndUnavailableStates()
    {
        Engine::RendererFrameTiming trace;
        trace.FrameIndex = 0;
        trace.Lifecycle = {
            { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0 },
            { Engine::RendererFrameLifecyclePhase::InputSample, 0.05 },
            { Engine::RendererFrameLifecyclePhase::InputSimulation, 0.1 },
            { Engine::RendererFrameLifecyclePhase::RenderSubmission, 1.0 },
            { Engine::RendererFrameLifecyclePhase::PresentBegin, 1.1 },
            { Engine::RendererFrameLifecyclePhase::PresentEnd, 1.2 },
            { Engine::RendererFrameLifecyclePhase::GpuCompletionObservation, 2.0 }
        };
        trace.InputSample = Engine::RendererInputSample { 0, 0.05, 0 };
        std::string latencyError;
        const bool latencyIntervalsPublished = Engine::RefreshRendererInputLatencyIntervals(trace, &latencyError)
            && trace.InputLatencySourceFrameIndex == 0
            && trace.InputToSimulationMilliseconds && std::abs(*trace.InputToSimulationMilliseconds - 0.05) < 0.0001
            && trace.InputToRenderSubmissionMilliseconds && std::abs(*trace.InputToRenderSubmissionMilliseconds - 0.95) < 0.0001
            && trace.InputToPresentMilliseconds && std::abs(*trace.InputToPresentMilliseconds - 1.15) < 0.0001;
        trace.Waits = {
            { Engine::RendererFrameWaitKind::IntentionalPacing, false, 0.0 },
            { Engine::RendererFrameWaitKind::MandatoryDxgiFrameLatency, true, 0.5 }
        };
        trace.HasGpuCompletionObservation = true;
        trace.LastGpuCompletionObservedFrameIndex = 0;
        const bool valid = Engine::HasValidFrameLifecycleTelemetry(trace, true, false);
        const bool vulkanWaitsRejected = !Engine::HasValidFrameLifecycleTelemetry(trace, false, true);
        trace.Waits.push_back({ Engine::RendererFrameWaitKind::MandatoryVulkanAcquire, true, 0.25 });
        trace.Waits.push_back({ Engine::RendererFrameWaitKind::MandatoryVulkanFence, true, 0.25 });
        const bool vulkanWaitsAccepted = Engine::HasValidFrameLifecycleTelemetry(trace, false, true);

        trace.Lifecycle[3].Phase = Engine::RendererFrameLifecyclePhase::PresentBegin;
        const bool outOfOrderRejected = !Engine::HasValidFrameLifecycleTelemetry(trace);
        trace.Lifecycle[3].Phase = Engine::RendererFrameLifecyclePhase::RenderSubmission;
        trace.Presentation.DisplayCadenceAvailable = true;
        const bool unavailableStateRequired = !Engine::HasValidFrameLifecycleTelemetry(trace);
        trace.Presentation.DisplayCadenceAvailable = false;
        trace.Presentation.InputLatencyAvailable = true;
        const bool inputLatencyUnavailableRequired = !Engine::HasValidFrameLifecycleTelemetry(trace);

        Engine::RendererFrameTiming sampleTrace;
        sampleTrace.FrameIndex = 42;
        sampleTrace.Lifecycle = { { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 } };
        std::string sampleError;
        const Engine::RendererInputSample exactSample { 42, 0.25, 125 };
        const bool exactSampleAccepted = Engine::ApplyRendererInputSample(sampleTrace, exactSample, &sampleError)
            && sampleTrace.InputSample && sampleTrace.InputSample->FrameIndex == 42
            && sampleTrace.Lifecycle.size() == 2
            && sampleTrace.Lifecycle.back().Phase == Engine::RendererFrameLifecyclePhase::InputSample;
        const size_t acceptedLifecycleSize = sampleTrace.Lifecycle.size();
        const bool duplicateRejectedWithoutMutation = !Engine::ApplyRendererInputSample(sampleTrace, exactSample, &sampleError)
            && sampleTrace.Lifecycle.size() == acceptedLifecycleSize
            && sampleTrace.InputSample && sampleTrace.InputSample->QpcTick == 125;
        const bool sourceOnlyPublished = Engine::RefreshRendererInputLatencyIntervals(sampleTrace, &latencyError)
            && sampleTrace.InputLatencySourceFrameIndex == 42
            && !sampleTrace.InputToSimulationMilliseconds
            && !sampleTrace.InputToRenderSubmissionMilliseconds
            && !sampleTrace.InputToPresentMilliseconds;
        sampleTrace.Lifecycle.push_back({ Engine::RendererFrameLifecyclePhase::InputSimulation, 0.5, 150 });
        const bool simulationPublished = Engine::RefreshRendererInputLatencyIntervals(sampleTrace, &latencyError)
            && sampleTrace.InputToSimulationMilliseconds && std::abs(*sampleTrace.InputToSimulationMilliseconds - 0.25) < 0.0001
            && !sampleTrace.InputToRenderSubmissionMilliseconds && !sampleTrace.InputToPresentMilliseconds;
        sampleTrace.Lifecycle.push_back({ Engine::RendererFrameLifecyclePhase::RenderSubmission, 1.0, 200 });
        const bool submissionPublished = Engine::RefreshRendererInputLatencyIntervals(sampleTrace, &latencyError)
            && sampleTrace.InputToRenderSubmissionMilliseconds
            && std::abs(*sampleTrace.InputToRenderSubmissionMilliseconds - 0.75) < 0.0001
            && !sampleTrace.InputToPresentMilliseconds;
        sampleTrace.Lifecycle.push_back({ Engine::RendererFrameLifecyclePhase::PresentEnd, 2.0, 300 });
        const bool presentPublished = Engine::RefreshRendererInputLatencyIntervals(sampleTrace, &latencyError)
            && sampleTrace.InputToPresentMilliseconds && std::abs(*sampleTrace.InputToPresentMilliseconds - 1.75) < 0.0001;
        const std::optional<double> acceptedPresentInterval = sampleTrace.InputToPresentMilliseconds;
        sampleTrace.Lifecycle.push_back({ Engine::RendererFrameLifecyclePhase::InputSimulation, 0.6, 160 });
        const bool duplicateEndpointRejectedWithoutMutation = !Engine::RefreshRendererInputLatencyIntervals(sampleTrace, &latencyError)
            && sampleTrace.InputToPresentMilliseconds == acceptedPresentInterval;

        Engine::RendererFrameTiming wrongFrameSample;
        wrongFrameSample.FrameIndex = 43;
        wrongFrameSample.Lifecycle = { { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 } };
        const bool wrongFrameRejectedWithoutMutation = !Engine::ApplyRendererInputSample(wrongFrameSample, exactSample, &sampleError)
            && !wrongFrameSample.InputSample && wrongFrameSample.Lifecycle.size() == 1;
        Engine::RendererFrameTiming missingStartSample;
        missingStartSample.FrameIndex = 42;
        const bool missingStartRejectedWithoutMutation = !Engine::ApplyRendererInputSample(missingStartSample, exactSample, &sampleError)
            && !missingStartSample.InputSample && missingStartSample.Lifecycle.empty();
        Engine::RendererFrameTiming lateSample;
        lateSample.FrameIndex = 42;
        lateSample.Lifecycle = {
            { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 },
            { Engine::RendererFrameLifecyclePhase::InputSimulation, 0.2, 120 }
        };
        const bool afterSimulationRejectedWithoutMutation = !Engine::ApplyRendererInputSample(lateSample, exactSample, &sampleError)
            && !lateSample.InputSample && lateSample.Lifecycle.size() == 2;
        Engine::RendererFrameTiming regressingSample;
        regressingSample.FrameIndex = 42;
        regressingSample.Lifecycle = {
            { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 },
            { Engine::RendererFrameLifecyclePhase::IntentionalPacingWait, 0.5, 130 }
        };
        const bool regressingOffsetRejectedWithoutMutation = !Engine::ApplyRendererInputSample(regressingSample, exactSample, &sampleError)
            && !regressingSample.InputSample && regressingSample.Lifecycle.size() == 2;
        Engine::RendererFrameTiming endpointBeforeSample;
        endpointBeforeSample.FrameIndex = 42;
        endpointBeforeSample.InputSample = exactSample;
        endpointBeforeSample.Lifecycle = {
            { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 },
            { Engine::RendererFrameLifecyclePhase::InputSample, 0.25, 125 },
            { Engine::RendererFrameLifecyclePhase::InputSimulation, 0.2, 120 }
        };
        const bool endpointBeforeSampleRejected = !Engine::RefreshRendererInputLatencyIntervals(endpointBeforeSample, &latencyError)
            && !endpointBeforeSample.InputLatencySourceFrameIndex && !endpointBeforeSample.InputToSimulationMilliseconds;

        Engine::RendererFrameTiming limiting, source;
        limiting.FrameIndex = 11;
        limiting.CadencePreviousFrameIndex = 10;
        limiting.StartToStartMilliseconds = 15.7;
        source.FrameIndex = 10;
        source.CpuActiveMilliseconds = 2.0;
        source.FramePacingPolicy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
        source.FramePacingPolicy.SmoothTargetFramesPerSecond = 180.0;
        source.Presentation.PresentSucceeded = true;
        source.Presentation.ApplicationFrameIndex = 10;
        const auto d3d12Present = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const auto vulkanPresent = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHIVulkan);
        const bool d3d12PresentLimited = d3d12Present.Source == Engine::RendererEffectiveLimitingSource::D3D12SynchronizedPresent && d3d12Present.SourceFrameIndex == 10;
        const bool vulkanPresentLimited = vulkanPresent.Source == Engine::RendererEffectiveLimitingSource::VulkanFifoPresent && vulkanPresent.SourceFrameIndex == 10;
        source.Presentation.PresentSucceeded = false;
        limiting.StartToStartMilliseconds = 5.6;
        limiting.FramePacingPolicy = source.FramePacingPolicy;
        limiting.FramePacingPolicy.Candidate = Engine::SmoothFrametimeCandidate::InterFrame;
        limiting.Waits.push_back({ Engine::RendererFrameWaitKind::IntentionalPacing, true, 1.0, Engine::SmoothFrametimeCandidate::InterFrame });
        const auto target = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool targetLimited = target.Source == Engine::RendererEffectiveLimitingSource::RequestedTargetCadence && target.SourceFrameIndex == 11;
        limiting.FramePacingPolicy.SmoothTargetFramesPerSecond = 10.0;
        limiting.StartToStartMilliseconds = 110.84;
        const auto lowRateTarget = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool lowRateTargetLimited = lowRateTarget.Source == Engine::RendererEffectiveLimitingSource::RequestedTargetCadence
            && lowRateTarget.SourceFrameIndex == 11;
        limiting.FramePacingPolicy.SmoothTargetFramesPerSecond = 180.0;
        limiting.StartToStartMilliseconds = 5.6;
        limiting.Waits.clear();
        source.FramePacingPolicy.Candidate = Engine::SmoothFrametimeCandidate::SubmissionGate;
        source.Waits = { { Engine::RendererFrameWaitKind::IntentionalPacing, true, 1.0, Engine::SmoothFrametimeCandidate::SubmissionGate } };
        const auto submissionGateTarget = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool submissionGateTargetLimited = submissionGateTarget.Source == Engine::RendererEffectiveLimitingSource::RequestedTargetCadence
            && submissionGateTarget.SourceFrameIndex == 10;
        limiting.StartToStartMilliseconds = 15.7;
        source.Waits.clear();
        source.CpuActiveMilliseconds = 15.5;
        const auto cpu = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool cpuLimited = cpu.Source == Engine::RendererEffectiveLimitingSource::CpuActiveWork && cpu.SourceFrameIndex == 10;
        source.CpuActiveMilliseconds = 2.0;
        source.GpuStatus = Engine::RendererTimingStatus::Ready;
        source.GpuMilliseconds = 16.0;
        const auto gpu = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHIVulkan);
        const bool gpuLimited = gpu.Source == Engine::RendererEffectiveLimitingSource::GpuWork && gpu.SourceFrameIndex == 10;
        limiting.StartToStartMilliseconds = 0.0;
        const auto unresolvedResult = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHIVulkan);
        const bool unresolved = unresolvedResult.Source == Engine::RendererEffectiveLimitingSource::Unresolved && !unresolvedResult.SourceFrameIndex;
        limiting.StartToStartMilliseconds = 15.7; limiting.CadencePreviousFrameIndex.reset();
        const auto firstFrame = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHIVulkan);
        const bool firstFrameUnresolved = firstFrame.Source == Engine::RendererEffectiveLimitingSource::Unresolved && !firstFrame.SourceFrameIndex;
        limiting.StartToStartMilliseconds = 7.879;
        limiting.FrameIndex = 8; limiting.CadencePreviousFrameIndex = 7; source.FrameIndex = 7;
        limiting.CpuActiveMilliseconds = 11.136; source.CpuActiveMilliseconds = 2.0;
        source.GpuStatus = Engine::RendererTimingStatus::Unavailable; source.GpuMilliseconds = 0.0;
        const auto priorWorkDoesNotBorrowCurrent = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool currentCpuDoesNotClaimPriorCadence = priorWorkDoesNotBorrowCurrent.Source != Engine::RendererEffectiveLimitingSource::CpuActiveWork;
        limiting.StartToStartMilliseconds = 5.6;
        limiting.FramePacingPolicy.Candidate = Engine::SmoothFrametimeCandidate::InterFrame;
        limiting.Waits = { { Engine::RendererFrameWaitKind::IntentionalPacing, true, 1.0, Engine::SmoothFrametimeCandidate::InterFrame } };
        source.CpuActiveMilliseconds = 5.6;
        const auto conflictingCandidates = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool conflictUnresolved = conflictingCandidates.Source == Engine::RendererEffectiveLimitingSource::Unresolved && !conflictingCandidates.SourceFrameIndex;
        source.Presentation.PresentSucceeded = true; source.Presentation.ApplicationFrameIndex = 999;
        source.CpuActiveMilliseconds = 0.0; limiting.Waits.clear(); limiting.StartToStartMilliseconds = 15.7;
        const auto mismatchedPresent = Engine::ClassifyEffectiveLimitingSource(limiting, &source, Engine::RendererBackend::NVRHID3D12);
        const bool mismatchedPresentRejected = mismatchedPresent.Source == Engine::RendererEffectiveLimitingSource::Unresolved;

        return Expect(latencyIntervalsPublished && valid && vulkanWaitsRejected && vulkanWaitsAccepted && outOfOrderRejected && unavailableStateRequired && inputLatencyUnavailableRequired
                && exactSampleAccepted && duplicateRejectedWithoutMutation && wrongFrameRejectedWithoutMutation
                && missingStartRejectedWithoutMutation && afterSimulationRejectedWithoutMutation && regressingOffsetRejectedWithoutMutation
                && sourceOnlyPublished && simulationPublished && submissionPublished && presentPublished
                && duplicateEndpointRejectedWithoutMutation && endpointBeforeSampleRejected
                && d3d12PresentLimited && vulkanPresentLimited && targetLimited && lowRateTargetLimited && submissionGateTargetLimited
                && cpuLimited && gpuLimited && unresolved && firstFrameUnresolved
                && currentCpuDoesNotClaimPriorCadence && conflictUnresolved && mismatchedPresentRejected,
            "frame lifecycle telemetry preserves phase order, no-delay intent, and truthful unavailable feedback states");
    }

    bool TestRendererGpuTimingPublicationPreservesExactFrameAndStatuses()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        const auto scope = [](u64 frame, std::string label, u64 submission,
            QueryResultStatus status, u64 start, u64 end)
        {
            RenderGraph::RawTimestampScope value;
            value.FrameIndex = frame;
            value.PassLabel = std::move(label);
            value.Token = { 41, submission };
            value.EffectiveQueue = QueueType::Graphics;
            value.Start = { status, start, 7 };
            value.End = { status, end, 7 };
            value.PeriodNanoseconds = 2.0;
            return value;
        };

        std::vector<RenderGraph::RawTimestampScope> ready {
            scope(19, "Clear", 1, QueryResultStatus::Ready, 100, 120),
            scope(19, "Raster", 2, QueryResultStatus::Ready, 150, 350),
            scope(19, "Output", 3, QueryResultStatus::Ready, 400, 450)
        };
        RendererGpuTimingPublication publication;
        std::string error;
        const bool converted = BuildRendererGpuTimingPublication(ready, publication, &error);
        RendererFrameTiming retained;
        retained.FrameIndex = 19;
        retained.Passes.push_back({ "CPU frame", 1.0 });
        const bool applied = converted && ApplyRendererGpuTimingPublication(retained, publication, &error);
        RendererFrameTiming wrongFrame;
        wrongFrame.FrameIndex = 20;
        const bool mismatchRejected = !ApplyRendererGpuTimingPublication(wrongFrame, publication, &error);

        RendererFrameTiming delayedSource;
        delayedSource.FrameIndex = 30;
        delayedSource.CpuActiveMilliseconds = 1.0;
        delayedSource.GpuStatus = RendererTimingStatus::Pending;
        delayedSource.FramePacingPolicy.EffectiveMode = FramePacingMode::SmoothFrametime;
        delayedSource.FramePacingPolicy.SmoothTargetFramesPerSecond = 120.0;
        RendererFrameTiming dependentCadence;
        dependentCadence.FrameIndex = 31;
        dependentCadence.CadencePreviousFrameIndex = 30;
        dependentCadence.StartToStartMilliseconds = 8.0;
        const auto beforeDelayedGpu = ClassifyEffectiveLimitingSource(dependentCadence, &delayedSource, RendererBackend::NVRHID3D12);
        RendererGpuTimingPublication delayedPublication;
        delayedPublication.FrameIndex = 30;
        delayedPublication.Status = RendererTimingStatus::Ready;
        delayedPublication.GpuMilliseconds = 8.0;
        delayedPublication.Passes.push_back({ "Delayed GPU frame", 0.0, 8.0, RendererTimingStatus::Ready });
        const bool delayedApplied = ApplyRendererGpuTimingPublication(delayedSource, delayedPublication, &error);
        const auto afterDelayedGpu = ClassifyEffectiveLimitingSource(dependentCadence, &delayedSource, RendererBackend::NVRHID3D12);
        const bool delayedGpuReclassifiedDependentCadence = beforeDelayedGpu.Source == RendererEffectiveLimitingSource::Unresolved
            && delayedApplied && afterDelayedGpu.Source == RendererEffectiveLimitingSource::GpuWork
            && afterDelayedGpu.SourceFrameIndex == 30;

        std::vector<RenderGraph::RawTimestampScope> disjoint = ready;
        disjoint[1].Start.Status = QueryResultStatus::Disjoint;
        disjoint[1].End.Status = QueryResultStatus::Disjoint;
        RendererGpuTimingPublication disjointPublication;
        const bool disjointPreserved = BuildRendererGpuTimingPublication(disjoint, disjointPublication)
            && disjointPublication.Status == RendererTimingStatus::Disjoint
            && disjointPublication.Passes[1].GpuStatus == RendererTimingStatus::Disjoint;

        std::vector<RenderGraph::RawTimestampScope> pending = ready;
        pending[2].Start.Status = QueryResultStatus::Pending;
        pending[2].End.Status = QueryResultStatus::Pending;
        RendererGpuTimingPublication pendingPublication;
        const bool pendingPreserved = BuildRendererGpuTimingPublication(pending, pendingPublication)
            && pendingPublication.Status == RendererTimingStatus::Pending;

        std::vector<RenderGraph::RawTimestampScope> unavailable = ready;
        unavailable[0].Start.Status = QueryResultStatus::Unavailable;
        unavailable[0].End.Status = QueryResultStatus::Unavailable;
        RendererGpuTimingPublication unavailablePublication;
        const bool unavailablePreserved = BuildRendererGpuTimingPublication(unavailable, unavailablePublication)
            && unavailablePublication.Status == RendererTimingStatus::Unavailable;

        std::vector<RenderGraph::RawTimestampScope> wrongQueue = ready;
        wrongQueue[1].EffectiveQueue = QueueType::Compute;
        RendererGpuTimingPublication rejected;
        const bool crossClockRejected = !BuildRendererGpuTimingPublication(wrongQueue, rejected);
        std::vector<RenderGraph::RawTimestampScope> wrongGeneration = ready;
        wrongGeneration[1].End.Generation = 8;
        const bool generationRejected = !BuildRendererGpuTimingPublication(wrongGeneration, rejected);

        return Expect(applied && publication.FrameIndex == 19
                && publication.Status == RendererTimingStatus::Ready
                && publication.Passes.size() == 3
                && std::abs(publication.Passes[1].GpuMilliseconds - 0.0004) < 0.0000001
                && std::abs(publication.GpuMilliseconds - 0.0007) < 0.0000001
                && retained.FrameIndex == 19 && retained.GpuStatus == RendererTimingStatus::Ready
                && retained.Passes.size() == 4 && retained.Passes.back().Name == "Output",
                "GPU timing converts named passes and the first-start-to-last-end interval without summing")
            && Expect(mismatchRejected && crossClockRejected && generationRejected,
                "GPU timing rejects mismatched retained frames, clocks, and generations")
            && Expect(delayedGpuReclassifiedDependentCadence,
                "delayed exact GPU work reclassifies only its dependent next-frame cadence")
            && Expect(disjointPreserved && pendingPreserved && unavailablePreserved,
                "GPU timing preserves explicit disjoint, pending, and unavailable states");
    }

    bool TestFramePacingBenchmarkRetentionStatisticsAndStableExport()
    {
        Engine::FramePacingBenchmarkCapture capture(1000);
        Engine::FramePacingBenchmarkCondition condition;
        condition.RunId = "run-test-42";
        condition.ProcessId = 42;
        condition.ExecutablePath = "C:/test/Editor.exe";
        condition.QpcFrequency = 10000000;
        condition.Backend = "test";
        condition.Adapter = "adapter\"quoted\tvalue";
        condition.TargetFramesPerSecond = 120.0;
        condition.Policy.EffectiveMode = Engine::FramePacingMode::SmoothFrametime;
        condition.Policy.SmoothTargetFramesPerSecond = 120.0;
        condition.RequestedPresentationPolicy = "Synchronized";
        condition.PresentationCapability = "allow-tearing-supported";
        condition.PresentationMode = "D3D12FlipSynchronized";
        condition.PresentationFallback = "none";
        condition.PresentationGeneration = 1;
        condition.SyncMode = "interval-1";
        condition.VrrMode = "unavailable";
        condition.TearingMode = "disabled";
        capture.Begin(condition);
        for (Engine::u64 index = 0; index <= 1000; ++index)
        {
            Engine::RendererFrameTiming timing;
            timing.FrameIndex = index;
            timing.StartToStartMilliseconds = index == 1000 ? 10000.0 : (index == 999 ? 100.0 : 10.0);
            timing.CpuMilliseconds = 4.0;
            timing.CpuActiveMilliseconds = index <= 500 ? 1.0 : (index <= 950 ? 2.0 : 3.0);
            timing.IntentionalPacingMilliseconds = index <= 500 ? 0.0 : (index <= 950 ? 1.0 : 2.0);
            timing.FramePacingPolicy = condition.Policy;
            if (index == 997)
                timing.FramePacingPolicy.SmoothTargetFramesPerSecond = 0.0;
            timing.Lifecycle = {
                { Engine::RendererFrameLifecyclePhase::FrameStart, 0.0, 100 },
                { Engine::RendererFrameLifecyclePhase::InputSample, 0.125, 112 },
                { Engine::RendererFrameLifecyclePhase::InputSimulation, 0.25, 125 },
                { Engine::RendererFrameLifecyclePhase::RenderSubmission, 1.5, 250 },
                { Engine::RendererFrameLifecyclePhase::PresentBegin, 2.0, 300 },
                { Engine::RendererFrameLifecyclePhase::PresentEnd, 2.5, 350 }
            };
            timing.InputSample = Engine::RendererInputSample { index, 0.125, 112 };
            if (index == 1000)
            {
                timing.InputEvents.push_back({ Engine::RendererInputEventKind::KeyReleased, 'W', false, 0.1 });
                timing.InputEvents.push_back({ Engine::RendererInputEventKind::MouseMoved, 0, false, 0.15 });
                timing.InputEvents.push_back({ Engine::RendererInputEventKind::MouseButtonReleased, 1, false, 0.2 });
            }
            const bool inputIntervalsApplied = Engine::RefreshRendererInputLatencyIntervals(timing);
            if (!inputIntervalsApplied)
                return Expect(false, "benchmark fixture publishes same-frame input stage intervals");
            timing.Waits = { { Engine::RendererFrameWaitKind::MandatoryDxgiFrameLatency, true, 3.5 } };
            if (index == 1000)
            {
                timing.Waits.push_back({ Engine::RendererFrameWaitKind::IntentionalPacing, true, 2.0, Engine::SmoothFrametimeCandidate::InterFrame, true, 10.0, 12.0 });
                auto& telemetry = timing.Waits.back().DeadlineWaitTelemetry;
                telemetry.Primitive = Engine::Platform::DeadlineWaitPrimitive::WindowsHighResolutionWaitableTimer;
                telemetry.TimerWaitMilliseconds = 1.5;
                telemetry.ActiveTailBudgetMilliseconds = 0.5;
                telemetry.ActiveTailMilliseconds = 0.5;
                telemetry.CpuTimeMilliseconds = 0.5;
                telemetry.WallTimeMilliseconds = 2.0;
            }
            timing.HasGpuCompletionObservation = index > 1;
            timing.LastGpuCompletionObservedFrameIndex = index > 1 ? index - 2 : 0;
            capture.Record(timing);
        }
        const auto gpuPublication = [](Engine::u64 frame, Engine::RendererTimingStatus status, double milliseconds)
        {
            Engine::RendererGpuTimingPublication publication;
            publication.FrameIndex = frame;
            publication.Status = status;
            publication.GpuMilliseconds = milliseconds;
            publication.Passes.push_back({ "Raster", 0.0, status == Engine::RendererTimingStatus::Ready ? milliseconds : 0.0, status });
            return publication;
        };
        const bool readyApplied = capture.AmendGpuTiming(gpuPublication(999, Engine::RendererTimingStatus::Ready, 4.0));
        const bool disjointApplied = capture.AmendGpuTiming(gpuPublication(998, Engine::RendererTimingStatus::Disjoint, 0.0));
        const bool nonpositiveTargetApplied = capture.AmendGpuTiming(gpuPublication(997, Engine::RendererTimingStatus::Ready, 3.0));
        const bool pendingApplied = capture.AmendGpuTiming(gpuPublication(996, Engine::RendererTimingStatus::Pending, 0.0));
        const bool unavailableApplied = capture.AmendGpuTiming(gpuPublication(995, Engine::RendererTimingStatus::Unavailable, 0.0));
        const bool sourceAmended = capture.AmendEffectiveLimitingSource(1000, Engine::RendererEffectiveLimitingSource::GpuWork, 999);
        const bool sourceEvictedRejected = !capture.AmendEffectiveLimitingSource(0, Engine::RendererEffectiveLimitingSource::GpuWork, 0);
        const bool evictedRejected = !capture.AmendGpuTiming(gpuPublication(0, Engine::RendererTimingStatus::Ready, 1.0));
        const bool mismatchedRejected = !capture.AmendGpuTiming(gpuPublication(1002, Engine::RendererTimingStatus::Ready, 1.0));
        const auto snapshot = capture.GetSnapshot();
        const std::filesystem::path path = TestFilePath("frame-pacing-benchmark");
        std::string error;
        const bool wrote = snapshot && Engine::FramePacingBenchmarkCapture::WriteArtifacts(*snapshot, path, error);
        std::string csv, json;
        if (wrote)
        {
            std::ifstream csvFile(path / "frame-pacing-benchmark.csv");
            std::ifstream jsonFile(path / "frame-pacing-benchmark.json");
            csv.assign(std::istreambuf_iterator<char>(csvFile), {});
            json.assign(std::istreambuf_iterator<char>(jsonFile), {});
        }
        std::filesystem::remove_all(path);
        bool continuous = snapshot && snapshot->Frames.size() == 1000;
        for (size_t index = 0; continuous && index < snapshot->Frames.size(); ++index)
            continuous = snapshot->Frames[index].FrameIndex == index + 1;
        const auto findFrame = [&](Engine::u64 frame) -> const Engine::RendererFrameTiming*
        {
            if (!snapshot) return nullptr;
            const auto found = std::find_if(snapshot->Frames.begin(), snapshot->Frames.end(), [&](const Engine::RendererFrameTiming& timing)
                { return timing.FrameIndex == frame; });
            return found == snapshot->Frames.end() ? nullptr : &*found;
        };
        const Engine::RendererFrameTiming* readyFrame = findFrame(999);
        const Engine::RendererFrameTiming* disjointFrame = findFrame(998);
        const Engine::RendererFrameTiming* nonpositiveTargetFrame = findFrame(997);
        const Engine::RendererFrameTiming* pendingFrame = findFrame(996);
        const Engine::RendererFrameTiming* unavailableFrame = findFrame(995);
        bool invalidSampleCountRejected = false;
        try { (void)Engine::ResolveFramePacingBenchmarkSampleCount("1"); }
        catch (const std::invalid_argument&) { invalidSampleCountRejected = true; }
        const bool sampleCountParsing = Engine::ResolveFramePacingBenchmarkSampleCount("") == Engine::kDefaultFramePacingBenchmarkSampleCount
            && Engine::ResolveFramePacingBenchmarkSampleCount("12000") == 12000 && invalidSampleCountRejected;
        return Expect(sampleCountParsing && continuous && readyApplied && disjointApplied && nonpositiveTargetApplied && pendingApplied && unavailableApplied
                && sourceAmended && sourceEvictedRejected && evictedRejected && mismatchedRejected && snapshot->Frames.back().StartToStartMilliseconds == 10000.0
                && snapshot->Summary.SampleCount == 1000 && snapshot->Summary.StartToStartP99Milliseconds == 10.0
                && snapshot->Summary.CpuActiveP50Milliseconds == 1.0 && snapshot->Summary.CpuActiveP95Milliseconds == 2.0
                && snapshot->Summary.CpuActiveP99Milliseconds == 3.0 && snapshot->Summary.IntentionalWaitP50Milliseconds == 0.0
                && snapshot->Summary.IntentionalWaitP95Milliseconds == 1.0 && snapshot->Summary.IntentionalWaitP99Milliseconds == 2.0
                && std::abs(snapshot->Summary.OnePercentLowFramesPerSecond - 100.0) < 0.0001
                && std::abs(snapshot->Summary.PointOnePercentLowFramesPerSecond - 10.0) < 0.0001
                && snapshot->Summary.DeadlineMissCount == 1 && snapshot->Summary.DeadlineOvershootP99Milliseconds == 2.0
                && snapshot->Frames.back().EffectiveLimitingSource == Engine::RendererEffectiveLimitingSource::GpuWork
                && snapshot->Frames.back().EffectiveLimitingSourceFrameIndex == 999,
                "frame pacing benchmark retains continuous raw spikes and aggregates deterministic cadence, work, wait, low, and deadline statistics")
            && Expect(readyFrame && readyFrame->GpuStatus == Engine::RendererTimingStatus::Ready
                    && std::abs(readyFrame->GpuMilliseconds - 4.0) < 0.0001
                    && readyFrame->GpuHeadroomMilliseconds
                    && std::abs(*readyFrame->GpuHeadroomMilliseconds - (1000.0 / 120.0 - 4.0)) < 0.0001
                    && disjointFrame && disjointFrame->GpuStatus == Engine::RendererTimingStatus::Disjoint && !disjointFrame->GpuHeadroomMilliseconds
                    && nonpositiveTargetFrame && nonpositiveTargetFrame->GpuStatus == Engine::RendererTimingStatus::Ready && !nonpositiveTargetFrame->GpuHeadroomMilliseconds
                    && pendingFrame && pendingFrame->GpuStatus == Engine::RendererTimingStatus::Pending && !pendingFrame->GpuHeadroomMilliseconds
                    && unavailableFrame && unavailableFrame->GpuStatus == Engine::RendererTimingStatus::Unavailable && !unavailableFrame->GpuHeadroomMilliseconds,
                "benchmark GPU amendment derives exact-frame target headroom and preserves unavailable status and target cases")
            && Expect(wrote && csv.find("\"adapter\"\"quoted\tvalue\"") != std::string::npos
                && csv.find("cadencePreviousFrame,limitingSource,limitingSourceFrame,inputLatencySourceFrame,inputToSimulationMs,inputToSubmitMs,inputToPresentMs,inputEventsJson") != std::string::npos
                && csv.find("gpuTimingStatus,gpuDurationMs,gpuHeadroom") != std::string::npos
                && csv.find("{\"\"phase\"\":\"\"InputSample\"\",\"\"ms\"\":0.125,\"\"qpc\"\":112}") != std::string::npos
                && csv.find("{\"\"phase\"\":\"\"PresentEnd\"\",\"\"ms\"\":2.5,\"\"qpc\"\":350}") != std::string::npos
                && csv.find("{\"\"kind\"\":\"\"MandatoryDxgiFrameLatency\"\",\"\"applied\"\":true,\"\"ms\"\":3.5") != std::string::npos
                && json.find("adapter\\\"quoted\\tvalue") != std::string::npos
                && json.find("\"requestedPresentationPolicy\":\"Synchronized\",\"presentationCapability\":\"allow-tearing-supported\",\"presentationMode\":\"D3D12FlipSynchronized\",\"presentationFallback\":\"none\",\"presentationGeneration\":1,\"sync\":\"interval-1\",\"vrr\":\"unavailable\",\"tearing\":\"disabled\"") != std::string::npos
                && json.find("\"runId\":\"run-test-42\",\"processId\":42,\"executablePath\":\"C:/test/Editor.exe\",\"qpcFrequency\":10000000") != std::string::npos
                && json.find("\"phase\":\"InputSample\",\"ms\":0.125,\"qpc\":112") != std::string::npos
                && json.find("\"phase\":\"PresentEnd\",\"ms\":2.5,\"qpc\":350") != std::string::npos
                && json.find("\"kind\":\"MandatoryDxgiFrameLatency\",\"applied\":true,\"ms\":3.5") != std::string::npos
                && json.find("\"deadlineWait\":{\"primitive\":\"WindowsHighResolutionWaitableTimer\",\"fellBack\":false,\"fallbackReason\":\"None\",\"timerWaitMs\":1.5,\"portableWaitMs\":0,\"activeTailBudgetMs\":0.5,\"activeTailMs\":0.5,\"processCpuTimeMs\":0.5,\"wallTimeMs\":2}") != std::string::npos
                && json.find("\"gpuCompletionFrame\":998") != std::string::npos
                && json.find("\"schema\":8") != std::string::npos
                && json.find("\"limitingSource\":\"GpuWork\",\"limitingSourceFrame\":999") != std::string::npos
                && json.find("\"inputLatencySourceFrame\":1000,\"inputToSimulationMs\":0.125000,\"inputToSubmitMs\":1.375000,\"inputToPresentMs\":2.375000") != std::string::npos
                && json.find("\"inputEvents\":[{\"kind\":\"KeyReleased\",\"code\":87,\"repeat\":false,\"ms\":0.1},{\"kind\":\"MouseMoved\",\"code\":0,\"repeat\":false,\"ms\":0.15},{\"kind\":\"MouseButtonReleased\",\"code\":1,\"repeat\":false,\"ms\":0.2}]") != std::string::npos
                && json.find("\"gpuTimingStatus\":\"Ready\",\"gpuDurationMs\":4.000000,\"gpuHeadroom\":4.333333") != std::string::npos
                && json.find("\"gpuTimingStatus\":\"Disjoint\",\"gpuDurationMs\":\"unavailable\",\"gpuHeadroom\":\"unavailable\"") != std::string::npos,
                "frame pacing benchmark exports stable schema-8 CSV/JSON engine-owned presentation, input-event, and exact-frame timing records");
    }

    bool TestFramePacingAttachmentReadinessAndReleaseValidation()
    {
        const std::filesystem::path path = TestFilePath("frame-pacing-attachment");
        Engine::FramePacingBenchmarkAttachmentReadiness readiness;
        readiness.RunId = "run-attachment-7";
        readiness.ProcessId = 77;
        readiness.ExecutablePath = "C:/test/Editor.exe";
        readiness.QpcFrequency = 10000000;
        readiness.QpcTick = 1234567;
        readiness.BenchmarkArtifactPath = "C:/test/output";
        readiness.Condition.Backend = "NVRHI D3D12";
        readiness.Condition.TargetFramesPerSecond = 120.0;
        readiness.Condition.Policy.Candidate = Engine::SmoothFrametimeCandidate::SubmissionGate;
        readiness.Condition.RequestedPresentationPolicy = "Synchronized";
        readiness.Condition.PresentationCapability = "allow-tearing-supported";
        readiness.Condition.PresentationMode = "D3D12FlipSynchronized";
        readiness.Condition.PresentationFallback = "none";
        readiness.Condition.PresentationGeneration = 1;
        readiness.Condition.SyncMode = "interval-1";
        readiness.Condition.VrrMode = "unavailable";
        readiness.Condition.TearingMode = "disabled";
        std::string error;
        const bool wrote = Engine::FramePacingBenchmarkCapture::WriteAttachmentReadiness(readiness, path / "ready.json", error);
        const std::string ready = wrote ? [&] { std::ifstream input(path / "ready.json"); return std::string(std::istreambuf_iterator<char>(input), {}); }() : std::string();
        // In the working folder, which two runs may share.
        const std::filesystem::path noParentPath = Spiral::Tests::PrivateTempFolder::Name() + "-ready.json";
        const bool wroteWithoutParent = Engine::FramePacingBenchmarkCapture::WriteAttachmentReadiness(readiness, noParentPath, error);
        const bool valid = Engine::FramePacingBenchmarkCapture::IsValidAttachmentRelease(readiness, "schema=1\nrunId=run-attachment-7\npid=77\n", error);
        const bool staleRejected = !Engine::FramePacingBenchmarkCapture::IsValidAttachmentRelease(readiness, "schema=1\nrunId=old-run\npid=77\n", error);
        const bool wrongPidRejected = !Engine::FramePacingBenchmarkCapture::IsValidAttachmentRelease(readiness, "schema=1\nrunId=run-attachment-7\npid=78\n", error);
        std::filesystem::remove_all(path);
        std::filesystem::remove(noParentPath);
        return Expect(wrote && wroteWithoutParent && ready.find("\"schema\":1,\n  \"runId\":\"run-attachment-7\"") != std::string::npos
                && ready.find("\"processId\":77") != std::string::npos && ready.find("\"qpcFrequency\":10000000") != std::string::npos
                && ready.find("\"candidate\":\"SubmissionGate\"") != std::string::npos
                && ready.find("\"requestedPresentationPolicy\":\"Synchronized\"") != std::string::npos
                && ready.find("\"presentationMode\":\"D3D12FlipSynchronized\"") != std::string::npos,
                "frame pacing attachment readiness exports ordered run, process, QPC, artifact, and condition identity")
            && Expect(valid && staleRejected && wrongPidRejected,
                "frame pacing attachment release accepts only the exact published run and process identity");
    }

    bool MatricesNear(const Engine::Math::Mat4& left, const Engine::Math::Mat4& right, float tolerance = 0.001f)
    {
        for (size_t index = 0; index < std::size(left.Values); ++index)
        {
            if (std::abs(left.Values[index] - right.Values[index]) > tolerance)
                return false;
        }
        return true;
    }

    bool TestJobSystemContainsWorkerExceptions()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Initialize(1);

        std::atomic<bool> followingJobRan = false;
        jobs.Submit([]() { throw std::runtime_error("expected test exception"); }, "throwing test job");
        jobs.Submit([&]() { followingJobRan = true; }, "following test job");
        jobs.WaitIdle();
        jobs.Shutdown();

        return Expect(followingJobRan, "a worker remains usable after a job throws");
    }

    bool TestJobSystemInlineFallbackIsReentrant()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();

        bool fallbackRan = false;
        jobs.Submit([&]() { fallbackRan = !jobs.IsRunning(); }, "inline fallback test");
        return Expect(fallbackRan, "inline fallback work can query the job system without deadlocking");
    }

    bool TestJobSystemStealsNestedWorkerJobs()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(2);

        constexpr int childCount = 32;
        std::atomic<int> completedChildren = 0;
        std::atomic<bool> timedOut = false;
        jobs.Submit([&]()
        {
            for (int index = 0; index < childCount; ++index)
            {
                jobs.Submit([&]() { ++completedChildren; }, "stealable child");
            }

            const auto deadline = std::chrono::steady_clock::now() + SpiralTests::kHangGuard;
            while (completedChildren.load() != childCount && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            timedOut = completedChildren.load() != childCount;
        }, "nested producer");
        jobs.WaitIdle();

        const Engine::JobSystemStatistics statistics = jobs.GetStatistics();
        jobs.Shutdown();
        return Expect(!timedOut, "another worker steals nested jobs while their producer is occupied")
            && Expect(completedChildren == childCount, "all stolen nested jobs complete")
            && Expect(statistics.StolenJobs > 0, "work stealing is observable in job-system statistics")
            && Expect(statistics.SubmittedJobs == statistics.CompletedJobs, "submitted and completed job counts agree");
    }

    bool TestWorkerWaitAndNestedGraphAreSafe()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(1);

        std::atomic<bool> waitRejected = false;
        std::atomic<bool> shutdownRejected = false;
        std::atomic<bool> nestedGraphCompleted = false;
        jobs.Submit([&]()
        {
            try
            {
                jobs.WaitIdle();
            }
            catch (const std::logic_error&)
            {
                waitRejected = true;
            }
            try
            {
                jobs.Shutdown();
            }
            catch (const std::logic_error&)
            {
                shutdownRejected = true;
            }

            Engine::FrameTaskGraph nestedGraph;
            Engine::FrameTaskDescription nestedTask;
            nestedTask.Name = "Nested";
            nestedTask.Execute = [&]() { nestedGraphCompleted = true; };
            nestedGraph.AddTask(std::move(nestedTask));
            const Engine::FrameTaskGraphResult nestedResult = nestedGraph.Execute(jobs);
            if (!nestedResult.Succeeded())
                nestedGraphCompleted = false;
        }, "worker wait and nested graph");
        jobs.WaitIdle();
        jobs.Shutdown();

        return Expect(waitRejected, "worker-side global WaitIdle fails clearly instead of deadlocking")
            && Expect(shutdownRejected, "worker-side shutdown fails clearly instead of joining itself")
            && Expect(nestedGraphCompleted, "a nested graph falls back to execution on its current worker");
    }

    bool TestFrameTaskGraphPublishesDeterministically()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(2);

        Engine::FramePublication<std::vector<int>> publication;
        Engine::FrameTaskGraph graph;
        std::vector<int> executionOrder;
        std::vector<Engine::FrameTaskProfileEvent> profileEvents;
        const std::thread::id callerThread = std::this_thread::get_id();

        Engine::FrameTaskDescription producer;
        producer.Name = "Producer";
        producer.Execute = [&]()
        {
            executionOrder.push_back(1);
            publication.Stage({ 4, 8, 15, 16, 23, 42 });
        };
        producer.Publication = publication.GetState();
        const Engine::FrameTaskId producerId = graph.AddTask(std::move(producer));

        Engine::FrameTaskDescription consumer;
        consumer.Name = "Consumer";
        consumer.Dependencies = { producerId };
        consumer.Execute = [&]()
        {
            const std::shared_ptr<const std::vector<int>> values = publication.Read();
            if (!values || values->size() != 6 || values->back() != 42)
                throw std::runtime_error("consumer did not receive the immutable publication");
            executionOrder.push_back(2);
        };
        graph.AddTask(std::move(consumer));

        Engine::FrameTaskExecutionOptions options;
        options.Mode = Engine::FrameTaskExecutionMode::DeterministicSingleThread;
        options.FrameIndex = 77;
        options.ProfileHook = [&](const Engine::FrameTaskProfileEvent& event) { profileEvents.push_back(event); };
        const Engine::FrameTaskGraphResult result = graph.Execute(jobs, options);
        jobs.Shutdown();

        const bool profileEventsValid = profileEvents.size() == 4
            && std::all_of(profileEvents.begin(), profileEvents.end(), [&](const Engine::FrameTaskProfileEvent& event)
            {
                return event.FrameIndex == 77
                    && event.Thread == callerThread
                    && event.WorkerIndex == Engine::kInvalidJobWorkerIndex;
            });
        return Expect(result.Succeeded(), "the deterministic frame task graph succeeds")
            && Expect(executionOrder == std::vector<int>({ 1, 2 }), "deterministic mode follows stable dependency order")
            && Expect(profileEventsValid, "begin/end profile events retain frame and caller-thread identity");
    }

    bool TestFrameTaskGraphPropagatesFailure()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(2);

        Engine::FramePublication<int> failedPublication;
        Engine::FrameTaskGraph graph;
        bool dependentRan = false;
        bool independentRan = false;

        Engine::FrameTaskDescription failing;
        failing.Name = "Failing producer";
        failing.Execute = [&]()
        {
            failedPublication.Stage(9);
            throw std::runtime_error("expected graph failure");
        };
        failing.Publication = failedPublication.GetState();
        const Engine::FrameTaskId failingId = graph.AddTask(std::move(failing));

        Engine::FrameTaskDescription dependent;
        dependent.Name = "Dependent";
        dependent.Dependencies = { failingId };
        dependent.Execute = [&]() { dependentRan = true; };
        const Engine::FrameTaskId dependentId = graph.AddTask(std::move(dependent));

        Engine::FrameTaskDescription independent;
        independent.Name = "Independent";
        independent.Execute = [&]() { independentRan = true; };
        const Engine::FrameTaskId independentId = graph.AddTask(std::move(independent));

        const Engine::FrameTaskGraphResult result = graph.Execute(jobs);
        jobs.Shutdown();
        return Expect(!result.Succeeded(), "a task failure fails the graph result")
            && Expect(result.TaskStatuses[failingId] == Engine::FrameTaskStatus::Failed, "the throwing task retains failed status")
            && Expect(result.TaskErrors[failingId] == "expected graph failure", "the throwing task retains its diagnostic")
            && Expect(result.TaskStatuses[dependentId] == Engine::FrameTaskStatus::Skipped && !dependentRan,
                "a failed dependency skips its dependent")
            && Expect(result.TaskStatuses[independentId] == Engine::FrameTaskStatus::Succeeded && independentRan,
                "an independent branch still completes")
            && Expect(!failedPublication.Read(), "failed work never reaches its publication callback");
    }

    bool TestFrameTaskGraphSchedulesFanInAndFanOut()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(2);

        Engine::FrameTaskGraph graph;
        std::atomic<bool> firstRootComplete = false;
        std::atomic<bool> secondRootComplete = false;
        std::atomic<bool> branchComplete = false;
        bool joined = false;
        std::vector<Engine::FrameTaskProfileEvent> profileEvents;

        Engine::FrameTaskDescription firstRoot;
        firstRoot.Name = "First root";
        firstRoot.Execute = [&]() { firstRootComplete = true; };
        const Engine::FrameTaskId firstRootId = graph.AddTask(std::move(firstRoot));

        Engine::FrameTaskDescription secondRoot;
        secondRoot.Name = "Second root";
        secondRoot.Execute = [&]() { secondRootComplete = true; };
        const Engine::FrameTaskId secondRootId = graph.AddTask(std::move(secondRoot));

        Engine::FrameTaskDescription branch;
        branch.Name = "Branch";
        branch.Dependencies = { firstRootId };
        branch.Execute = [&]()
        {
            if (!firstRootComplete)
                throw std::runtime_error("branch ran before its root");
            branchComplete = true;
        };
        const Engine::FrameTaskId branchId = graph.AddTask(std::move(branch));

        Engine::FrameTaskDescription join;
        join.Name = "Join";
        join.Dependencies = { branchId, secondRootId };
        join.Execute = [&]()
        {
            if (!branchComplete || !secondRootComplete)
                throw std::runtime_error("join ran before all dependencies");
            joined = true;
        };
        graph.AddTask(std::move(join));

        Engine::FrameTaskExecutionOptions options;
        options.ProfileHook = [&](const Engine::FrameTaskProfileEvent& event) { profileEvents.push_back(event); };
        const Engine::FrameTaskGraphResult result = graph.Execute(jobs, options);
        jobs.Shutdown();

        const bool workerIdentityObserved = std::any_of(profileEvents.begin(), profileEvents.end(), [](const Engine::FrameTaskProfileEvent& event)
        {
            return event.Phase == Engine::FrameTaskProfilePhase::End
                && event.WorkerIndex != Engine::kInvalidJobWorkerIndex;
        });
        return Expect(result.Succeeded() && joined, "fan-out branches join only after all declared dependencies")
            && Expect(workerIdentityObserved, "parallel task profile events identify their worker");
    }

    bool TestFrameTaskGraphCompletionNotificationLifetime()
    {
        Engine::JobSystem& jobs = Engine::JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(1);

        constexpr int iterationCount = 4096;
        bool allIterationsSucceeded = true;
        for (int iteration = 0; iteration < iterationCount && allIterationsSucceeded; ++iteration)
        {
            std::atomic<int> gate = 0;
            Engine::FrameTaskGraph graph;

            Engine::FrameTaskDescription worker;
            worker.Name = "Completion lifetime worker";
            worker.Execute = [&]()
            {
                gate.store(1, std::memory_order_release);
                while (gate.load(std::memory_order_acquire) != 2)
                    std::this_thread::yield();
            };
            graph.AddTask(std::move(worker));

            Engine::FrameTaskDescription caller;
            caller.Name = "Completion lifetime caller";
            caller.Lane = Engine::FrameTaskLane::CallingThread;
            caller.Execute = [&]()
            {
                while (gate.load(std::memory_order_acquire) != 1)
                    std::this_thread::yield();
                gate.store(2, std::memory_order_release);
            };
            graph.AddTask(std::move(caller));

            allIterationsSucceeded = graph.Execute(jobs).Succeeded();
        }

        // Execute returns when the tasks are finished; the worker accounts for its job after that.
        jobs.WaitIdle();
        const Engine::JobSystemStatistics statistics = jobs.GetStatistics();
        jobs.Shutdown();
        return Expect(allIterationsSucceeded,
                "caller and worker completion races retain valid graph-local wait state")
            && Expect(statistics.SubmittedJobs == static_cast<Engine::u64>(iterationCount)
                    && statistics.CompletedJobs == statistics.SubmittedJobs,
                "every completion-race worker remains reusable and reaches terminal accounting");
    }

    bool TestFrameTaskGraphRejectsCycles()
    {
        Engine::FrameTaskGraph graph;
        Engine::FrameTaskDescription first;
        first.Name = "First";
        first.Execute = []() {};
        first.Dependencies = { 1 };
        graph.AddTask(std::move(first));

        Engine::FrameTaskDescription second;
        second.Name = "Second";
        second.Execute = []() {};
        second.Dependencies = { 0 };
        graph.AddTask(std::move(second));

        Engine::FrameTaskExecutionOptions options;
        options.Mode = Engine::FrameTaskExecutionMode::DeterministicSingleThread;
        const Engine::FrameTaskGraphResult result = graph.Execute(Engine::JobSystem::Get(), options);
        return Expect(!result.Succeeded(), "a cyclic frame task graph is rejected")
            && Expect(result.GraphError == "frame task graph contains a dependency cycle", "cycle rejection is deterministic");
    }

    bool TestFrameTaskGraphRejectsInvalidDependencies()
    {
        Engine::FrameTaskExecutionOptions options;
        options.Mode = Engine::FrameTaskExecutionMode::DeterministicSingleThread;

        Engine::FrameTaskGraph invalidGraph;
        Engine::FrameTaskDescription invalid;
        invalid.Name = "Invalid";
        invalid.Execute = []() {};
        invalid.Dependencies = { 7 };
        invalidGraph.AddTask(std::move(invalid));
        const Engine::FrameTaskGraphResult invalidResult = invalidGraph.Execute(Engine::JobSystem::Get(), options);

        Engine::FrameTaskGraph selfGraph;
        Engine::FrameTaskDescription self;
        self.Name = "Self";
        self.Execute = []() {};
        self.Dependencies = { 0 };
        selfGraph.AddTask(std::move(self));
        const Engine::FrameTaskGraphResult selfResult = selfGraph.Execute(Engine::JobSystem::Get(), options);

        Engine::FrameTaskGraph duplicateGraph;
        Engine::FrameTaskDescription root;
        root.Name = "Root";
        root.Execute = []() {};
        duplicateGraph.AddTask(std::move(root));
        Engine::FrameTaskDescription duplicate;
        duplicate.Name = "Duplicate";
        duplicate.Execute = []() {};
        duplicate.Dependencies = { 0, 0 };
        duplicateGraph.AddTask(std::move(duplicate));
        const Engine::FrameTaskGraphResult duplicateResult = duplicateGraph.Execute(Engine::JobSystem::Get(), options);

        return Expect(invalidResult.GraphError == "task 'Invalid' has an invalid dependency", "invalid dependency rejection is stable")
            && Expect(selfResult.GraphError == "task 'Self' depends on itself", "self-dependency rejection is stable")
            && Expect(duplicateResult.GraphError == "task 'Duplicate' declares a duplicate dependency",
                "duplicate dependency rejection is stable");
    }

    bool TestSceneRoundTrip()
    {
        const std::filesystem::path path = TestFilePath("scene-round-trip.spiral");
        Engine::Scene source("Round Trip");
        Engine::CameraComponent camera = source.GetMainCamera();
        camera.BackgroundColor = { 0.21f, 0.34f, 0.55f };
        source.SetMainCamera(camera);
        const Engine::Entity cube = source.CreateEntity("Cube");
        const Engine::Math::DVec3 cubePosition {
            1000000000000.25,
            -999999999999.5,
            500000000000.125
        };
        source.SetEntityWorldPosition(cube, cubePosition);
        Engine::MeshRendererComponent mesh;
        mesh.MeshAsset = 42;
        mesh.MaterialAsset = 84;
        mesh.MeshName = "Test Mesh";
        source.AddMeshRendererComponent(cube, mesh);

        Engine::Scene loaded;
        const bool result = source.SaveToFile(path) && Engine::Scene::LoadFromFile(path, loaded);
        std::error_code error;
        std::filesystem::remove(path, error);

        const Engine::Entity loadedCube = loaded.FindEntityByName("Cube");
        const Engine::TransformComponent* loadedTransform = loaded.TryGetTransform(loadedCube);
        const Engine::MeshRendererComponent* loadedMesh = loaded.TryGetMeshRendererComponent(loadedCube);
        Engine::Math::DVec3 loadedPosition;
        return Expect(result, "a valid scene saves and loads")
            && Expect(loaded.GetName() == "Round Trip", "the scene name round trips")
            && Expect(loadedMesh && loadedMesh->MeshAsset == 42 && loadedMesh->MaterialAsset == 84, "mesh handles round trip")
            && Expect(loadedTransform
                    && loaded.TryGetEntityApproximateWorldPosition(loadedCube, loadedPosition)
                    && loadedPosition.X == cubePosition.X
                    && loadedPosition.Y == cubePosition.Y
                    && loadedPosition.Z == cubePosition.Z,
                "large double-precision positions round trip without loss")
            && Expect(loaded.GetMainCamera().BackgroundColor.X == 0.21f
                && loaded.GetMainCamera().BackgroundColor.Y == 0.34f
                && loaded.GetMainCamera().BackgroundColor.Z == 0.55f, "camera background color round trips");
    }

    bool TestSceneFullTransformMutationIsTransactional()
    {
        using namespace Engine;

        Scene scene("Transform transaction");
        const Entity entity = scene.CreateEntity("Transform target");
        const Math::SectorLocalPosition acceptedPosition { { 2, -1, 0 }, { 10.0, -20.0, 30.0 } };
        const Math::Vec3 acceptedRotation { 15.0f, -25.0f, 35.0f };
        const Math::Vec3 acceptedScale { 1.5f, 2.0f, 0.75f };
        const bool accepted = scene.SetEntityTransform(entity, acceptedPosition,
            acceptedRotation, acceptedScale);
        const TransformComponent acceptedTransform = *scene.TryGetTransform(entity);

        const Math::SectorLocalPosition noncanonicalPosition { { 0, 0, 0 },
            { scene.GetWorldGridPolicy().SectorExtent, 0.0, 0.0 } };
        const bool noncanonicalRejected = !scene.SetEntityTransform(entity,
            noncanonicalPosition, acceptedRotation, acceptedScale);
        const bool nonfiniteRotationRejected = !scene.SetEntityTransform(entity,
            acceptedPosition, { std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f }, acceptedScale);
        const bool nonpositiveScaleRejected = !scene.SetEntityTransform(entity,
            acceptedPosition, acceptedRotation, { 1.0f, 0.0f, 1.0f });
        const bool infiniteScaleRejected = !scene.SetEntityTransform(entity,
            acceptedPosition, acceptedRotation,
            { 1.0f, std::numeric_limits<float>::infinity(), 1.0f });
        const TransformComponent* afterRejected = scene.TryGetTransform(entity);
        const bool preserved = afterRejected
            && afterRejected->GetPosition().Sector.X == acceptedTransform.GetPosition().Sector.X
            && afterRejected->GetPosition().Sector.Y == acceptedTransform.GetPosition().Sector.Y
            && afterRejected->GetPosition().Sector.Z == acceptedTransform.GetPosition().Sector.Z
            && afterRejected->GetPosition().Local.X == acceptedTransform.GetPosition().Local.X
            && afterRejected->GetPosition().Local.Y == acceptedTransform.GetPosition().Local.Y
            && afterRejected->GetPosition().Local.Z == acceptedTransform.GetPosition().Local.Z
            && afterRejected->RotationDegrees.X == acceptedTransform.RotationDegrees.X
            && afterRejected->RotationDegrees.Y == acceptedTransform.RotationDegrees.Y
            && afterRejected->RotationDegrees.Z == acceptedTransform.RotationDegrees.Z
            && afterRejected->Scale.X == acceptedTransform.Scale.X
            && afterRejected->Scale.Y == acceptedTransform.Scale.Y
            && afterRejected->Scale.Z == acceptedTransform.Scale.Z;

        const Entity camera = scene.CreateEntity("Camera target");
        const bool cameraScaled = scene.SetEntityTransform(camera,
            acceptedPosition, acceptedRotation, acceptedScale);
        const TransformComponent cameraBeforeAttachment = *scene.TryGetTransform(camera);
        const bool cameraAttachmentRejected = scene.AddCameraComponent(camera) == nullptr
            && !scene.TryGetCameraComponent(camera);
        const TransformComponent* cameraAfterRejectedAttachment = scene.TryGetTransform(camera);
        const bool cameraAttachmentPreserved = cameraAfterRejectedAttachment
            && cameraAfterRejectedAttachment->Scale.X == cameraBeforeAttachment.Scale.X
            && cameraAfterRejectedAttachment->Scale.Y == cameraBeforeAttachment.Scale.Y
            && cameraAfterRejectedAttachment->Scale.Z == cameraBeforeAttachment.Scale.Z;
        const bool cameraUnitScaleRestored = scene.SetEntityTransform(camera,
            acceptedPosition, acceptedRotation, { 1.0f, 1.0f, 1.0f });
        const bool cameraAdded = scene.AddCameraComponent(camera) != nullptr;
        const bool cameraNonUnitScaleRejected = !scene.SetEntityTransform(camera,
            acceptedPosition, acceptedRotation, acceptedScale);
        const bool cameraUnitScaleAccepted = scene.SetEntityTransform(camera,
            acceptedPosition, acceptedRotation, { 1.0f, 1.0f, 1.0f });

        return Expect(accepted, "a canonical finite non-camera transform is accepted")
            && Expect(noncanonicalRejected && nonfiniteRotationRejected && nonpositiveScaleRejected
                    && infiniteScaleRejected,
                "noncanonical, nonfinite, and nonpositive full-transform requests are rejected")
            && Expect(preserved, "rejected full-transform requests preserve the exact prior transform")
            && Expect(cameraScaled && cameraAttachmentRejected && cameraAttachmentPreserved
                    && cameraUnitScaleRestored && cameraAdded && cameraNonUnitScaleRejected
                    && cameraUnitScaleAccepted,
                "camera attachment and later camera transforms require unit scale transactionally");
    }

    class MeshGpuCacheTestBuffer final : public Engine::RHI::Buffer
    {
    public:
        explicit MeshGpuCacheTestBuffer(Engine::RHI::BufferDescription description,
            const bool* failMap = nullptr)
            : m_Description(std::move(description)), m_FailMap(failMap) {}
        const Engine::RHI::BufferDescription& GetDescription() const override { return m_Description; }
        void* Map() override
        {
            if ((m_FailMap && *m_FailMap)
                || m_Description.CpuAccess != Engine::RHI::BufferCpuAccess::Write)
                return nullptr;
            Bytes.resize(static_cast<size_t>(m_Description.SizeBytes));
            return Bytes.data();
        }
        void Unmap() override {}
        std::vector<Engine::u8> Bytes;
    private:
        Engine::RHI::BufferDescription m_Description;
        const bool* m_FailMap = nullptr;
    };

    class MeshGpuCacheTestTexture final : public Engine::RHI::Texture
    {
    public:
        MeshGpuCacheTestTexture(Engine::RHI::TextureDescription description, const Engine::RHI::Device* owner)
            : Owner(owner), State(description.InitialState), m_Description(std::move(description))
        {
        }

        const Engine::RHI::TextureDescription& GetDescription() const override { return m_Description; }

        const Engine::RHI::Device* Owner = nullptr;
        Engine::RHI::ResourceState State = Engine::RHI::ResourceState::Unknown;
        std::vector<Engine::RHI::TextureSubresourceUpload> Subresources;
        std::vector<Engine::u8> Bytes;

    private:
        Engine::RHI::TextureDescription m_Description;
    };

    class MeshGpuCacheTestDevice final : public Engine::RHI::Device
    {
    public:
        explicit MeshGpuCacheTestDevice(Engine::u64 deviceId = 1) : m_DeviceId(deviceId) {}
        const Engine::RHI::DeviceDescription& GetDescription() const override { return m_Description; }
        const Engine::RHI::DeviceCapabilities& GetCapabilities() const override { return m_Capabilities; }
        Engine::Scope<Engine::RHI::Buffer> CreateBuffer(const Engine::RHI::BufferDescription& description) override
        {
            CreatedDescriptions.push_back(description);
            return FailCreate || description.SizeBytes == 0 ? nullptr
                : Engine::CreateScope<MeshGpuCacheTestBuffer>(description, &FailMap);
        }
        Engine::Scope<Engine::RHI::Texture> CreateTexture(const Engine::RHI::TextureDescription& description) override
        {
            CreatedTextureDescriptions.push_back(description);
            return FailCreate || description.Extent.Width == 0 || description.Extent.Height == 0
                ? nullptr : Engine::CreateScope<MeshGpuCacheTestTexture>(description, this);
        }
        bool OwnsResource(const Engine::RHI::Buffer* resource) const override { return dynamic_cast<const MeshGpuCacheTestBuffer*>(resource) != nullptr; }
        bool OwnsResource(const Engine::RHI::Texture* resource) const override
        {
            const auto* texture = dynamic_cast<const MeshGpuCacheTestTexture*>(resource);
            return texture && texture->Owner == this;
        }
        bool QueryResourceState(const Engine::RHI::Buffer*, Engine::RHI::ResourceState&) const override { return false; }
        bool QueryResourceState(const Engine::RHI::Texture* resource, Engine::RHI::ResourceState& state) const override
        {
            const auto* texture = dynamic_cast<const MeshGpuCacheTestTexture*>(resource);
            if (!texture || texture->Owner != this)
                return false;
            state = texture->State;
            return true;
        }
        Engine::Scope<Engine::RHI::Shader> CreateShader(const Engine::RHI::ShaderDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Pipeline> CreatePipeline(const Engine::RHI::PipelineDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::QueryPool> CreateQueryPool(const Engine::RHI::QueryPoolDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::CommandList> CreateCommandList(Engine::RHI::QueueType, std::string_view) override { return nullptr; }
        bool UploadBuffer(Engine::RHI::Buffer& destination, const void* source, Engine::u64 size, Engine::u64) override
        {
            ++UploadCount;
            auto* buffer = dynamic_cast<MeshGpuCacheTestBuffer*>(&destination);
            if (FailUpload || !buffer || !source || size != buffer->GetDescription().SizeBytes) return false;
            const auto* bytes = static_cast<const Engine::u8*>(source);
            buffer->Bytes.assign(bytes, bytes + size);
            return true;
        }
        bool UploadTexture(Engine::RHI::Texture& destination, const Engine::RHI::TextureUploadBatch& upload) override
        {
            ++TextureUploadCount;
            auto* texture = dynamic_cast<MeshGpuCacheTestTexture*>(&destination);
            if (FailTextureUpload || !texture || texture->Owner != this
                || !Engine::RHI::IsReadOnlyTextureUploadCompatible(texture->GetDescription(), upload))
                return false;
            texture->Subresources = upload.Subresources;
            texture->Bytes = *upload.Bytes;
            texture->State = PublishWrongTextureState
                ? Engine::RHI::ResourceState::CopyDest : Engine::RHI::ResourceState::ShaderResource;
            return true;
        }
        bool ReadbackTexture(Engine::RHI::Texture&, Engine::RHI::TextureReadback&) override { return false; }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList&) override { return {}; }
        Engine::RHI::CompletionStatus QueryCompletion(const Engine::RHI::CompletionToken& token) override
        {
            if (token.DeviceId != m_DeviceId)
                return Engine::RHI::CompletionStatus::Invalid;
            const auto found = m_Completions.find(token.SubmissionId);
            return found == m_Completions.end() ? Engine::RHI::CompletionStatus::Invalid : found->second;
        }
        bool WaitForCompletion(const Engine::RHI::CompletionToken&, Engine::u32) override { return false; }
        bool SubmitAndWait(Engine::RHI::CommandList&) override { return false; }
        void WaitIdle() override {}

        void SetFormatCapabilities(std::vector<Engine::RHI::FormatCapability> formats)
        {
            m_Capabilities.Formats = std::move(formats);
        }

        void SetCompletion(Engine::RHI::CompletionToken token, Engine::RHI::CompletionStatus status)
        {
            if (token.DeviceId == m_DeviceId)
                m_Completions[token.SubmissionId] = status;
        }

        bool FailCreate = false;
        bool FailMap = false;
        bool FailUpload = false;
        bool FailTextureUpload = false;
        bool PublishWrongTextureState = false;
        int UploadCount = 0;
        int TextureUploadCount = 0;
        std::vector<Engine::RHI::BufferDescription> CreatedDescriptions;
        std::vector<Engine::RHI::TextureDescription> CreatedTextureDescriptions;
    private:
        Engine::RHI::DeviceDescription m_Description;
        Engine::RHI::DeviceCapabilities m_Capabilities;
        Engine::u64 m_DeviceId = 0;
        std::unordered_map<Engine::u64, Engine::RHI::CompletionStatus> m_Completions;
    };

    Engine::MeshArtifact MakeMeshGpuCacheArtifact()
    {
        Engine::MeshArtifact artifact;
        artifact.Asset = 71;
        artifact.SourcePath = "Assets/Geometry/../Triangle.gltf";
        Engine::MeshArtifactVertex first, second, third;
        first.Normal[2] = second.Normal[2] = third.Normal[2] = 1.0f;
        for (Engine::MeshArtifactVertex* vertex : { &first, &second, &third })
            vertex->Tangent[0] = vertex->Tangent[3] = 1.0f;
        second.Position[0] = 1.0f;
        third.Position[1] = 1.0f;
        artifact.Vertices = { first, second, third };
        artifact.Indices = { 0, 1, 2 };
        artifact.Primitives = { { 2, 3, 0, sizeof(Engine::MeshArtifactVertex) * 3ull, 0, sizeof(Engine::u32) * 3ull } };
        return artifact;
    }

    bool TestMeshGpuResourceCache()
    {
        using namespace Engine;
        MeshGpuResourceCache cache(2);
        MeshGpuCacheTestDevice firstDevice, secondDevice;
        MeshArtifact artifact = MakeMeshGpuCacheArtifact();
        Ref<const MeshGpuResourceBundle> first, reused, changed, secondDeviceBundle, survivor;
        std::string error;
        const bool created = cache.Acquire(firstDevice, artifact, first, error);
        const auto* vertex = first ? dynamic_cast<const MeshGpuCacheTestBuffer*>(first->VertexBuffer.get()) : nullptr;
        const auto* index = first ? dynamic_cast<const MeshGpuCacheTestBuffer*>(first->IndexBuffer.get()) : nullptr;
        const bool descriptionsAndBytes = created && vertex && index && first->Primitives.size() == 1
            && first->Primitives[0].FirstVertex == 0 && first->Primitives[0].VertexCount == 3
            && first->Primitives[0].FirstIndex == 0 && first->Primitives[0].IndexCount == 3 && first->Primitives[0].BaseVertex == 0
            && firstDevice.CreatedDescriptions.size() == 2 && firstDevice.UploadCount == 2
            && vertex->GetDescription().CpuAccess == RHI::BufferCpuAccess::None
            && vertex->GetDescription().StrideBytes == sizeof(MeshArtifactVertex)
            && index->GetDescription().StrideBytes == sizeof(u32)
            && vertex->Bytes.size() == artifact.Vertices.size() * sizeof(MeshArtifactVertex)
            && index->Bytes.size() == artifact.Indices.size() * sizeof(u32)
            && std::memcmp(vertex->Bytes.data(), artifact.Vertices.data(), vertex->Bytes.size()) == 0
            && std::memcmp(index->Bytes.data(), artifact.Indices.data(), index->Bytes.size()) == 0;
        MeshArtifact normalizedProvenance = artifact;
        normalizedProvenance.SourcePath = "Assets/Triangle.gltf";
        const bool exactReuse = cache.Acquire(firstDevice, normalizedProvenance, reused, error) && reused == first && firstDevice.UploadCount == 2;
        MeshArtifact modified = artifact;
        modified.Vertices[1].Color[0] = 0.5f;
        const bool replacement = cache.Acquire(firstDevice, modified, changed, error) && changed != first && changed->Generation > first->Generation;
        const bool wrongDeviceSeparate = cache.Acquire(secondDevice, artifact, secondDeviceBundle, error) && secondDeviceBundle != first;
        survivor = first;
        MeshArtifact third = modified;
        third.Asset = 72;
        const bool bounded = cache.Acquire(firstDevice, third, changed, error) && cache.GetEntryCount() == 2 && survivor->VertexBuffer;
        const int uploadsBeforeEvictionProbe = secondDevice.UploadCount;
        const bool retainedMostRecent = cache.Acquire(secondDevice, artifact, reused, error)
            && reused == secondDeviceBundle && secondDevice.UploadCount == uploadsBeforeEvictionProbe;
        const int uploadsBeforeRecreate = firstDevice.UploadCount;
        const bool evictedLeastRecent = cache.Acquire(firstDevice, artifact, reused, error)
            && reused != survivor && firstDevice.UploadCount == uploadsBeforeRecreate + 2;
        const size_t beforeFailure = cache.GetEntryCount();
        firstDevice.FailUpload = true;
        MeshArtifact failed = third;
        failed.Asset = 73;
        const bool failureAtomic = !cache.Acquire(firstDevice, failed, changed, error) && cache.GetEntryCount() == beforeFailure && changed->Generation > first->Generation;
        cache.Clear();
        const bool clearReleasesOnlyCacheOwnership = cache.GetEntryCount() == 0 && survivor->VertexBuffer && survivor->IndexBuffer;
        return Expect(descriptionsAndBytes, "mesh GPU cache creates immutable RHI buffers with exact uploaded artifact bytes and draw ranges")
            && Expect(exactReuse, "mesh GPU cache exactly reuses a matching artifact identity")
            && Expect(replacement, "mesh GPU cache creates a new generation for changed vertex values")
            && Expect(wrongDeviceSeparate, "mesh GPU cache separates exact RHI device instances")
            && Expect(bounded && retainedMostRecent && evictedLeastRecent,
                "mesh GPU cache evicts the deterministic least-recent entry while external Ref bundles survive")
            && Expect(failureAtomic, "mesh GPU cache leaves accepted entries unchanged after upload failure")
            && Expect(clearReleasesOnlyCacheOwnership,
                "mesh GPU cache clear releases cache ownership while a retained bundle remains valid for GPU retirement");
    }

    Engine::MeshArtifact MakeRetainedGridMeshArtifact(Engine::AssetHandle asset, std::string sourcePath, Engine::u32 n, float scale)
    {
        Engine::MeshArtifact mesh;
        mesh.Asset = asset;
        mesh.SourcePath = std::move(sourcePath);
        for (Engine::u32 y = 0; y < n; ++y)
            for (Engine::u32 x = 0; x < n; ++x)
            {
                Engine::MeshArtifactVertex vertex;
                vertex.Position[0] = static_cast<float>(x) * scale;
                vertex.Position[1] = static_cast<float>(y) * scale;
                vertex.Normal[2] = 1.0f;
                vertex.Tangent[0] = vertex.Tangent[3] = 1.0f;
                vertex.UV[0] = static_cast<float>(x) / static_cast<float>(n);
                vertex.UV[1] = static_cast<float>(y) / static_cast<float>(n);
                mesh.Vertices.push_back(vertex);
            }
        for (Engine::u32 y = 0; y + 1 < n; ++y)
            for (Engine::u32 x = 0; x + 1 < n; ++x)
            {
                const Engine::u32 i = y * n + x;
                mesh.Indices.insert(mesh.Indices.end(), { i, i + 1, i + n, i + 1, i + n + 1, i + n });
            }
        Engine::MeshArtifactPrimitive primitive;
        primitive.VertexByteSize = mesh.Vertices.size() * sizeof(Engine::MeshArtifactVertex);
        primitive.IndexByteSize = mesh.Indices.size() * sizeof(Engine::u32);
        mesh.Primitives.push_back(primitive);
        return mesh;
    }

    // Behavior: handing the cache one shared decoded artifact reuses its
    // upload by pointer identity; an independently decoded equal artifact
    // still reuses it; any content change uploads a new generation.
    bool TestMeshGpuResourceCacheSharedArtifactReuse()
    {
        using namespace Engine;
        MeshGpuResourceCache cache(4);
        MeshGpuCacheTestDevice device;
        const Ref<const MeshArtifact> shared = CreateRef<const MeshArtifact>(MakeRetainedGridMeshArtifact(501, "Assets/Shared.gltf", 8, 1.0f));
        Ref<const MeshGpuResourceBundle> first, again, equalContent, changed, rejected;
        std::string error;
        const bool created = cache.Acquire(device, shared, first, error) && first && device.UploadCount == 2;
        const bool pointerHit = cache.Acquire(device, shared, again, error) && again == first && device.UploadCount == 2;
        const Ref<const MeshArtifact> twin = CreateRef<const MeshArtifact>(*shared);
        const bool contentHit = cache.Acquire(device, twin, equalContent, error) && equalContent == first && device.UploadCount == 2;
        MeshArtifact edited = *shared;
        edited.Vertices[3].Position[2] = 0.25f;
        const bool contentChange = cache.Acquire(device, CreateRef<const MeshArtifact>(edited), changed, error)
            && changed != first && changed->Generation > first->Generation && device.UploadCount == 4;
        MeshArtifact invalid = *shared;
        invalid.Indices.pop_back();
        const bool invalidRejected = !cache.Acquire(device, CreateRef<const MeshArtifact>(invalid), rejected, error)
            && !error.empty() && cache.GetEntryCount() == 2;
        MeshGpuResourceCache zero(0);
        const bool boundaries = !zero.Acquire(device, shared, rejected, error)
            && !cache.Acquire(device, Ref<const MeshArtifact> {}, rejected, error);
        // The by-value overload shares the same entries without a copy on a hit.
        Ref<const MeshGpuResourceBundle> byValue;
        const bool byValueHit = cache.Acquire(device, *shared, byValue, error) && byValue == first && device.UploadCount == 4;
        return Expect(created && pointerHit && contentHit, "mesh GPU cache reuses a shared artifact by pointer and an equal decode by content")
            && Expect(contentChange && invalidRejected, "mesh GPU cache uploads a new generation for changed content and rejects invalid artifacts")
            && Expect(boundaries && byValueHit, "mesh GPU cache rejects zero capacity or null artifacts and keeps the by-value overload coherent");
    }

    std::filesystem::path MakeRetainedCacheFixtureRoot()
    {
        static std::atomic<Engine::u64> sequence { 0 };
        std::error_code error;
        const std::filesystem::path root = std::filesystem::temp_directory_path(error)
            / ("RetainedResolverCache-" + std::to_string(static_cast<Engine::u64>(
                std::chrono::steady_clock::now().time_since_epoch().count()))
                + "-" + std::to_string(sequence.fetch_add(1)));
        std::filesystem::create_directories(root, error);
        return root;
    }

    // Behavior: the per-frame mesh path (200 instances sharing 20 meshes)
    // costs a map lookup per instance, not a disk parse, validation and deep
    // compare. Oracle: exact decode and hit counts, and the previous frame loop,
    // which still exists as the by-value public API, on the same fixture and device.
    bool TestRendererFrameMeshPathCostWithSharedMeshes()
    {
        using namespace Engine;
        const std::filesystem::path root = MakeRetainedCacheFixtureRoot();
        constexpr u32 kMeshCount = 20;
        constexpr u32 kInstanceCount = 200;
        constexpr u32 kGrid = 48;
        // The previous loop pays per instance, so one instance per mesh gives its cost.
        constexpr u32 kPreviousInstanceCount = kMeshCount;
        AssetRegistry registry;
        registry.SetCookedArtifactBasePath(root);
        std::vector<AssetHandle> meshes;
        std::string error;
        bool stored = true;
        for (u32 index = 0; index < kMeshCount; ++index)
        {
            AssetMetadata metadata;
            metadata.Type = AssetType::Mesh;
            metadata.SourcePath = "Tests/FrameCost/Mesh" + std::to_string(index) + ".gltf";
            metadata.Name = "Mesh";
            metadata.CookedRoot = "gen";
            metadata.Handle = AssetRegistry::GenerateStableHandle(AssetType::Mesh, metadata.SourcePath);
            stored = stored && registry.RegisterAsset(metadata)
                && StoreMeshArtifact(GetCookedMeshArtifactPath(metadata.Handle, metadata.CookedRoot, root),
                    MakeRetainedGridMeshArtifact(metadata.Handle, metadata.SourcePath, kGrid + index, 1.0f), error);
            meshes.push_back(metadata.Handle);
        }
        Renderer::PublishArtifactResolvers(registry, MaterialLibrary {});
        const Ref<const ArtifactResolverSnapshot> snapshot = Renderer::GetPublishedArtifactResolverSnapshot();

        // The pre-fix frame loop: per instance, decode the cooked file, scan
        // its bounds and let the GPU cache copy and compare the whole artifact.
        const auto previousFrame = [&](MeshGpuResourceCache& cache, MeshGpuCacheTestDevice& device)
        {
            double maxX = 0.0;
            for (u32 instance = 0; instance < kPreviousInstanceCount; ++instance)
            {
                MeshArtifact artifact;
                if (!Renderer::ResolvePublishedMeshArtifact(*snapshot, meshes[instance % kMeshCount], artifact, error))
                    return -1.0;
                for (const MeshArtifactVertex& vertex : artifact.Vertices)
                    maxX = std::max(maxX, static_cast<double>(vertex.Position[0]));
                Ref<const MeshGpuResourceBundle> bundle;
                if (!cache.Acquire(device, artifact, bundle, error))
                    return -1.0;
            }
            return maxX;
        };
        const auto currentFrame = [&](MeshGpuResourceCache& cache, MeshGpuCacheTestDevice& device)
        {
            double maxX = 0.0;
            for (u32 instance = 0; instance < kInstanceCount; ++instance)
            {
                PublishedMeshRecord mesh;
                if (!Renderer::ResolvePublishedMeshRecord(*snapshot, meshes[instance % kMeshCount], mesh, error))
                    return -1.0;
                maxX = std::max(maxX, static_cast<double>(mesh.BoundsMaximum[0]));
                Ref<const MeshGpuResourceBundle> bundle;
                if (!cache.Acquire(device, mesh.Artifact, bundle, error))
                    return -1.0;
            }
            return maxX;
        };
        MeshGpuResourceCache previousCache(32), currentCache(32);
        MeshGpuCacheTestDevice previousDevice, currentDevice;
        double previousResult = 0.0, currentResult = 0.0;
        // Frame 1 warms both caches (first decode and upload); frame 2 is the steady state.
        previousResult = previousFrame(previousCache, previousDevice);
        currentResult = currentFrame(currentCache, currentDevice);
        const double previousSteadyMs = SpiralTests::CpuMillisecondsOf([&] { previousResult = previousFrame(previousCache, previousDevice); });
        constexpr u32 kCurrentFrames = 50;
        const double currentSteadyMs = SpiralTests::CpuMillisecondsOf([&] { for (u32 frame = 0; frame < kCurrentFrames; ++frame) currentResult = currentFrame(currentCache, currentDevice); })
            / kCurrentFrames;
        const ArtifactResolverCacheStats stats = Renderer::GetArtifactResolverSnapshotCacheStats(*snapshot);
        std::cout << "RendererFrameMeshPathCost instances=" << kInstanceCount << " meshes=" << kMeshCount
            << " verticesPerMesh~" << kGrid * kGrid << " previousSteady" << kPreviousInstanceCount << "InstancesMs=" << previousSteadyMs
            << " retainedSteadyFrameMs=" << currentSteadyMs << " meshDecodes=" << stats.MeshLoads << '\n';

        const bool correct = stored && previousResult > 0.0 && currentResult == previousResult
            && previousDevice.UploadCount == currentDevice.UploadCount
            && currentDevice.UploadCount == static_cast<int>(2 * kMeshCount);
        const bool decodedOnce = stats.MeshLoads == kMeshCount
            && stats.MeshLoads + stats.MeshHits == u64 { kInstanceCount } * (kCurrentFrames + 1);
        // Per instance, the retained path must be at least an order of magnitude cheaper.
        const bool faster = currentSteadyMs / kInstanceCount * 10.0 < previousSteadyMs / kPreviousInstanceCount;

        Renderer::ClearArtifactResolvers();
        std::error_code cleanup;
        std::filesystem::remove_all(root, cleanup);
        return Expect(correct && decodedOnce, "the retained frame path yields the previous bounds and uploads with one decode per mesh per snapshot")
            && Expect(faster, "the retained frame path is at least ten times cheaper per steady-state frame for 200 instances over 20 meshes");
    }

    Engine::TextureArtifact MakeRetainedTextureArtifact(Engine::AssetHandle asset, std::string sourcePath,
        Engine::TextureRole role, Engine::TextureColorSpace space, Engine::u32 size)
    {
        Engine::TextureArtifact artifact;
        artifact.Asset = asset;
        artifact.SourcePath = std::move(sourcePath);
        artifact.Role = role;
        artifact.ColorSpace = space;
        artifact.TargetProfile = Engine::TextureTargetProfile::RGBAFallback;
        artifact.CookedFormat = space == Engine::TextureColorSpace::Srgb
            ? Engine::TextureCookedFormat::R8G8B8A8Srgb : Engine::TextureCookedFormat::R8G8B8A8Unorm;
        Engine::u64 offset = 0;
        for (Engine::u32 width = size; ; width /= 2)
        {
            const Engine::u64 bytes = static_cast<Engine::u64>(width) * width * 4;
            artifact.Mips.push_back({ width, width, offset, bytes });
            offset += bytes;
            if (width == 1)
                break;
        }
        artifact.Payload.assign(static_cast<size_t>(offset), 0x7f);
        return artifact;
    }

    // Behavior: after a material's textures were validated for a snapshot,
    // later instances and frames resolving the same material against that
    // snapshot read no cooked texture. Oracle: the cooked files are deleted
    // after the first resolve; the previous implementation re-read them per
    // slot per instance and would report every slot as an error.
    bool TestMaterialTextureResolutionDoesNotRereadCookedTexturesPerInstance()
    {
        using namespace Engine;
        const std::filesystem::path root = MakeRetainedCacheFixtureRoot();
        AssetRegistry registry;
        registry.SetCookedArtifactBasePath(root);
        std::string error;
        bool stored = true;
        const auto addTexture = [&](std::string source, TextureRole role, TextureColorSpace space)
        {
            AssetMetadata metadata;
            metadata.Type = AssetType::Texture;
            metadata.SourcePath = std::move(source);
            metadata.Name = "Texture";
            metadata.CookedRoot = "gen";
            metadata.Handle = AssetRegistry::GenerateStableHandle(AssetType::Texture, metadata.SourcePath);
            stored = stored && registry.RegisterAsset(metadata)
                && StoreTextureArtifact(GetCookedTextureArtifactPath(metadata.Handle,
                        TextureTargetProfile::RGBAFallback, metadata.CookedRoot, root),
                    MakeRetainedTextureArtifact(metadata.Handle, metadata.SourcePath, role, space, 256), error);
            return metadata.Handle;
        };
        const AssetHandle baseColor = addTexture("Tests/MaterialCost/Base.png", TextureRole::BaseColor, TextureColorSpace::Srgb);
        const AssetHandle normal = addTexture("Tests/MaterialCost/Normal.png", TextureRole::Normal, TextureColorSpace::Linear);
        const AssetHandle orm = addTexture("Tests/MaterialCost/Orm.png", TextureRole::Orm, TextureColorSpace::Linear);
        MaterialAsset material;
        material.Name = "Retained Material";
        material.Textures.BaseColor = baseColor;
        material.Textures.Normal = normal;
        material.Textures.Orm = orm;
        const AssetHandle materialHandle = registry.RegisterAsset(AssetType::Material,
            "Tests/MaterialCost/Retained.spiralmat", material.Name);
        MaterialLibrary materials;
        stored = stored && materials.Set(materialHandle, material);
        Renderer::PublishArtifactResolvers(registry, materials);
        const Ref<const ArtifactResolverSnapshot> snapshot = Renderer::GetPublishedArtifactResolverSnapshot();

        MeshGpuCacheTestDevice device(903);
        device.SetFormatCapabilities({
            { RHI::Format::R8G8B8A8Unorm, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 },
            { RHI::Format::R8G8B8A8UnormSrgb, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 }
        });
        Scope<TextureRuntimePublication> runtime = stored
            ? TextureRuntimePublication::Create(device, TextureTargetProfile::RGBAFallback, 8, 10) : nullptr;
        MaterialTextureBindingSet first;
        const auto start = std::chrono::steady_clock::now();
        const bool firstResolved = runtime && runtime->ResolveMaterialTextures(*snapshot, materialHandle, first, error)
            && first.DeclaredMask == 0x7u && first.ErrorMask == 0u;
        const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        const int uploadsAfterFirst = device.TextureUploadCount;
        const ArtifactResolverCacheStats afterFirst = firstResolved
            ? Renderer::GetArtifactResolverSnapshotCacheStats(*snapshot) : ArtifactResolverCacheStats {};
        const bool decodedOncePerTexture = afterFirst.TextureSemanticLoads == 3 && afterFirst.TextureSemanticHits == 0;

        constexpr u32 kInstances = 200;
        // The previous per-instance cost: one full variant-set decode per
        // declared slot, measured on the same fixture.
        const auto previousStart = std::chrono::steady_clock::now();
        bool previousLoadsSucceeded = true;
        for (u32 instance = 0; instance < kInstances; ++instance)
            for (const AssetHandle texture : { baseColor, normal, orm })
            {
                TextureArtifactVariantSet variants;
                u64 generation = 0;
                previousLoadsSucceeded = previousLoadsSucceeded && Renderer::ResolvePublishedTextureArtifactVariantSet(
                    *snapshot, texture, TextureTargetProfile::RGBAFallback, variants, generation, error);
            }
        const double previousMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - previousStart).count();

        std::error_code filesystemError;
        std::filesystem::remove_all(root / "gen", filesystemError);
        // The oracle bites: a resolver that touches the disk now fails.
        TextureArtifactVariantSet probe;
        u64 probeGeneration = 0;
        const bool oracleBites = !Renderer::ResolvePublishedTextureArtifactVariantSet(
            *snapshot, baseColor, TextureTargetProfile::RGBAFallback, probe, probeGeneration, error);

        bool everyInstanceResolved = firstResolved;
        const auto steadyStart = std::chrono::steady_clock::now();
        for (u32 instance = 0; instance < kInstances && everyInstanceResolved; ++instance)
        {
            MaterialTextureBindingSet bindings;
            everyInstanceResolved = runtime->ResolveMaterialTextures(*snapshot, materialHandle, bindings, error)
                && bindings.ErrorMask == 0u && bindings.DeclaredMask == 0x7u && error.empty()
                && bindings.Handles[0].Index == first.Handles[0].Index
                && bindings.Handles[1].Index == first.Handles[1].Index
                && bindings.Handles[2].Index == first.Handles[2].Index;
        }
        const double steadyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - steadyStart).count();
        const ArtifactResolverCacheStats afterSteady = Renderer::GetArtifactResolverSnapshotCacheStats(*snapshot);
        const bool noRereads = afterSteady.TextureSemanticLoads == 3
            && afterSteady.TextureSemanticHits == 3ull * kInstances
            && device.TextureUploadCount == uploadsAfterFirst;
        std::cout << "MaterialTextureResolveCost textures=3 size=256 firstResolveMs=" << firstMs
            << " previousPerSlotDecode" << kInstances << "InstancesMs=" << previousMs
            << " retainedSteady" << kInstances << "InstancesMs=" << steadyMs
            << " semanticDecodes=" << afterSteady.TextureSemanticLoads << '\n';

        // A republished generation must not inherit the retained verdicts:
        // the files are gone, so every declared slot now resolves to the error texture.
        Renderer::PublishArtifactResolvers(registry, materials);
        MaterialTextureBindingSet republished;
        const bool newGenerationObservesDisk = runtime && runtime->ResolveMaterialTextures(materialHandle, republished, error)
            && republished.DeclaredMask == 0x7u && republished.ErrorMask == 0x7u
            && republished.CatalogGeneration > first.CatalogGeneration;

        device.WaitIdle();
        if (runtime) runtime->ReleaseAfterDeviceIdle();
        Renderer::ClearArtifactResolvers();
        std::filesystem::remove_all(root, filesystemError);
        return Expect(firstResolved && decodedOncePerTexture && previousLoadsSucceeded && oracleBites,
                "the first material resolve decodes each declared texture once and the deleted-file oracle detects any later disk read")
            && Expect(everyInstanceResolved && noRereads, "200 further instances resolve the material without reading the deleted cooked textures")
            && Expect(newGenerationObservesDisk, "a republished generation drops the retained texture verdicts and observes the files again");
    }

    Engine::TextureArtifact MakeTextureGpuCacheArtifact(Engine::AssetHandle asset = 81)
    {
        Engine::TextureArtifact artifact;
        artifact.Asset = asset;
        artifact.SourcePath = "Assets/Textures/../Normal.ktx2";
        artifact.Role = Engine::TextureRole::Normal;
        artifact.ColorSpace = Engine::TextureColorSpace::Linear;
        artifact.TargetProfile = Engine::TextureTargetProfile::DesktopBC;
        artifact.CookedFormat = Engine::TextureCookedFormat::Bc5Unorm;
        artifact.Mips = {
            { 8, 8, 0, 64 },
            { 4, 4, 64, 16 },
            { 2, 2, 80, 16 },
            { 1, 1, 96, 16 }
        };
        artifact.Payload.resize(112);
        for (size_t index = 0; index < artifact.Payload.size(); ++index)
            artifact.Payload[index] = static_cast<Engine::u8>((index * 17u + 5u) & 0xffu);
        return artifact;
    }

    Engine::TextureArtifact MakeTextureGpuCacheFallback(const Engine::TextureArtifact& preferred)
    {
        Engine::TextureArtifact fallback = preferred;
        fallback.TargetProfile = Engine::TextureTargetProfile::RGBAFallback;
        fallback.CookedFormat = Engine::TextureCookedFormat::R8G8B8A8Unorm;
        fallback.Mips = {
            { 8, 8, 0, 256 },
            { 4, 4, 256, 64 },
            { 2, 2, 320, 16 },
            { 1, 1, 336, 4 }
        };
        fallback.Payload.assign(340, 0x7c);
        return fallback;
    }

    bool TestTextureGpuResourceCache()
    {
        using namespace Engine;
        TextureGpuResourceCache cache(2);
        MeshGpuCacheTestDevice firstDevice, secondDevice;
        firstDevice.SetFormatCapabilities({
            { RHI::Format::BC5Unorm, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 },
            { RHI::Format::R8G8B8A8Unorm, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 }
        });
        secondDevice.SetFormatCapabilities(firstDevice.GetCapabilities().Formats);

        TextureArtifact preferred = MakeTextureGpuCacheArtifact();
        TextureArtifact fallback = MakeTextureGpuCacheFallback(preferred);
        Ref<const TextureGpuResourceBundle> first, reused, changed, secondDeviceBundle, survivor;
        std::string error;
        const bool created = cache.Acquire(firstDevice, preferred, &fallback, first, error);
        const auto* texture = first ? dynamic_cast<const MeshGpuCacheTestTexture*>(first->Texture.get()) : nullptr;
        const bool exactUpload = created && texture && first->Generation == 1
            && !first->UsedExplicitRgbaFallback && first->Diagnostic.find("preferred") != std::string::npos
            && first->UploadPlan.Asset == preferred.Asset && first->UploadPlan.Payload
            && *first->UploadPlan.Payload == preferred.Payload
            && texture->State == RHI::ResourceState::ShaderResource
            && texture->GetDescription().TextureFormat == RHI::Format::BC5Unorm
            && texture->GetDescription().MipLevels == 4 && texture->Subresources.size() == 4
            && texture->Subresources[3].ByteOffset == 96 && texture->Bytes == preferred.Payload
            && firstDevice.CreatedTextureDescriptions.size() == 1 && firstDevice.TextureUploadCount == 1;

        TextureArtifact normalizedProvenance = preferred;
        normalizedProvenance.SourcePath = "Assets/Normal.ktx2";
        const bool exactReuse = cache.Acquire(firstDevice, normalizedProvenance, &fallback, reused, error)
            && reused == first && firstDevice.TextureUploadCount == 1;

        TextureArtifact modified = preferred;
        modified.Payload[17] ^= 0x5au;
        const bool replacement = cache.Acquire(firstDevice, modified, &fallback, changed, error)
            && changed != first && changed->Generation > first->Generation;
        const bool wrongDeviceSeparate = cache.Acquire(secondDevice, preferred, &fallback, secondDeviceBundle, error)
            && secondDeviceBundle != first && secondDeviceBundle->Generation > changed->Generation;

        survivor = first;
        TextureArtifact third = modified;
        third.Asset = 82;
        TextureArtifact thirdFallback = MakeTextureGpuCacheFallback(third);
        const bool bounded = cache.Acquire(firstDevice, third, &thirdFallback, changed, error)
            && cache.GetEntryCount() == 2 && survivor->Texture && survivor->UploadPlan.Payload;
        const int uploadsBeforeEvictionProbe = secondDevice.TextureUploadCount;
        const bool retainedMostRecent = cache.Acquire(secondDevice, preferred, &fallback, reused, error)
            && reused == secondDeviceBundle && secondDevice.TextureUploadCount == uploadsBeforeEvictionProbe;
        const int uploadsBeforeRecreate = firstDevice.TextureUploadCount;
        const bool evictedLeastRecent = cache.Acquire(firstDevice, preferred, &fallback, reused, error)
            && reused != survivor && firstDevice.TextureUploadCount == uploadsBeforeRecreate + 1;

        const size_t beforeFailure = cache.GetEntryCount();
        const Ref<const TextureGpuResourceBundle> beforeFailedAcquire = changed;
        TextureArtifact failed = third;
        failed.Asset = 83;
        TextureArtifact failedFallback = MakeTextureGpuCacheFallback(failed);
        firstDevice.FailTextureUpload = true;
        const bool uploadFailureAtomic = !cache.Acquire(firstDevice, failed, &failedFallback, changed, error)
            && cache.GetEntryCount() == beforeFailure && changed == beforeFailedAcquire;
        firstDevice.FailTextureUpload = false;
        firstDevice.PublishWrongTextureState = true;
        failed.Asset = 84;
        failedFallback = MakeTextureGpuCacheFallback(failed);
        const bool stateFailureAtomic = !cache.Acquire(firstDevice, failed, &failedFallback, changed, error)
            && cache.GetEntryCount() == beforeFailure && changed == beforeFailedAcquire
            && error.find("ShaderResource") != std::string::npos;
        firstDevice.PublishWrongTextureState = false;
        firstDevice.FailCreate = true;
        failed.Asset = 85;
        failedFallback = MakeTextureGpuCacheFallback(failed);
        const bool createFailureAtomic = !cache.Acquire(firstDevice, failed, &failedFallback, changed, error)
            && cache.GetEntryCount() == beforeFailure && changed == beforeFailedAcquire
            && error.find("exact-device texture") != std::string::npos;
        firstDevice.FailCreate = false;

        TextureGpuResourceCache fallbackCache(1);
        MeshGpuCacheTestDevice fallbackDevice;
        fallbackDevice.SetFormatCapabilities({ { RHI::Format::R8G8B8A8Unorm,
            RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 } });
        Ref<const TextureGpuResourceBundle> fallbackBundle;
        const bool explicitFallback = fallbackCache.Acquire(fallbackDevice, preferred, &fallback, fallbackBundle, error)
            && fallbackBundle->UsedExplicitRgbaFallback
            && fallbackBundle->UploadPlan.TargetProfile == TextureTargetProfile::RGBAFallback
            && fallbackBundle->UploadPlan.Payload && *fallbackBundle->UploadPlan.Payload == fallback.Payload
            && fallbackBundle->Diagnostic.find("separately cooked") != std::string::npos;
        const Ref<const TextureGpuResourceBundle> beforeMissingFallback = fallbackBundle;
        TextureArtifact another = preferred;
        another.Asset = 91;
        const bool missingFallbackAtomic = !fallbackCache.Acquire(fallbackDevice, another, nullptr, fallbackBundle, error)
            && fallbackBundle == beforeMissingFallback && fallbackCache.GetEntryCount() == 1;

        TextureGpuResourceCache zeroCapacity(0);
        Ref<const TextureGpuResourceBundle> zeroOutput = first;
        const bool zeroRejected = !zeroCapacity.Acquire(firstDevice, preferred, &fallback, zeroOutput, error)
            && zeroOutput == first;
        cache.Clear();
        const bool clearReleasesOnlyCacheOwnership = cache.GetEntryCount() == 0
            && survivor->Texture && survivor->UploadPlan.Payload && *survivor->UploadPlan.Payload == preferred.Payload;

        return Expect(exactUpload, "texture GPU cache publishes exact selected payload and resource only after ShaderResource")
            && Expect(exactReuse && replacement, "texture GPU cache reuses only a collision-free selected artifact identity")
            && Expect(wrongDeviceSeparate, "texture GPU cache separates exact RHI device instances")
            && Expect(bounded && retainedMostRecent && evictedLeastRecent,
                "texture GPU cache evicts the deterministic least-recent entry while external Ref bundles survive")
            && Expect(createFailureAtomic && uploadFailureAtomic && stateFailureAtomic && missingFallbackAtomic && zeroRejected,
                "texture GPU cache preserves caller and accepted generations on selection creation upload and state failure")
            && Expect(explicitFallback, "texture GPU cache uploads only the exact-device separately cooked semantic fallback")
            && Expect(clearReleasesOnlyCacheOwnership,
                "texture GPU cache clear releases cache ownership while a retained payload and resource bundle remains valid");
    }

    bool TestTextureRuntimePublicationComposition()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        AssetRegistry registry;
        const std::string source = AssetRegistry::NormalizeSourcePath(
            "Assets/Textures/RuntimePublicationNormal.ktx2");
        const AssetHandle asset = registry.RegisterAsset(
            AssetType::Texture, source, "Runtime Publication Normal");
        TextureArtifact preferred = MakeTextureGpuCacheArtifact(asset);
        preferred.SourcePath = source;
        TextureArtifact fallback = MakeTextureGpuCacheFallback(preferred);
        const std::filesystem::path preferredPath = GetCookedTextureArtifactPath(
            asset, TextureTargetProfile::DesktopBC);
        const std::filesystem::path fallbackPath = GetCookedTextureArtifactPath(
            asset, TextureTargetProfile::RGBAFallback);
        std::error_code filesystemError;
        std::filesystem::remove(preferredPath, filesystemError);
        std::filesystem::remove(fallbackPath, filesystemError);

        std::string error;
        const bool stored = asset != kInvalidAssetHandle
            && StoreTextureArtifact(preferredPath, preferred, error)
            && StoreTextureArtifact(fallbackPath, fallback, error);
        Renderer::PublishArtifactResolvers(registry);

        MeshGpuCacheTestDevice device(901);
        device.SetFormatCapabilities({
            { Format::BC5Unorm, FormatUsage::Sampled | FormatUsage::CopyDestination, 1 },
            { Format::R8G8B8A8Unorm, FormatUsage::Sampled | FormatUsage::CopyDestination, 1 }
        });
        Scope<TextureRuntimePublication> runtime = stored
            ? TextureRuntimePublication::Create(device, TextureTargetProfile::DesktopBC, 3, 3)
            : nullptr;
        const TextureBindingHandle errorHandle = runtime
            ? runtime->GetErrorHandle() : TextureBindingHandle {};
        const auto isError = [errorHandle](TextureBindingHandle handle)
        {
            return handle.Index == errorHandle.Index && handle.Generation == errorHandle.Generation;
        };

        const TextureBindingHandle initial = runtime
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const TextureBindingHandle alternate = runtime
            ? runtime->Resolve(asset, TextureSampler::PointClamp, error) : TextureBindingHandle {};
        const auto initialView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(initial) : TextureBindingView {};
        const auto alternateView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(alternate) : TextureBindingView {};
        const CompletionToken firstUse { 901, 1 };
        device.SetCompletion(firstUse, CompletionStatus::Incomplete);
        const bool initialPublished = runtime && initial.IsValid() && !isError(initial)
            && initialView.TextureResource && !initialView.IsError
            && alternate.IsValid() && !isError(alternate) && alternate.Index != initial.Index
            && alternateView.TextureResource == initialView.TextureResource
            && initialView.Sampler == TextureSampler::LinearWrap
            && alternateView.Sampler == TextureSampler::PointClamp
            && runtime->GetPublishedViewCount() == 2
            && runtime->GetCachedResourceCount() == 1
            && runtime->RetainAcceptedFrame(firstUse,
                { errorHandle, initial, alternate }, error)
            && runtime->GetRetainedFrameCount() == 1;

        TextureArtifact changed = preferred;
        changed.Payload[17] ^= 0x5au;
        const bool changedStored = StoreTextureArtifact(preferredPath, changed, error);
        Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle pendingReplacement = runtime
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const TextureBindingHandle pendingAlternateReplacement = runtime
            ? runtime->Resolve(asset, TextureSampler::PointClamp, error) : TextureBindingHandle {};
        const bool replacementQueued = changedStored && runtime && isError(pendingReplacement)
            && isError(pendingAlternateReplacement)
            && runtime->GetPendingOperationCount() == 2
            && runtime->GetBindingTable()->Resolve(initial).TextureResource == initialView.TextureResource;
        device.SetCompletion(firstUse, CompletionStatus::Complete);
        const bool replacementRetired = replacementQueued && runtime->Retire(firstUse, error);
        const TextureBindingHandle replaced = replacementRetired
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const TextureBindingHandle alternateReplaced = replacementRetired
            ? runtime->Resolve(asset, TextureSampler::PointClamp, error) : TextureBindingHandle {};
        const auto replacementView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(replaced) : TextureBindingView {};
        const auto alternateReplacementView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(alternateReplaced) : TextureBindingView {};
        const bool replacementPublished = replacementRetired && !isError(replaced)
            && replaced.Index == initial.Index && replaced.Generation == initial.Generation
            && !isError(alternateReplaced)
            && alternateReplaced.Index == alternate.Index
            && alternateReplaced.Generation == alternate.Generation
            && replacementView.TextureResource && replacementView.TextureResource != initialView.TextureResource
            && alternateReplacementView.TextureResource == replacementView.TextureResource
            && replacementView.Sampler == TextureSampler::LinearWrap
            && alternateReplacementView.Sampler == TextureSampler::PointClamp
            && runtime->GetPendingOperationCount() == 0
            && runtime->GetRetainedFrameCount() == 0;

        const CompletionToken settledUse { 901, 2 };
        device.SetCompletion(settledUse, CompletionStatus::Complete);
        const bool settledRetired = replacementPublished
            && runtime->RetainAcceptedFrame(settledUse, { replaced }, error)
            && runtime->Retire(settledUse, error);
        TextureArtifact changedAfterRetirement = changed;
        changedAfterRetirement.Payload[18] ^= 0xa5u;
        const bool changedAfterRetirementStored = settledRetired
            && StoreTextureArtifact(preferredPath, changedAfterRetirement, error);
        if (changedAfterRetirementStored)
            Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle replacedAfterRetirement = changedAfterRetirementStored
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const auto replacementAfterRetirementView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(replacedAfterRetirement) : TextureBindingView {};
        const bool terminalReplacementPublished = changedAfterRetirementStored
            && !isError(replacedAfterRetirement)
            && replacedAfterRetirement.Index == replaced.Index
            && replacedAfterRetirement.Generation == replaced.Generation
            && replacementAfterRetirementView.TextureResource
            && replacementAfterRetirementView.TextureResource != replacementView.TextureResource
            && runtime->GetPendingOperationCount() == 0
            && runtime->GetRetainedFrameCount() == 0;

        TextureArtifact changedBeforeUse = changedAfterRetirement;
        changedBeforeUse.Payload[19] ^= 0x3cu;
        const bool changedBeforeUseStored = terminalReplacementPublished
            && StoreTextureArtifact(preferredPath, changedBeforeUse, error);
        if (changedBeforeUseStored)
            Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle replacedBeforeUse = changedBeforeUseStored
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const auto replacementBeforeUseView = runtime && runtime->GetBindingTable()
            ? runtime->GetBindingTable()->Resolve(replacedBeforeUse) : TextureBindingView {};
        const bool unacceptedReplacementPublished = changedBeforeUseStored
            && !isError(replacedBeforeUse)
            && replacedBeforeUse.Index == replacedAfterRetirement.Index
            && replacedBeforeUse.Generation == replacedAfterRetirement.Generation
            && replacementBeforeUseView.TextureResource
            && replacementBeforeUseView.TextureResource != replacementAfterRetirementView.TextureResource
            && runtime->GetPendingOperationCount() == 0;

        const CompletionToken secondUse { 901, 3 };
        device.SetCompletion(secondUse, CompletionStatus::Incomplete);
        const bool secondRetained = unacceptedReplacementPublished
            && runtime->RetainAcceptedFrame(secondUse, { replacedBeforeUse }, error);
        const bool registryRemoved = registry.RemoveAsset(asset);
        Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle pendingRemoval = runtime
            ? runtime->Resolve(asset, TextureSampler::LinearWrap, error) : TextureBindingHandle {};
        const TextureBindingHandle alternateMissing = runtime
            ? runtime->Resolve(asset, TextureSampler::PointClamp, error) : TextureBindingHandle {};
        const bool removalQueued = secondRetained && registryRemoved && isError(pendingRemoval)
            && isError(alternateMissing) && runtime->GetPublishedViewCount() == 1
            && runtime->GetBindingTable()->Resolve(alternateReplaced).IsError
            && runtime->GetPendingOperationCount() == 1;
        device.SetCompletion(secondUse, CompletionStatus::Failed);
        const bool removalRetired = removalQueued && runtime->Retire(secondUse, error)
            && runtime->GetPublishedViewCount() == 0
            && runtime->GetPendingOperationCount() == 0
            && runtime->GetBindingTable()->Resolve(replacedBeforeUse).IsError
            && isError(runtime->Resolve(asset, TextureSampler::LinearWrap, error));

        const std::string unusedSource = AssetRegistry::NormalizeSourcePath(
            "Assets/Textures/RuntimePublicationUnused.ktx2");
        const AssetHandle unusedAsset = registry.RegisterAsset(
            AssetType::Texture, unusedSource, "Runtime Publication Unused");
        TextureArtifact unusedPreferred = MakeTextureGpuCacheArtifact(unusedAsset);
        unusedPreferred.SourcePath = unusedSource;
        TextureArtifact unusedFallback = MakeTextureGpuCacheFallback(unusedPreferred);
        const std::filesystem::path unusedPreferredPath = GetCookedTextureArtifactPath(
            unusedAsset, TextureTargetProfile::DesktopBC);
        const std::filesystem::path unusedFallbackPath = GetCookedTextureArtifactPath(
            unusedAsset, TextureTargetProfile::RGBAFallback);
        std::filesystem::remove(unusedPreferredPath, filesystemError);
        std::filesystem::remove(unusedFallbackPath, filesystemError);
        const bool unusedStored = unusedAsset != kInvalidAssetHandle
            && StoreTextureArtifact(unusedPreferredPath, unusedPreferred, error)
            && StoreTextureArtifact(unusedFallbackPath, unusedFallback, error);
        if (unusedStored)
            Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle unusedHandle = unusedStored
            ? runtime->Resolve(unusedAsset, TextureSampler::PointClamp, error)
            : TextureBindingHandle {};
        const bool unusedRemovedFromCatalog = unusedHandle.IsValid() && !isError(unusedHandle)
            && registry.RemoveAsset(unusedAsset);
        if (unusedRemovedFromCatalog)
            Renderer::PublishArtifactResolvers(registry);
        const TextureBindingHandle unusedMissing = unusedRemovedFromCatalog
            ? runtime->Resolve(unusedAsset, TextureSampler::PointClamp, error)
            : TextureBindingHandle {};
        const bool unacceptedRemovalPublished = unusedRemovedFromCatalog
            && isError(unusedMissing)
            && runtime->GetPublishedViewCount() == 0
            && runtime->GetBindingTable()->Resolve(unusedHandle).IsError
            && runtime->GetPendingOperationCount() == 0;

        const CompletionToken untracked { 901, 4 };
        device.SetCompletion(untracked, CompletionStatus::Complete);
        const bool failuresUseError = runtime
            && isError(runtime->Resolve(kInvalidAssetHandle, TextureSampler::LinearClamp, error))
            && runtime->RetainAcceptedFrame(untracked, { errorHandle, errorHandle }, error)
            && !runtime->Retire(untracked, error);

        device.WaitIdle();
        if (runtime)
            runtime->ReleaseAfterDeviceIdle();
        const bool released = runtime && runtime->GetBindingTable() == nullptr
            && runtime->GetPublishedViewCount() == 0
            && runtime->GetCachedResourceCount() == 0
            && runtime->GetRetainedFrameCount() == 0;
        Renderer::ClearArtifactResolvers();
        std::filesystem::remove(preferredPath, filesystemError);
        std::filesystem::remove(fallbackPath, filesystemError);
        std::filesystem::remove(unusedPreferredPath, filesystemError);
        std::filesystem::remove(unusedFallbackPath, filesystemError);

        return Expect(initialPublished,
                "texture runtime resolves the immutable catalog through exact-device cache and table publication")
            && Expect(replacementQueued && replacementPublished,
                "catalog generation replacement freezes to error and publishes only after exact last-use retirement")
            && Expect(settledRetired && terminalReplacementPublished,
                "a catalog refresh after normal frame retirement commits immediately against the remembered terminal token")
            && Expect(unacceptedReplacementPublished,
                "a catalog refresh before any accepted use replaces immediately without fabricating a GPU token")
            && Expect(removalQueued && removalRetired,
                "catalog removal freezes to error and releases the slot after Complete-or-Failed terminal retirement")
            && Expect(unacceptedRemovalPublished,
                "catalog removal before any accepted use releases immediately and advances the stale handle")
            && Expect(failuresUseError,
                "invalid and error-only runtime use never aliases another asset or fabricates a retained token")
            && Expect(released,
                "device-idle release clears cache table payload and accepted-frame ownership before device destruction");
    }

    bool TestMaterialTextureBindingResolution()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        AssetRegistry registry;
        std::string error;
        NormalizedTextureSource baseColorSource;
        baseColorSource.SourcePath =
            "Tests/Generated/BindingBaseColor.rgba8";
        baseColorSource.Role = TextureRole::BaseColor;
        baseColorSource.ColorSpace = TextureColorSpace::Srgb;
        baseColorSource.Width = 64;
        baseColorSource.Height = 64;
        baseColorSource.Mips = {
            std::vector<u8>(64u * 64u * 4u, 127u)
        };
        for (size_t alpha = 3; alpha < baseColorSource.Mips[0].size();
             alpha += 4)
            baseColorSource.Mips[0][alpha] = 255u;
        baseColorSource.MipPolicy = TextureMipPolicy::CompleteMissing;
        TextureArtifact cookedBaseColor;
        const bool defaultStored = TextureImporter::CookNormalizedRgba8(
            baseColorSource, registry, TextureTargetProfile::RGBAFallback,
            cookedBaseColor, error);
        const AssetHandle baseColor = defaultStored
            ? cookedBaseColor.Asset : kInvalidAssetHandle;
        const std::filesystem::path defaultPath = GetCookedTextureArtifactPath(
            baseColor, TextureTargetProfile::RGBAFallback);
        AssetRegistry productionIdentityRegistry;
        const AssetHandle productionDefault =
            productionIdentityRegistry.RegisterAsset(AssetType::Texture,
                std::string(GetDefaultSceneTextureSourcePath()),
                "Production Default");
        const bool fixtureIdentityIsolated = baseColor != kInvalidAssetHandle
            && productionDefault != kInvalidAssetHandle
            && baseColor != productionDefault
            && defaultPath != GetCookedTextureArtifactPath(
                productionDefault, TextureTargetProfile::RGBAFallback);
        TextureArtifact defaultArtifact;
        const bool defaultLoaded = defaultStored
            && LoadTextureArtifact(defaultPath, defaultArtifact, error);

        std::vector<std::filesystem::path> artifactPaths;
        artifactPaths.push_back(defaultPath);
        bool artifactsStored = defaultLoaded;
        const auto addTexture = [&](std::string_view path, TextureRole role,
            TextureColorSpace colorSpace, std::array<u8, 4> pixel)
        {
            const std::string normalized = AssetRegistry::NormalizeSourcePath(path);
            const AssetHandle handle = registry.RegisterAsset(AssetType::Texture,
                normalized, std::filesystem::path(normalized).stem().string());
            TextureArtifact artifact;
            artifact.Asset = handle;
            artifact.SourcePath = normalized;
            artifact.Role = role;
            artifact.ColorSpace = colorSpace;
            artifact.TargetProfile = TextureTargetProfile::RGBAFallback;
            artifact.CookedFormat = colorSpace == TextureColorSpace::Srgb
                ? TextureCookedFormat::R8G8B8A8Srgb
                : TextureCookedFormat::R8G8B8A8Unorm;
            artifact.Mips = { { 1, 1, 0, 4 } };
            artifact.Payload.assign(pixel.begin(), pixel.end());
            const std::filesystem::path artifactPath = GetCookedTextureArtifactPath(
                handle, TextureTargetProfile::RGBAFallback);
            artifactPaths.push_back(artifactPath);
            artifactsStored = artifactsStored && handle != kInvalidAssetHandle
                && StoreTextureArtifact(artifactPath, artifact, error);
            return handle;
        };

        const AssetHandle normal = addTexture("Tests/Generated/BindingNormal.rgba8",
            TextureRole::Normal, TextureColorSpace::Linear, {{ 128, 128, 255, 255 }});
        const AssetHandle orm = addTexture("Tests/Generated/BindingOrm.rgba8",
            TextureRole::Orm, TextureColorSpace::Linear, {{ 255, 128, 0, 255 }});
        const AssetHandle emissive = addTexture("Tests/Generated/BindingEmissive.rgba8",
            TextureRole::Emissive, TextureColorSpace::Srgb, {{ 16, 32, 64, 255 }});
        const AssetHandle mask = addTexture("Tests/Generated/BindingMask.rgba8",
            TextureRole::Mask, TextureColorSpace::Linear, {{ 192, 64, 32, 255 }});

        MaterialAsset material;
        material.Name = "Complete Binding Set";
        material.Textures.BaseColor = baseColor;
        material.Textures.Normal = normal;
        material.Textures.Orm = orm;
        material.Textures.Emissive = emissive;
        material.Textures.Opacity = mask;
        material.Textures.CallistoControl = mask;
        material.Samplers.BaseColor = MaterialTextureSampler::LinearWrap;
        material.Samplers.Normal = MaterialTextureSampler::LinearClamp;
        material.Samplers.Orm = MaterialTextureSampler::PointWrap;
        material.Samplers.Emissive = MaterialTextureSampler::PointClamp;
        material.Samplers.Opacity = MaterialTextureSampler::LinearWrap;
        material.Samplers.CallistoControl = MaterialTextureSampler::PointClamp;

        const AssetHandle materialHandle = registry.RegisterAsset(AssetType::Material,
            "Tests/Generated/CompleteBindingSet.spiralmat", material.Name);
        const AssetHandle emptyMaterialHandle = registry.RegisterAsset(AssetType::Material,
            "Tests/Generated/EmptyBindingSet.spiralmat", "Empty Binding Set");
        const AssetHandle mismatchMaterialHandle = registry.RegisterAsset(AssetType::Material,
            "Tests/Generated/MismatchedBindingSet.spiralmat", "Mismatched Binding Set");
        MaterialAsset emptyMaterial;
        emptyMaterial.Name = "Empty Binding Set";
        MaterialAsset mismatchMaterial;
        mismatchMaterial.Name = "Mismatched Binding Set";
        mismatchMaterial.Textures.BaseColor = normal;
        MaterialLibrary materials;
        const bool materialsStored = materials.Set(materialHandle, material)
            && materials.Set(emptyMaterialHandle, emptyMaterial)
            && materials.Set(mismatchMaterialHandle, mismatchMaterial);
        Renderer::PublishArtifactResolvers(registry, materials);
        const Ref<const ArtifactResolverSnapshot> retainedResolver =
            Renderer::GetPublishedArtifactResolverSnapshot();
        const u64 retainedResolverGeneration =
            Renderer::GetPublishedArtifactResolverGeneration();

        MeshGpuCacheTestDevice device(902);
        device.SetFormatCapabilities({
            { Format::R8G8B8A8Unorm,
                FormatUsage::Sampled | FormatUsage::CopyDestination, 1 },
            { Format::R8G8B8A8UnormSrgb,
                FormatUsage::Sampled | FormatUsage::CopyDestination, 1 }
        });
        Scope<TextureRuntimePublication> runtime = artifactsStored && materialsStored
            ? TextureRuntimePublication::Create(device,
                TextureTargetProfile::RGBAFallback, 8, 10)
            : nullptr;
        MaterialTextureBindingSet bindings;
        const bool resolved = runtime
            && runtime->ResolveMaterialTextures(materialHandle, bindings, error);
        const TextureBindingHandle errorHandle = runtime
            ? runtime->GetErrorHandle() : TextureBindingHandle {};
        const auto isError = [errorHandle](TextureBindingHandle handle)
        {
            return handle.Index == errorHandle.Index
                && handle.Generation == errorHandle.Generation;
        };
        const TextureBindingView baseView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[0]) : TextureBindingView {};
        const TextureBindingView normalView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[1]) : TextureBindingView {};
        const TextureBindingView ormView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[2]) : TextureBindingView {};
        const TextureBindingView emissiveView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[3]) : TextureBindingView {};
        const TextureBindingView opacityView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[4]) : TextureBindingView {};
        const TextureBindingView controlView = resolved
            ? runtime->GetBindingTable()->Resolve(bindings.Handles[5]) : TextureBindingView {};
        const bool completeSet = resolved && bindings.DeclaredMask == 0x3fu
            && bindings.ErrorMask == 0u && error.empty()
            && bindings.CatalogGeneration == Renderer::GetPublishedArtifactResolverGeneration()
            && std::none_of(bindings.Handles.begin(), bindings.Handles.end(), isError)
            && baseView.TextureResource && normalView.TextureResource
            && ormView.TextureResource && emissiveView.TextureResource
            && opacityView.TextureResource && controlView.TextureResource
            && baseView.TextureResource->GetDescription().TextureFormat == Format::R8G8B8A8UnormSrgb
            && normalView.TextureResource->GetDescription().TextureFormat == Format::R8G8B8A8Unorm
            && ormView.TextureResource->GetDescription().TextureFormat == Format::R8G8B8A8Unorm
            && emissiveView.TextureResource->GetDescription().TextureFormat == Format::R8G8B8A8UnormSrgb
            && opacityView.TextureResource == controlView.TextureResource
            && bindings.Handles[4].Index != bindings.Handles[5].Index
            && baseView.Sampler == TextureSampler::LinearWrap
            && normalView.Sampler == TextureSampler::LinearClamp
            && ormView.Sampler == TextureSampler::PointWrap
            && emissiveView.Sampler == TextureSampler::PointClamp
            && opacityView.Sampler == TextureSampler::LinearWrap
            && controlView.Sampler == TextureSampler::PointClamp;
        MaterialLibrary editedMaterials = materials;
        MaterialAsset* editedMaterial = editedMaterials.Get(materialHandle);
        if (editedMaterial)
            editedMaterial->Roughness = 0.93f;
        Renderer::PublishArtifactResolvers(registry, editedMaterials);
        MaterialTextureBindingSet retainedBindings;
        MaterialTextureBindingSet editedBindings;
        const bool liveEditContinuity = runtime && retainedResolver
            && runtime->ResolveMaterialTextures(*retainedResolver,
                materialHandle, retainedBindings, error)
            && retainedBindings.CatalogGeneration == retainedResolverGeneration
            && retainedBindings.Material.Roughness == material.Roughness
            && runtime->ResolveMaterialTextures(
                materialHandle, editedBindings, error)
            && editedBindings.CatalogGeneration > retainedResolverGeneration
            && editedMaterial
            && editedBindings.Material.Roughness == editedMaterial->Roughness
            && std::equal(retainedBindings.Handles.begin(),
                retainedBindings.Handles.end(), editedBindings.Handles.begin(),
                [](TextureBindingHandle left, TextureBindingHandle right)
                {
                    return left.Index == right.Index
                        && left.Generation == right.Generation;
                });
        const bool defaultMipChain = defaultLoaded
            && defaultArtifact.Role == TextureRole::BaseColor
            && defaultArtifact.ColorSpace == TextureColorSpace::Srgb
            && defaultArtifact.CookedFormat == TextureCookedFormat::R8G8B8A8Srgb
            && defaultArtifact.Mips.size() == 7
            && defaultArtifact.Mips.back().Width == 1
            && defaultArtifact.Mips.back().Height == 1;

        MaterialTextureBindingSet emptyBindings;
        const bool semanticDefaults = runtime
            && runtime->ResolveMaterialTextures(emptyMaterialHandle, emptyBindings, error)
            && emptyBindings.DeclaredMask == 0u && emptyBindings.ErrorMask == 0u
            && std::all_of(emptyBindings.Handles.begin(), emptyBindings.Handles.end(), isError)
            && error.empty();
        MaterialTextureBindingSet mismatchBindings;
        const bool mismatchVisible = runtime
            && runtime->ResolveMaterialTextures(mismatchMaterialHandle, mismatchBindings, error)
            && mismatchBindings.DeclaredMask == 1u && mismatchBindings.ErrorMask == 1u
            && isError(mismatchBindings.Handles[0])
            && error.find("BaseColor") != std::string::npos;
        const MaterialTextureBindingSet preserved = bindings;
        const bool invalidTransactional = runtime
            && !runtime->ResolveMaterialTextures(kInvalidAssetHandle, bindings, error)
            && bindings.Material.Name == preserved.Material.Name
            && bindings.DeclaredMask == preserved.DeclaredMask
            && bindings.ErrorMask == preserved.ErrorMask
            && bindings.Handles[0].Index == preserved.Handles[0].Index
            && bindings.Handles[0].Generation == preserved.Handles[0].Generation;

        device.WaitIdle();
        if (runtime) runtime->ReleaseAfterDeviceIdle();
        Renderer::ClearArtifactResolvers();
        std::error_code filesystemError;
        for (const std::filesystem::path& path : artifactPaths)
            std::filesystem::remove(path, filesystemError);

        return Expect(fixtureIdentityIsolated,
                "the binding fixture cannot overwrite or delete the production default texture artifact")
            && Expect(defaultMipChain,
                "the binding fixture base color is a full-mip sRGB artifact from the normal import path")
            && Expect(completeSet,
                "material slots resolve exact role color-space sampler and shared-resource view identities")
            && Expect(liveEditContinuity,
                "an in-flight frame resolves its retained material catalog while the next live edit reuses unchanged texture views")
            && Expect(semanticDefaults && mismatchVisible,
                "unset slots remain semantic shader defaults while declared mismatches use the visible error resource")
            && Expect(invalidTransactional,
                "failed material binding resolution preserves the previously accepted complete binding set");
    }

    bool TestImmutableMaterialCatalogPublication()
    {
        using namespace Engine;

        AssetRegistry registry;
        const std::string materialSource = AssetRegistry::NormalizeSourcePath(
            "Assets/Materials/PublishedMaterial.spiralmat");
        const AssetHandle materialHandle = registry.RegisterAsset(
            AssetType::Material, materialSource, "Published Material");
        const AssetHandle textureHandle = registry.RegisterAsset(
            AssetType::Texture, "Assets/Textures/PublishedBase.ktx2", "Published Base");
        MaterialAsset material;
        material.Name = "Published Material";
        material.BaseColor = { 0.2f, 0.4f, 0.8f };
        material.Roughness = 0.27f;
        material.Textures.BaseColor = textureHandle;
        MaterialLibrary materials;
        const bool stored = materials.Set(materialHandle, material);

        Renderer::PublishArtifactResolvers(registry, materials);
        const u64 initialPublishedGeneration = Renderer::GetPublishedArtifactResolverGeneration();
        MaterialAsset resolved;
        u64 resolvedGeneration = 0;
        std::string error;
        const bool initialResolved = stored
            && Renderer::ResolvePublishedMaterialAsset(
                materialHandle, resolved, resolvedGeneration, error)
            && resolvedGeneration == initialPublishedGeneration
            && resolved.Name == material.Name
            && resolved.Textures.BaseColor == textureHandle
            && std::abs(resolved.Roughness - material.Roughness) < 0.0001f;

        MaterialAsset* mutableMaterial = materials.Get(materialHandle);
        if (mutableMaterial)
            mutableMaterial->Roughness = 0.91f;
        registry.RemoveAsset(materialHandle);
        MaterialAsset immutableResolved;
        u64 immutableGeneration = 0;
        const bool immutableSnapshot = Renderer::ResolvePublishedMaterialAsset(
                materialHandle, immutableResolved, immutableGeneration, error)
            && immutableGeneration == initialPublishedGeneration
            && std::abs(immutableResolved.Roughness - material.Roughness) < 0.0001f;

        Renderer::PublishArtifactResolvers(registry, materials);
        const MaterialAsset preserved = immutableResolved;
        u64 missingGeneration = 0;
        const bool missingRegistryRejected = !Renderer::ResolvePublishedMaterialAsset(
                materialHandle, immutableResolved, missingGeneration, error)
            && missingGeneration > initialPublishedGeneration
            && immutableResolved.Name == preserved.Name
            && std::abs(immutableResolved.Roughness - preserved.Roughness) < 0.0001f;

        const AssetHandle restoredHandle = registry.RegisterAsset(
            AssetType::Material, materialSource, "Published Material");
        MaterialLibrary emptyMaterials;
        Renderer::PublishArtifactResolvers(registry, emptyMaterials);
        u64 emptyGeneration = 0;
        const bool missingContentRejected = restoredHandle == materialHandle
            && !Renderer::ResolvePublishedMaterialAsset(
                materialHandle, immutableResolved, emptyGeneration, error)
            && emptyGeneration > missingGeneration
            && immutableResolved.Name == preserved.Name;

        MaterialAsset wrongTypeMaterial = material;
        wrongTypeMaterial.Name = "Wrong Type";
        materials.Set(textureHandle, wrongTypeMaterial);
        Renderer::PublishArtifactResolvers(registry, materials);
        u64 wrongTypeGeneration = 0;
        const bool wrongTypeRejected = !Renderer::ResolvePublishedMaterialAsset(
                textureHandle, immutableResolved, wrongTypeGeneration, error)
            && wrongTypeGeneration > emptyGeneration
            && immutableResolved.Name == preserved.Name;
        MaterialAsset updated;
        u64 updatedGeneration = 0;
        const bool updatedResolved = Renderer::ResolvePublishedMaterialAsset(
                materialHandle, updated, updatedGeneration, error)
            && updatedGeneration == wrongTypeGeneration
            && std::abs(updated.Roughness - 0.91f) < 0.0001f;

        Renderer::ClearArtifactResolvers();
        const MaterialAsset beforeClear = updated;
        u64 clearedGeneration = 0;
        const bool clearRejected = !Renderer::ResolvePublishedMaterialAsset(
                materialHandle, updated, clearedGeneration, error)
            && clearedGeneration > updatedGeneration
            && updated.Name == beforeClear.Name
            && std::abs(updated.Roughness - beforeClear.Roughness) < 0.0001f;

        return Expect(initialResolved && immutableSnapshot,
                "material resolution reads one immutable registry and library generation")
            && Expect(missingRegistryRejected && missingContentRejected && wrongTypeRejected,
                "material resolution requires matching registry type and library content without mutating caller output")
            && Expect(updatedResolved && clearRejected,
                "material catalog replacement publishes the complete new generation and explicit clear rejects transactionally");
    }

    bool TestMaterialSamplerSchemaMigration()
    {
        using namespace Engine;

        const std::filesystem::path schemaTwoPath
            = std::filesystem::temp_directory_path() / "spiral-material-sampler-v2.spiralmat";
        const std::filesystem::path legacyPath
            = std::filesystem::temp_directory_path() / "spiral-material-sampler-v1.spiralmat";
        const std::filesystem::path malformedPath
            = std::filesystem::temp_directory_path() / "spiral-material-sampler-malformed.spiralmat";
        std::error_code filesystemError;
        std::filesystem::remove(schemaTwoPath, filesystemError);
        std::filesystem::remove(legacyPath, filesystemError);
        std::filesystem::remove(malformedPath, filesystemError);

        MaterialAsset material;
        material.Name = "Sampler Schema";
        material.Samplers.BaseColor = MaterialTextureSampler::LinearClamp;
        material.Samplers.Normal = MaterialTextureSampler::PointWrap;
        material.Samplers.Orm = MaterialTextureSampler::PointClamp;
        material.Samplers.Emissive = MaterialTextureSampler::LinearWrap;
        material.Samplers.Opacity = MaterialTextureSampler::PointClamp;
        material.Samplers.CallistoControl = MaterialTextureSampler::LinearClamp;
        MaterialAsset loaded;
        const bool schemaTwoRoundTrip = material.SaveToFile(schemaTwoPath)
            && MaterialAsset::LoadFromFile(schemaTwoPath, loaded)
            && loaded.Name == material.Name
            && loaded.Samplers.BaseColor == MaterialTextureSampler::LinearClamp
            && loaded.Samplers.Normal == MaterialTextureSampler::PointWrap
            && loaded.Samplers.Orm == MaterialTextureSampler::PointClamp
            && loaded.Samplers.Emissive == MaterialTextureSampler::LinearWrap
            && loaded.Samplers.Opacity == MaterialTextureSampler::PointClamp
            && loaded.Samplers.CallistoControl == MaterialTextureSampler::LinearClamp;
        std::ifstream schemaTwoInput(schemaTwoPath);
        const std::string schemaTwoText(
            (std::istreambuf_iterator<char>(schemaTwoInput)), std::istreambuf_iterator<char>());
        const bool schemaTwoDeclared = schemaTwoText.starts_with("SpiralMaterial 2\n")
            && schemaTwoText.find("Sampler BaseColor LinearClamp") != std::string::npos
            && schemaTwoText.find("Sampler Normal PointWrap") != std::string::npos;

        {
            std::ofstream legacy(legacyPath, std::ios::trunc);
            legacy << "SpiralMaterial 1\nName \"Legacy Samplers\"\nTexture BaseColor 0\n";
        }
        MaterialAsset legacyLoaded;
        const bool legacyMigrated = MaterialAsset::LoadFromFile(legacyPath, legacyLoaded)
            && legacyLoaded.Name == "Legacy Samplers"
            && legacyLoaded.Samplers.BaseColor == MaterialTextureSampler::LinearWrap
            && legacyLoaded.Samplers.Normal == MaterialTextureSampler::LinearWrap
            && legacyLoaded.Samplers.Orm == MaterialTextureSampler::LinearWrap
            && legacyLoaded.Samplers.Emissive == MaterialTextureSampler::LinearWrap
            && legacyLoaded.Samplers.Opacity == MaterialTextureSampler::LinearWrap
            && legacyLoaded.Samplers.CallistoControl == MaterialTextureSampler::LinearWrap;

        const std::array<std::string, 4> malformedSchemas {{
            "SpiralMaterial 2\nSampler BaseColor LinearWrap\nSampler Normal PointWrap\n"
                "Sampler Orm PointClamp\nSampler Emissive LinearWrap\nSampler Opacity PointClamp\n",
            "SpiralMaterial 2\nSampler BaseColor LinearWrap\nSampler BaseColor PointClamp\n"
                "Sampler Normal PointWrap\nSampler Orm PointClamp\nSampler Emissive LinearWrap\n"
                "Sampler Opacity PointClamp\nSampler CallistoControl LinearClamp\n",
            "SpiralMaterial 2\nSampler BaseColor LinearWrap\nSampler Normal PointWrap\n"
                "Sampler Orm PointClamp\nSampler Emissive LinearWrap\nSampler Opacity PointClamp\n"
                "Sampler CallistoControl LinearClamp\nSampler ClearCoat LinearWrap\n",
            "SpiralMaterial 2\nSampler BaseColor LinearWrap\nSampler Normal PointWrap\n"
                "Sampler Orm PointClamp\nSampler Emissive LinearWrap\nSampler Opacity PointClamp\n"
                "Sampler CallistoControl TrilinearMirror\n"
        }};
        bool malformedRejected = true;
        for (const std::string& malformedSchema : malformedSchemas)
        {
            std::ofstream malformed(malformedPath, std::ios::trunc);
            malformed << malformedSchema;
            malformed.close();
            MaterialAsset preserved = material;
            malformedRejected = malformedRejected
                && !MaterialAsset::LoadFromFile(malformedPath, preserved)
                && preserved.Name == material.Name
                && preserved.Samplers.BaseColor == material.Samplers.BaseColor;
        }
        MaterialTextureSampler parsed = MaterialTextureSampler::PointWrap;
        malformedRejected = malformedRejected
            && !TryParseMaterialTextureSampler("TrilinearMirror", parsed)
            && parsed == MaterialTextureSampler::PointWrap;

        std::filesystem::remove(schemaTwoPath, filesystemError);
        std::filesystem::remove(legacyPath, filesystemError);
        std::filesystem::remove(malformedPath, filesystemError);
        return Expect(schemaTwoRoundTrip && schemaTwoDeclared,
                "material schema 2 round-trips one explicit backend-neutral sampler per texture slot")
            && Expect(legacyMigrated,
                "material schema 1 migrates every sampler to the former effective LinearWrap behavior")
            && Expect(malformedRejected,
                "missing duplicate unknown-slot and unknown-mode sampler declarations reject transactionally");
    }

    bool TestMaterialSurfaceValidationIsTransactional()
    {
        using namespace Engine;
        MaterialAsset material;
        material.Name = "Surface Validation Sentinel";
        material.EmissiveColor = { 2.0f, 3.0f, 4.0f };
        material.EmissiveStrength = 5.0f;
        material.Textures.BaseColor = 71;
        material.Samplers.BaseColor = MaterialTextureSampler::PointClamp;
        const MaterialSurface original = GetMaterialSurface(material);
        const MaterialSurface accepted { { 0.0f, 0.5f, 1.0f }, 1.0f, 0.0f };
        const bool acceptedExactly = TrySetMaterialSurface(material, accepted)
            && GetMaterialSurface(material) == accepted
            && material.Name == "Surface Validation Sentinel"
            && material.EmissiveColor.X == 2.0f
            && material.EmissiveStrength == 5.0f
            && material.Textures.BaseColor == 71
            && material.Samplers.BaseColor == MaterialTextureSampler::PointClamp
            && IsValidMaterialAssetValues(material);

        const auto rejectedWithoutMutation = [&material](MaterialSurface candidate)
        {
            const MaterialSurface before = GetMaterialSurface(material);
            return !TrySetMaterialSurface(material, candidate)
                && GetMaterialSurface(material) == before;
        };
        MaterialSurface invalid = accepted;
        invalid.BaseColor.X = std::numeric_limits<float>::quiet_NaN();
        const bool nanRejected = rejectedWithoutMutation(invalid);
        invalid = accepted;
        invalid.Metallic = std::numeric_limits<float>::infinity();
        const bool infinityRejected = rejectedWithoutMutation(invalid);
        invalid = accepted;
        invalid.BaseColor.Z = 1.0001f;
        const bool colorRangeRejected = rejectedWithoutMutation(invalid);
        invalid = accepted;
        invalid.Roughness = -0.0001f;
        const bool factorRangeRejected = rejectedWithoutMutation(invalid);

        MaterialAsset invalidWhole = material;
        invalidWhole.EmissiveStrength = std::numeric_limits<float>::infinity();
        const bool nonfiniteWholeRejected = !IsValidMaterialAssetValues(invalidWhole);
        invalidWhole = material;
        invalidWhole.NormalScale = 4.001f;
        const bool rangeWholeRejected = !IsValidMaterialAssetValues(invalidWhole);
        invalidWhole = material;
        invalidWhole.AlphaMode = static_cast<MaterialAlphaMode>(99);
        const bool enumWholeRejected = !IsValidMaterialAssetValues(invalidWhole);
        invalidWhole = material;
        invalidWhole.Samplers.Orm = static_cast<MaterialTextureSampler>(99);
        const bool samplerWholeRejected = !IsValidMaterialAssetValues(invalidWhole);

        material = {};
        return Expect(acceptedExactly,
                "material surface accepts exact inclusive bounds without changing unrelated fields")
            && Expect(nanRejected && infinityRejected && colorRangeRejected
                    && factorRangeRejected,
                "material surface rejects nonfinite and out-of-range updates transactionally")
            && Expect(nonfiniteWholeRejected && rangeWholeRejected
                    && enumWholeRejected && samplerWholeRejected,
                "full material publication validation rejects invalid numeric and enum state")
            && Expect(GetMaterialSurface(material) == original,
                "default material retains the canonical surface baseline");
    }

    bool TestMeshArtifactValidationAndResolution()
    {
        using namespace Engine;
        const std::filesystem::path path = TestFilePath("mesh-artifact.spiralmesh");
        std::error_code filesystemError;
        std::filesystem::remove(path, filesystemError);

        MeshArtifact artifact;
        artifact.Asset = 17;
        artifact.SourcePath = "Assets/Test Triangle.gltf";
        MeshArtifactVertex first;
        first.Position[0] = 0.0f;
        first.Position[1] = 0.0f;
        first.Position[2] = 0.0f;
        first.Color[0] = 1.0f;
        first.Normal[2] = 1.0f;
        MeshArtifactVertex second;
        second.Position[0] = 1.0f;
        second.Position[1] = 0.0f;
        second.Position[2] = 0.0f;
        second.Color[1] = 1.0f;
        second.Normal[2] = 1.0f;
        second.UV[0] = 1.0f;
        MeshArtifactVertex third;
        third.Position[0] = 0.0f;
        third.Position[1] = 1.0f;
        third.Position[2] = 0.0f;
        third.Color[2] = 1.0f;
        third.Normal[2] = 1.0f;
        third.UV[1] = 1.0f;
        for (MeshArtifactVertex* vertex : { &first, &second, &third })
            vertex->Tangent[0] = vertex->Tangent[3] = 1.0f;
        artifact.Vertices = { first, second, third };
        artifact.Indices = { 0, 1, 2 };
        artifact.Primitives = { { 0, 0, 0, sizeof(MeshArtifactVertex) * 3ull, 0, sizeof(u32) * 3ull } };
        std::string error;
        MeshArtifact defaultSceneArtifact;
        const bool defaultSceneArtifactValid = CreateDefaultSceneMeshArtifact(91, defaultSceneArtifact, error)
            && defaultSceneArtifact.Asset == 91
            && defaultSceneArtifact.SourcePath == GetDefaultSceneMeshSourcePath()
            && defaultSceneArtifact.Vertices.size() == 24 && defaultSceneArtifact.Indices.size() == 36
            && defaultSceneArtifact.Primitives.size() == 1
            && defaultSceneArtifact.Primitives.front().VertexByteSize == sizeof(MeshArtifactVertex) * 24ull
            && defaultSceneArtifact.Primitives.front().IndexByteSize == sizeof(u32) * 36ull
            && std::all_of(defaultSceneArtifact.Vertices.begin(), defaultSceneArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                {
                    const float lengthSquared = vertex.Normal[0] * vertex.Normal[0]
                        + vertex.Normal[1] * vertex.Normal[1] + vertex.Normal[2] * vertex.Normal[2];
                    return std::isfinite(lengthSquared) && std::abs(lengthSquared - 1.0f) < 0.0001f;
                });
        const MeshArtifact defaultScenePreserved = defaultSceneArtifact;
        const bool invalidDefaultHandleRejected = !CreateDefaultSceneMeshArtifact(kInvalidAssetHandle, defaultSceneArtifact, error)
            && defaultSceneArtifact.Asset == defaultScenePreserved.Asset && defaultSceneArtifact.Indices == defaultScenePreserved.Indices;
        MeshArtifact loaded;
        const bool storedAndLoaded = StoreMeshArtifact(path, artifact, error) && LoadMeshArtifact(path, loaded, error);
        const bool primitiveRoundTrip = loaded.Primitives.size() == 1
            && loaded.Primitives.front().SourceMeshIndex == 0 && loaded.Primitives.front().SourcePrimitiveIndex == 0
            && loaded.Primitives.front().VertexByteOffset == 0 && loaded.Primitives.front().VertexByteSize == sizeof(MeshArtifactVertex) * 3ull
            && loaded.Primitives.front().IndexByteOffset == 0 && loaded.Primitives.front().IndexByteSize == sizeof(u32) * 3ull;
        const bool roundTrip = storedAndLoaded
            && loaded.Asset == artifact.Asset && loaded.SourcePath == artifact.SourcePath
            && loaded.Vertices.size() == 3 && loaded.Indices == artifact.Indices && primitiveRoundTrip
            && loaded.Vertices[0].Normal[2] == 1.0f;

        const std::filesystem::path legacyPath = TestFilePath("mesh-artifact-v1.spiralmesh");
        {
            std::ofstream legacy(legacyPath, std::ios::out | std::ios::trunc);
            legacy << "SpiralMeshArtifact 1\nSource \"Assets/Legacy Triangle.gltf\"\nMeshAsset 18\n"
                << "VertexLayout PositionColorUV32F\nVertexStrideBytes 32\nVertexCount 3\n"
                << "IndexFormat UInt32\nIndexStrideBytes 4\nIndexCount 3\nPrimitiveCount 1\n"
                << "Primitive 0 0 0 96 0 12\nVertices\n"
                << "0 0 0 1 1 1 0 0\n1 0 0 1 1 1 1 0\n0 1 0 1 1 1 0 1\n"
                << "Indices\n0\n1\n2\nEnd\n";
        }
        MeshArtifact migrated = loaded;
        const bool legacyMigrated = LoadMeshArtifact(legacyPath, migrated, error)
            && migrated.Asset == 18 && migrated.Vertices.size() == 3
            && migrated.Primitives[0].VertexByteSize == sizeof(MeshArtifactVertex) * 3ull
            && migrated.Vertices[0].Normal[0] == 0.0f
            && migrated.Vertices[0].Normal[1] == 0.0f
            && migrated.Vertices[0].Normal[2] == 1.0f;

        const MeshArtifact preserved = loaded;
        {
            std::ofstream malformed(path, std::ios::out | std::ios::trunc);
            malformed << "SpiralMeshArtifact 1\nSource \\\"bad\\\"\n";
        }
        const bool malformedRejected = !LoadMeshArtifact(path, loaded, error) && loaded.Asset == preserved.Asset
            && loaded.Indices == preserved.Indices;

        MeshArtifact invalid = artifact;
        invalid.Indices = { 0, 1, 3 };
        const bool invalidRejected = !ValidateMeshArtifact(invalid, error);
        MeshArtifact invalidNormal = artifact;
        invalidNormal.Vertices[1].Normal[2] = std::numeric_limits<float>::quiet_NaN();
        const MeshArtifact invalidNormalPreserved = loaded;
        const bool invalidNormalRejected = !ValidateMeshArtifact(invalidNormal, error)
            && !StoreMeshArtifact(path, invalidNormal, error)
            && loaded.Asset == invalidNormalPreserved.Asset
            && loaded.Vertices[0].Normal[2] == invalidNormalPreserved.Vertices[0].Normal[2];
        const auto ensureRejectsAuthoredNormalsWithoutMutation = [&](MeshArtifact candidate)
        {
            const MeshArtifact before = candidate;
            const bool rejected = !EnsureMeshArtifactGeometricNormals(candidate, error);
            return rejected && candidate.Vertices.size() == before.Vertices.size()
                && std::memcmp(candidate.Vertices.data(), before.Vertices.data(),
                    candidate.Vertices.size() * sizeof(MeshArtifactVertex)) == 0;
        };
        MeshArtifact nonfiniteNan = artifact;
        nonfiniteNan.Vertices[0].Normal[0] = std::numeric_limits<float>::quiet_NaN();
        MeshArtifact nonfiniteInfinity = artifact;
        nonfiniteInfinity.Vertices[1].Normal[1] = std::numeric_limits<float>::infinity();
        MeshArtifact nonunit = artifact;
        nonunit.Vertices[2].Normal[2] = 2.0f;
        MeshArtifact mixedMissing = artifact;
        std::fill(std::begin(mixedMissing.Vertices[1].Normal), std::end(mixedMissing.Vertices[1].Normal), 0.0f);
        const bool authoredNormalPolicyRejected = ensureRejectsAuthoredNormalsWithoutMutation(nonfiniteNan)
            && ensureRejectsAuthoredNormalsWithoutMutation(nonfiniteInfinity)
            && ensureRejectsAuthoredNormalsWithoutMutation(nonunit)
            && ensureRejectsAuthoredNormalsWithoutMutation(mixedMissing);

        AssetRegistry registry;
        const AssetHandle registered = registry.RegisterAsset(AssetType::Mesh, artifact.SourcePath, "Triangle");
        MeshArtifact resolvedArtifact = artifact;
        resolvedArtifact.Asset = registered;
        const std::filesystem::path resolvedPath = GetCookedMeshArtifactPath(registered);
        std::filesystem::remove(resolvedPath, filesystemError);
        MeshArtifact resolved = preserved;
        const bool missingRejected = !ResolveMeshArtifact(registry, registered, resolved, error)
            && resolved.Asset == preserved.Asset && resolved.Indices == preserved.Indices;
        const bool resolvedSuccessfully = registered != kInvalidAssetHandle
            && StoreMeshArtifact(resolvedPath, resolvedArtifact, error)
            && ResolveMeshArtifact(registry, registered, resolved, error)
            && resolved.Asset == registered && resolved.SourcePath == artifact.SourcePath;
        Renderer::PublishMeshArtifactResolver(registry);
        MeshArtifact resolverResolved = preserved;
        const bool publishedResolverSucceeded = Renderer::ResolvePublishedMeshArtifact(registered, resolverResolved, error)
            && resolverResolved.Asset == registered;
        registry.RemoveAsset(registered);
        MeshArtifact retainedResolverResult = preserved;
        const bool immutableResolverRetainsPublishedCatalog = Renderer::ResolvePublishedMeshArtifact(
            registered, retainedResolverResult, error) && retainedResolverResult.Asset == registered;
        Renderer::PublishMeshArtifactResolver(registry);
        const MeshArtifact retainedOnFailure = retainedResolverResult;
        const bool replacementFailurePreservesCallerOutput = !Renderer::ResolvePublishedMeshArtifact(
            registered, retainedResolverResult, error) && retainedResolverResult.Asset == retainedOnFailure.Asset
            && retainedResolverResult.Indices == retainedOnFailure.Indices;
        resolvedArtifact.SourcePath = "Other.gltf";
        const bool provenanceRejected = StoreMeshArtifact(resolvedPath, resolvedArtifact, error)
            && !ResolveMeshArtifact(registry, registered, resolved, error)
            && resolved.Asset == registered;
        const AssetHandle texture = registry.RegisterAsset(AssetType::Texture, "Assets/Test.png", "Texture");
        const bool wrongTypeRejected = texture != kInvalidAssetHandle
            && !ResolveMeshArtifact(registry, texture, resolved, error) && resolved.Asset == registered;
        {
            std::ofstream unsupported(path, std::ios::out | std::ios::trunc);
            unsupported << "SpiralMeshArtifact 99\n";
        }
        const bool unsupportedRejected = !LoadMeshArtifact(path, loaded, error) && loaded.Asset == preserved.Asset;

        AssetRegistry defaultSceneRegistry;
        AssetHandle defaultSceneHandle = kInvalidAssetHandle;
        const bool defaultSceneStored = EnsureDefaultSceneMeshArtifact(defaultSceneRegistry, defaultSceneHandle, error);
        const std::filesystem::path defaultScenePath = GetCookedMeshArtifactPath(defaultSceneHandle);
        Renderer::PublishMeshArtifactResolver(defaultSceneRegistry);
        MeshArtifact defaultSceneResolved = preserved;
        const bool defaultScenePublished = defaultSceneStored
            && Renderer::ResolvePublishedMeshArtifact(defaultSceneHandle, defaultSceneResolved, error)
            && defaultSceneResolved.Asset == defaultSceneHandle
            && defaultSceneResolved.SourcePath == GetDefaultSceneMeshSourcePath()
            && defaultSceneResolved.Indices.size() == 36;

        std::filesystem::remove(path, filesystemError);
        std::filesystem::remove(legacyPath, filesystemError);
        std::filesystem::remove(resolvedPath, filesystemError);
        std::filesystem::remove(defaultScenePath, filesystemError);
        return Expect(defaultSceneArtifactValid && invalidDefaultHandleRejected && defaultScenePublished,
                "the default scene cube is one validated UInt32 cooked artifact with transactional construction")
            && Expect(roundTrip && legacyMigrated,
                "schema-2 mesh artifacts round trip and schema-1 geometry migrates deterministic winding normals")
            && Expect(malformedRejected && invalidRejected && invalidNormalRejected
                    && authoredNormalPolicyRejected && unsupportedRejected,
                "mesh artifact loading and public normal completion reject malformed nonfinite non-unit mixed and unsupported data transactionally")
            && Expect(missingRejected && resolvedSuccessfully && provenanceRejected && wrongTypeRejected,
                "mesh artifact resolution rejects missing wrong-type and mismatched provenance without partial publication")
            && Expect(publishedResolverSucceeded && immutableResolverRetainsPublishedCatalog && replacementFailurePreservesCallerOutput,
                "renderer-facing mesh resolution uses immutable registry publication and preserves caller output on failure");
    }

    bool TestGltfGeometricNormalImportPolicy()
    {
        using namespace Engine;
        const auto writeFixture = [](std::string_view name,
                                     const std::array<float, 9>& positions,
                                     const std::vector<float>& normals,
                                     std::string_view normalType,
                                     size_t normalCount)
        {
            const std::filesystem::path gltf = TestFilePath(std::string(name) + ".gltf");
            const std::filesystem::path binary = TestFilePath(std::string(name) + ".bin");
            {
                std::ofstream bytes(binary, std::ios::binary | std::ios::trunc);
                bytes.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
                if (!normals.empty())
                    bytes.write(reinterpret_cast<const char*>(normals.data()),
                        static_cast<std::streamsize>(normals.size() * sizeof(float)));
            }
            {
                std::ofstream json(gltf, std::ios::trunc);
                const size_t byteLength = sizeof(positions) + normals.size() * sizeof(float);
                json << "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"uri\":\""
                    << binary.filename().generic_string() << "\",\"byteLength\":" << byteLength << "}],"
                    << "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}";
                if (!normals.empty())
                    json << ",{\"buffer\":0,\"byteOffset\":36,\"byteLength\":"
                        << normals.size() * sizeof(float) << "}";
                json << "],\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,"
                    << "\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]}";
                if (!normals.empty())
                    json << ",{\"bufferView\":1,\"componentType\":5126,\"count\":" << normalCount
                        << ",\"type\":\"" << normalType << "\"}";
                json << "],\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0";
                if (!normals.empty()) json << ",\"NORMAL\":1";
                json << "},\"mode\":4}]}]}";
            }
            return std::pair { gltf, binary };
        };
        const auto writeQuantizedFixture = [](std::string_view name,
                                               int componentType,
                                               bool normalized,
                                               bool extensionUsed,
                                               bool extensionRequired,
                                               size_t byteStride,
                                               const std::vector<u8>& normalBytes)
        {
            const std::filesystem::path gltf = TestFilePath(std::string(name) + ".gltf");
            const std::filesystem::path binary = TestFilePath(std::string(name) + ".bin");
            const std::array<float, 9> positions {{ 0,0,0, 1,0,0, 0,1,0 }};
            {
                std::ofstream bytes(binary, std::ios::binary | std::ios::trunc);
                bytes.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
                bytes.write(reinterpret_cast<const char*>(normalBytes.data()),
                    static_cast<std::streamsize>(normalBytes.size()));
            }
            {
                std::ofstream json(gltf, std::ios::trunc);
                json << "{\"asset\":{\"version\":\"2.0\"}";
                if (extensionUsed)
                    json << ",\"extensionsUsed\":[\"KHR_mesh_quantization\"]";
                if (extensionRequired)
                    json << ",\"extensionsRequired\":[\"KHR_mesh_quantization\"]";
                json << ",\"buffers\":[{\"uri\":\"" << binary.filename().generic_string()
                    << "\",\"byteLength\":" << sizeof(positions) + normalBytes.size() << "}],"
                    << "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                    << "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":" << normalBytes.size()
                    << ",\"byteStride\":" << byteStride << "}],"
                    << "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,"
                    << "\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]},"
                    << "{\"bufferView\":1,\"componentType\":" << componentType
                    << ",\"count\":3,\"type\":\"VEC3\",\"normalized\":"
                    << (normalized ? "true" : "false") << "}],"
                    << "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1},\"mode\":4}]}]}";
            }
            return std::pair { gltf, binary };
        };

        const std::array<float, 9> triangle {{ 0,0,0, 1,0,0, 0,1,0 }};
        const std::array<float, 9> clockwiseTriangle {{ 0,0,0, 0,1,0, 1,0,0 }};
        const std::array<float, 9> degenerate {{ 0,0,0, 1,0,0, 2,0,0 }};
        const auto authoredFiles = writeFixture("gltf-authored-normal", triangle,
            { 0,1,0, 0,1,0, 0,1,0 }, "VEC3", 3);
        const auto fallbackFiles = writeFixture("gltf-fallback-normal", triangle, {}, "VEC3", 0);
        const auto clockwiseFiles = writeFixture("gltf-clockwise-fallback-normal", clockwiseTriangle, {}, "VEC3", 0);
        const auto malformedFiles = writeFixture("gltf-malformed-normal", triangle,
            { 0,1, 0,1, 0,1 }, "VEC3", 2);
        const auto malformedTypeFiles = writeFixture("gltf-malformed-normal-type", triangle,
            { 0,1,0, 0,1,0, 0,1,0 }, "VEC2", 3);
        const auto nonfiniteFiles = writeFixture("gltf-nonfinite-normal", triangle,
            { 0,std::numeric_limits<float>::infinity(),0, 0,1,0, 0,1,0 }, "VEC3", 3);
        const auto degenerateFiles = writeFixture("gltf-degenerate-normal", degenerate, {}, "VEC3", 0);
        const std::vector<u8> signedByteNormals {
            127,0,0,0, 127,0,0,0, 127,0,0,0
        };
        const std::vector<u8> signedShortNormals {
            0,0, 0,128, 0,0, 0,0,
            0,0, 0,128, 0,0, 0,0,
            0,0, 0,128, 0,0, 0,0
        };
        const auto quantizedByteFiles = writeQuantizedFixture("gltf-quantized-byte-normal",
            5120, true, true, true, 4, signedByteNormals);
        const auto quantizedShortFiles = writeQuantizedFixture("gltf-quantized-short-normal",
            5122, true, true, true, 8, signedShortNormals);
        const auto quantizedMissingExtensionFiles = writeQuantizedFixture("gltf-quantized-missing-extension",
            5120, true, false, false, 4, signedByteNormals);
        const auto quantizedOptionalExtensionFiles = writeQuantizedFixture("gltf-quantized-optional-extension",
            5120, true, true, false, 4, signedByteNormals);
        const auto quantizedRequiredOnlyFiles = writeQuantizedFixture("gltf-quantized-required-only",
            5120, true, false, true, 4, signedByteNormals);
        const auto unsignedQuantizedFiles = writeQuantizedFixture("gltf-unsigned-quantized-normal",
            5121, true, true, true, 4, signedByteNormals);
        const auto unnormalizedQuantizedFiles = writeQuantizedFixture("gltf-unnormalized-quantized-normal",
            5120, false, true, true, 4, signedByteNormals);

        AssetRegistry registry;
        registry.SetCookedArtifactBasePath("output/tests/gltf-imports");
        const GltfImportResult authored = GltfImporter::Import(authoredFiles.first, registry);
        MeshArtifact authoredArtifact;
        std::string error;
        const bool authoredPreserved = authored.Succeeded
            && ResolveMeshArtifact(registry, authored.MeshAsset, authoredArtifact, error)
            && authoredArtifact.Vertices.size() == 3
            && std::all_of(authoredArtifact.Vertices.begin(), authoredArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                { return vertex.Normal[0] == 0.0f && vertex.Normal[1] == 1.0f && vertex.Normal[2] == 0.0f; });
        const GltfImportResult fallback = GltfImporter::Import(fallbackFiles.first, registry);
        MeshArtifact fallbackArtifact;
        const bool windingFallback = fallback.Succeeded
            && ResolveMeshArtifact(registry, fallback.MeshAsset, fallbackArtifact, error)
            && fallbackArtifact.Vertices.size() == 3
            && std::all_of(fallbackArtifact.Vertices.begin(), fallbackArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                { return vertex.Normal[0] == 0.0f && vertex.Normal[1] == 0.0f && vertex.Normal[2] == 1.0f; });
        const GltfImportResult clockwise = GltfImporter::Import(clockwiseFiles.first, registry);
        MeshArtifact clockwiseArtifact;
        const bool oppositeWindingFallback = clockwise.Succeeded
            && ResolveMeshArtifact(registry, clockwise.MeshAsset, clockwiseArtifact, error)
            && clockwiseArtifact.Vertices.size() == 3
            && std::all_of(clockwiseArtifact.Vertices.begin(), clockwiseArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                { return vertex.Normal[0] == 0.0f && vertex.Normal[1] == 0.0f && vertex.Normal[2] == -1.0f; });

        const GltfImportResult quantizedByte = GltfImporter::Import(quantizedByteFiles.first, registry);
        MeshArtifact quantizedByteArtifact;
        const bool signedByteConverted = quantizedByte.Succeeded
            && ResolveMeshArtifact(registry, quantizedByte.MeshAsset, quantizedByteArtifact, error)
            && std::all_of(quantizedByteArtifact.Vertices.begin(), quantizedByteArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                { return vertex.Normal[0] == -1.0f && vertex.Normal[1] == 0.0f && vertex.Normal[2] == 0.0f; });
        const GltfImportResult quantizedShort = GltfImporter::Import(quantizedShortFiles.first, registry);
        MeshArtifact quantizedShortArtifact;
        const bool signedShortConverted = quantizedShort.Succeeded
            && ResolveMeshArtifact(registry, quantizedShort.MeshAsset, quantizedShortArtifact, error)
            && std::all_of(quantizedShortArtifact.Vertices.begin(), quantizedShortArtifact.Vertices.end(),
                [](const MeshArtifactVertex& vertex)
                { return vertex.Normal[0] == 0.0f && vertex.Normal[1] == -1.0f && vertex.Normal[2] == 0.0f; });

        const GltfImportResult malformed = GltfImporter::Import(malformedFiles.first, registry);
        const GltfImportResult malformedType = GltfImporter::Import(malformedTypeFiles.first, registry);
        const GltfImportResult nonfinite = GltfImporter::Import(nonfiniteFiles.first, registry);
        const GltfImportResult degenerateResult = GltfImporter::Import(degenerateFiles.first, registry);
        const GltfImportResult quantizedMissingExtension = GltfImporter::Import(
            quantizedMissingExtensionFiles.first, registry);
        const GltfImportResult quantizedOptionalExtension = GltfImporter::Import(
            quantizedOptionalExtensionFiles.first, registry);
        const GltfImportResult quantizedRequiredOnly = GltfImporter::Import(
            quantizedRequiredOnlyFiles.first, registry);
        const GltfImportResult unsignedQuantized = GltfImporter::Import(unsignedQuantizedFiles.first, registry);
        const GltfImportResult unnormalizedQuantized = GltfImporter::Import(
            unnormalizedQuantizedFiles.first, registry);
        const bool failuresTransactional = !malformed.Succeeded && !malformedType.Succeeded
            && !nonfinite.Succeeded && !degenerateResult.Succeeded
            && !quantizedMissingExtension.Succeeded && !quantizedOptionalExtension.Succeeded
            && !quantizedRequiredOnly.Succeeded && !unsignedQuantized.Succeeded
            && !unnormalizedQuantized.Succeeded
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(malformedFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(malformedTypeFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(nonfiniteFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(degenerateFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(quantizedMissingExtensionFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(quantizedOptionalExtensionFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(quantizedRequiredOnlyFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(unsignedQuantizedFiles.first.generic_string())) == kInvalidAssetHandle
            && registry.FindAssetByPath(AssetType::Mesh,
                AssetRegistry::NormalizeSourcePath(unnormalizedQuantizedFiles.first.generic_string())) == kInvalidAssetHandle
            && authored.Succeeded && fallback.Succeeded && clockwise.Succeeded
            && signedByteConverted && signedShortConverted;

        std::error_code filesystemError;
        std::filesystem::remove_all("output/tests/gltf-imports", filesystemError);
        for (const auto& files : { authoredFiles, fallbackFiles, clockwiseFiles, malformedFiles,
                 malformedTypeFiles, nonfiniteFiles, degenerateFiles, quantizedByteFiles,
                 quantizedShortFiles, quantizedMissingExtensionFiles, quantizedOptionalExtensionFiles,
                 quantizedRequiredOnlyFiles, unsignedQuantizedFiles, unnormalizedQuantizedFiles })
        {
            std::filesystem::remove(files.first, filesystemError);
            std::filesystem::remove(files.second, filesystemError);
        }
        if (authored.Succeeded)
            std::filesystem::remove(authored.CookedPath, filesystemError);
        if (fallback.Succeeded)
            std::filesystem::remove(fallback.CookedPath, filesystemError);
        if (clockwise.Succeeded)
            std::filesystem::remove(clockwise.CookedPath, filesystemError);
        if (quantizedByte.Succeeded)
            std::filesystem::remove(quantizedByte.CookedPath, filesystemError);
        if (quantizedShort.Succeeded)
            std::filesystem::remove(quantizedShort.CookedPath, filesystemError);
        return Expect(authoredPreserved, "valid authored glTF NORMAL values survive cooking")
            && Expect(signedByteConverted && signedShortConverted,
                "KHR_mesh_quantization normalized signed BYTE and SHORT NORMAL accessors convert exactly")
            && Expect(windingFallback && oppositeWindingFallback,
                "missing NORMAL data derives deterministic opposite normals for counter-clockwise and clockwise winding")
            && Expect(failuresTransactional,
                "malformed, non-finite, illegal quantized NORMAL and degenerate fallback inputs publish no partial result");
    }

    bool TestTextureArtifactFallbackCooking()
    {
        using namespace Engine;
        AssetRegistry registry;
        NormalizedTextureSource source;
        source.SourcePath = "Assets/Textures/Checker.raw";
        source.Role = TextureRole::BaseColor;
        source.ColorSpace = TextureColorSpace::Srgb;
        source.Width = 2;
        source.Height = 2;
        source.Mips = { { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 } };
        source.MipPolicy = TextureMipPolicy::CompleteMissing;
        TextureArtifact cooked;
        std::string error;
        const bool cookedFallback = TextureImporter::CookNormalizedRgba8(source, registry, TextureTargetProfile::RGBAFallback, cooked, error)
            && cooked.Asset != kInvalidAssetHandle && cooked.Mips.size() == 2 && cooked.Payload.size() == 20
            && cooked.Payload[16] == 188 && cooked.Payload[17] == 188 && cooked.Payload[18] == 188 && cooked.Payload[19] == 255
            && cooked.CookedFormat == TextureCookedFormat::R8G8B8A8Srgb;
        TextureArtifact resolved;
        const bool resolvedFallback = cookedFallback && ResolveTextureArtifact(registry, cooked.Asset, resolved, error)
            && resolved.Payload == cooked.Payload && resolved.Mips[1].ByteOffset == 16 && resolved.Mips[1].ByteSize == 4;

        AssetRegistry publishedRegistry = registry;
        Renderer::PublishArtifactResolvers(publishedRegistry);
        TextureArtifact publishedResolved;
        const bool publishedTextureResolved = Renderer::ResolvePublishedTextureArtifact(
            cooked.Asset, publishedResolved, error) && publishedResolved.Payload == cooked.Payload;
        publishedRegistry.RemoveAsset(cooked.Asset);
        TextureArtifact immutableResolved;
        const bool immutableCatalogRetained = Renderer::ResolvePublishedTextureArtifact(
            cooked.Asset, immutableResolved, error) && immutableResolved.Payload == cooked.Payload;
        Renderer::PublishArtifactResolvers(publishedRegistry);
        const TextureArtifact retainedAfterReplacement = immutableResolved;
        const bool missingCatalogEntryRejected = !Renderer::ResolvePublishedTextureArtifact(
            cooked.Asset, immutableResolved, error) && immutableResolved.Payload == retainedAfterReplacement.Payload;
        Renderer::PublishArtifactResolvers(registry);

        const TextureArtifact preserved = resolved;
        NormalizedTextureSource normal = source;
        normal.SourcePath = "Assets/Textures/Normal.raw";
        normal.Role = TextureRole::Normal;
        normal.ColorSpace = TextureColorSpace::Srgb;
        const bool roleColorRejected = !TextureImporter::CookNormalizedRgba8(normal, registry, TextureTargetProfile::RGBAFallback, resolved, error)
            && resolved.Payload == preserved.Payload;
        NormalizedTextureSource invalidRole = source;
        invalidRole.SourcePath = "Assets/Textures/InvalidRole.raw";
        invalidRole.Role = static_cast<TextureRole>(255);
        const bool invalidEnumRejected = !TextureImporter::CookNormalizedRgba8(
            invalidRole, registry, TextureTargetProfile::RGBAFallback, resolved, error)
            && resolved.Payload == preserved.Payload;
        const bool compressedProfilesRejected = !TextureImporter::CookNormalizedRgba8(source, registry, TextureTargetProfile::DesktopBC, resolved, error)
            && !TextureImporter::CookNormalizedRgba8(source, registry, TextureTargetProfile::Astc, resolved, error)
            && resolved.Payload == preserved.Payload;

        const std::filesystem::path path = GetCookedTextureArtifactPath(
            cooked.Asset, TextureTargetProfile::RGBAFallback);
        {
            std::ofstream corrupt(path, std::ios::binary | std::ios::trunc);
            corrupt << "SpiralTextureArtifact 1\nSource \"bad\"\n";
        }
        const bool corruptionRejected = !LoadTextureArtifact(path, resolved, error) && resolved.Payload == preserved.Payload;
        const bool restored = StoreTextureArtifact(path, cooked, error) && ResolveTextureArtifact(registry, cooked.Asset, resolved, error);
        {
            std::ofstream trailing(path, std::ios::binary | std::ios::app);
            trailing.put('!');
        }
        const bool trailingRejected = !LoadTextureArtifact(path, resolved, error) && resolved.Payload == preserved.Payload;
        TextureArtifact mismatched = cooked;
        mismatched.SourcePath = "Assets/Textures/Other.raw";
        const bool provenanceRejected = StoreTextureArtifact(path, mismatched, error)
            && !ResolveTextureArtifact(registry, cooked.Asset, resolved, error)
            && resolved.Payload == preserved.Payload;
        Renderer::PublishArtifactResolvers(registry);
        const TextureArtifact retainedProvenance = resolved;
        const bool publishedProvenanceRejected = !Renderer::ResolvePublishedTextureArtifact(cooked.Asset, resolved, error)
            && resolved.Asset == retainedProvenance.Asset && resolved.Payload == retainedProvenance.Payload;
        const AssetHandle wrongType = registry.RegisterAsset(AssetType::Mesh, "Assets/Textures/Checker.raw", "Wrong Type");
        const bool wrongTypeRejected = wrongType != kInvalidAssetHandle && !ResolveTextureArtifact(registry, wrongType, resolved, error)
            && resolved.Asset == cooked.Asset;
        Renderer::PublishArtifactResolvers(registry);
        const TextureArtifact retainedWrongType = resolved;
        const bool publishedWrongTypeRejected = !Renderer::ResolvePublishedTextureArtifact(wrongType, resolved, error)
            && resolved.Asset == retainedWrongType.Asset && resolved.Payload == retainedWrongType.Payload;
        Renderer::ClearArtifactResolvers();
        const TextureArtifact retainedAfterClear = resolved;
        const bool lifecycleClearRejectsResolution = !Renderer::ResolvePublishedTextureArtifact(cooked.Asset, resolved, error)
            && resolved.Asset == retainedAfterClear.Asset && resolved.Payload == retainedAfterClear.Payload;
        std::error_code filesystemError;
        std::filesystem::remove(path, filesystemError);
        return Expect(cookedFallback && resolvedFallback,
                "texture artifact fallback cooking publishes and resolves exact mip payloads")
            && Expect(publishedTextureResolved && immutableCatalogRetained && missingCatalogEntryRejected
                    && publishedWrongTypeRejected && lifecycleClearRejectsResolution,
                "one immutable published catalog resolves textures and rejects replacement-missing wrong-type or post-clear handles transactionally")
            && Expect(roleColorRejected && invalidEnumRejected && compressedProfilesRejected,
                "texture artifact cooking rejects invalid semantics and unavailable target profiles transactionally")
            && Expect(corruptionRejected && restored && trailingRejected && provenanceRejected && publishedProvenanceRejected && wrongTypeRejected,
                "texture artifact loading and resolution reject corruption trailing bytes and provenance mismatches");
    }

    bool TestTextureMipCompletionPolicy()
    {
        using namespace Engine;
        NormalizedTextureSource complete;
        complete.SourcePath = "Assets/Textures/Complete.raw";
        complete.Role = TextureRole::BaseColor;
        complete.ColorSpace = TextureColorSpace::Srgb;
        complete.Width = 2;
        complete.Height = 2;
        complete.Mips = {
            { 0, 0, 0, 10, 255, 255, 255, 20, 0, 0, 0, 30, 255, 255, 255, 40 },
            { 17, 18, 19, 20 }
        };
        complete.MipPolicy = TextureMipPolicy::CompleteMissing;
        NormalizedTextureSource prepared;
        u32 generated = 99;
        std::string error;
        const bool completePreserved = TextureImporter::ApplyNormalizedRgba8MipPolicy(complete, prepared, generated, error)
            && generated == 0 && prepared.Mips == complete.Mips;

        NormalizedTextureSource srgb = complete;
        srgb.SourcePath = "Assets/Textures/Srgb.raw";
        srgb.Mips.resize(1);
        const bool srgbCompleted = TextureImporter::ApplyNormalizedRgba8MipPolicy(srgb, prepared, generated, error)
            && generated == 1 && prepared.Mips.size() == 2
            && prepared.Mips[1] == std::vector<u8>({ 188, 188, 188, 25 });

        NormalizedTextureSource normal;
        normal.SourcePath = "Assets/Textures/Normal.raw";
        normal.Role = TextureRole::Normal;
        normal.ColorSpace = TextureColorSpace::Linear;
        normal.Width = 2;
        normal.Height = 2;
        normal.Mips = { {
            255, 128, 128, 10, 128, 255, 128, 20,
            255, 128, 128, 30, 128, 255, 128, 40
        } };
        normal.MipPolicy = TextureMipPolicy::CompleteMissing;
        const bool normalCompleted = TextureImporter::ApplyNormalizedRgba8MipPolicy(normal, prepared, generated, error)
            && generated == 1 && prepared.Mips[1] == std::vector<u8>({ 218, 218, 128, 25 });

        NormalizedTextureSource orm;
        orm.SourcePath = "Assets/Textures/OddOrm.raw";
        orm.Role = TextureRole::Orm;
        orm.ColorSpace = TextureColorSpace::Linear;
        orm.Width = 3;
        orm.Height = 1;
        orm.Mips = { { 0, 10, 20, 30, 30, 40, 50, 60, 60, 70, 80, 90 } };
        orm.MipPolicy = TextureMipPolicy::CompleteMissing;
        const bool oddDataCompleted = TextureImporter::ApplyNormalizedRgba8MipPolicy(orm, prepared, generated, error)
            && generated == 1 && prepared.Mips[1] == std::vector<u8>({ 30, 40, 50, 60 });

        NormalizedTextureSource mask = orm;
        mask.SourcePath = "Assets/Textures/OneDimensionalMask.raw";
        mask.Role = TextureRole::Mask;
        mask.Width = 1;
        mask.Height = 4;
        mask.Mips = { { 0, 0, 0, 0, 10, 10, 10, 10, 20, 20, 20, 20, 30, 30, 30, 30 } };
        const bool oneDimensionalCompleted = TextureImporter::ApplyNormalizedRgba8MipPolicy(mask, prepared, generated, error)
            && generated == 2 && prepared.Mips.size() == 3
            && prepared.Mips[1] == std::vector<u8>({ 5, 5, 5, 5, 25, 25, 25, 25 })
            && prepared.Mips[2] == std::vector<u8>({ 15, 15, 15, 15 });

        NormalizedTextureSource preserve = orm;
        preserve.SourcePath = "Assets/Textures/Preserve.raw";
        preserve.MipPolicy = TextureMipPolicy::PreserveAuthored;
        const bool incompletePreserved = TextureImporter::ApplyNormalizedRgba8MipPolicy(preserve, prepared, generated, error)
            && generated == 0 && prepared.Mips == preserve.Mips;

        NormalizedTextureSource invalid = complete;
        invalid.SourcePath = "Assets/Textures/InvalidMip.raw";
        invalid.Mips.push_back({ 1, 2, 3, 4 });
        NormalizedTextureSource retained = preserve;
        generated = 77;
        const bool invalidRejected = !TextureImporter::ApplyNormalizedRgba8MipPolicy(invalid, retained, generated, error)
            && retained.SourcePath == preserve.SourcePath && retained.Mips == preserve.Mips && generated == 77
            && error.find("legal 1x1") != std::string::npos;
        invalid = complete;
        invalid.SourcePath = "Assets/Textures/InvalidPolicy.raw";
        invalid.MipPolicy = static_cast<TextureMipPolicy>(255);
        const bool invalidPolicyRejected = !TextureImporter::ApplyNormalizedRgba8MipPolicy(invalid, retained, generated, error)
            && retained.SourcePath == preserve.SourcePath && generated == 77;

        return Expect(completePreserved && incompletePreserved,
                "mip policy preserves complete canonical and explicitly preserved authored chains byte-for-byte")
            && Expect(srgbCompleted && normalCompleted,
                "missing color and normal suffixes use fixed-point linear-light and vector-normal filtering")
            && Expect(oddDataCompleted && oneDimensionalCompleted,
                "linear data filtering covers every odd and single-axis texel through the legal 1x1 bound")
            && Expect(invalidRejected && invalidPolicyRejected,
                "invalid mip chains and policies fail transactionally with visible diagnostics");
    }

    bool TestKtx2BasisCooking()
    {
        using namespace Engine;
        const auto decode = [](std::string_view encoded)
        {
            const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::vector<u8> bytes;
            u32 accumulator = 0; int bits = -8;
            for (const char character : encoded)
            {
                if (character == '=') break;
                const size_t position = alphabet.find(character);
                if (position == std::string::npos) return std::vector<u8> {};
                accumulator = (accumulator << 6) | static_cast<u32>(position); bits += 6;
                if (bits >= 0) { bytes.push_back(static_cast<u8>((accumulator >> bits) & 0xff)); bits -= 8; }
            }
            return bytes;
        };
        const std::string etc1s = "q0tUWCAyMLsNChoKAAAAAAEAAABAAAAAQAAAAAAAAAAAAAAAAQAAAAEAAAABAAAAaAAAACwAAACUAAAAeAAAABABAAAAAAAAhAAAAAAAAACUAQAAAAAAAA4AAAAAAAAAAAAAAAAAAAAsAAAAAAAAAAIAKACjAQIAAwMAAAgAAAAAAAAAAAA/AAAAAAAAAAAA/////xIAAABLVFhvcmllbnRhdGlvbgByZAAAADsAAABLVFh3cml0ZXIAdG9rdHggdjQuMC5fX2RlZmF1bHRfXyAvIGxpYmt0eCB2NC4wLl9fZGVmYXVsdF9fAAAZAAAAS1RYd3JpdGVyU2NQYXJhbXMALS1iY21wAAAAAAAAAAABAAEAKQAAAAUAAAAuAAAAAAAAAAAAAAAAAAAADgAAAAAAAAAAAAAAAcAEAAAAAAAAIgKYCAAAAAAAQBIIACYAAAAAAAAQAcAEAAAAAAAAggBUVVVVBQFBhAABAAAAiAvy/6sAYAIAAAAAAAAhBEwEAAAAAAAgbYCAiQAAAAAAACQNEAChP4CHPOQhD3nIQx7yAA==";
        const std::string uastc = "q0tUWCAyMLsNChoKAAAAAAEAAAAgAAAAIAAAAAAAAAAAAAAAAQAAAAEAAAAAAAAAaAAAACwAAACUAAAAjAAAAAAAAAAAAAAAAAAAAAAAAAAgAQAAAAAAAAAEAAAAAAAAAAQAAAAAAAAsAAAAAAAAAAIAKACmAQEAAwMAABAAAAAAAAAAAAB/AAAAAAAAAAAA/////xIAAABLVFhvcmllbnRhdGlvbgByZAAAABAAAABLVFhzd2l6emxlAHJnMDEAOwAAAEtUWHdyaXRlcgB0b2t0eCB2NC4wLl9fZGVmYXVsdF9fIC8gbGlia3R4IHY0LjAuX19kZWZhdWx0X18AABoAAABLVFh3cml0ZXJTY1BhcmFtcwAtLXVhc3RjAAAAG4FBARAOMAAQMlR2mLrc/luBQSEQDnIAEDJUdpi63P5bgZEnEA60AEDIUdli6nP7W4GRRxAO9gBAyFHZYupz+1uBAVQQzs8AEDJUdpi63P4bgcFNEM6NABAyVHaYutz+G4HFLRDOSwAQMlR2mLrc/huBgQcQzgkAEDJUdpi63P5bgcMCkB4wABAyVHaYutz+W4HBIpAecgAQMlR2mLrc/luBESmQHrQAQMhR2WLqc/tbgRFJkB72AEDIUdli6nP7W4GBVZDezwAQMlR2mLrc/luBQU+Q3o0AEDJUdpi63P5bgUUvkN5LABAyVHaYutz+W4EDCZDeCQAQMlR2mLrc/luBAwMQLzAAEDJUdpi63P5bgQEjEC9yABAyVHaYutz+W4FRKRAvtABAyFHZYupz+1uBUUkQL/YAQMhR2WLqc/tbgcFVEO/PABAyVHaYutz+W4GBTxDvjQAQMlR2mLrc/luBhS8Q70sAEDJUdpi63P5bgUMJEO8JABAyVHaYutz+W4FDBJA/MAAQMlR2mLrc/luBQSSQP3IAEDJUdpi63P5bgZEqkD+0AEDIUdli6nP7W4GRSpA/9gBAyFHZYupz+1uBAVeQ/88AEDJUdpi63P5bgcFQkP+NABAyVHaYutz+W4HFMJD/SwAQMlR2mLrc/luBgwqQ/wkAEDJUdpi63P5bg8MB4DEwABAyVHaYutz+W4HBIeAxcgAQMlR2mLrc/luBESjgMbQAQMhR2WLqc/tbgQFI4DH2ABAyVHaYutz+W4GBVODxzwAQMlR2mLrc/luBQU7g8Y0AEDJUdpi63P5bgUUu4PFLABAyVHaYutz+W4EDCODxCQAQMlR2mLrc/luBgwFgITAAEDJUdpi63P5bgIEhYCFyABAyVHaYutz+W4DBJ2AhtAAQMlR2mLrc/luAwUdgIfYAEDJUdpi63P5bgEFUYOHPABAyVHaYutz+W4EBTmDhjQAQMlR2mLrc/luBBS5g4UsAEDJUdpi63P5bgcMHYOEJABAyVHaYutz+W4FDAOAQMAAQMlR2mLrc/luAQSDgEHIAEDJUdpi63P5bgJEm4BC0AEDIUdli6nP7W4GRRuAQ9gBAyFHZYupz+1uBAVPg0M8AEDJUdpi63P5bgcFM4NCNABAyVHaYutz+W4HFLODQSwAQMlR2mLrc/luBgwbg0AkAEDJUdpi63P5bgQMAYAAwABAyVHaYutz+24MRIGAAcgBAyFHZYupz+9uDUSZgALQAQMhR2WLqc/tbgVFGYAD2AEDIUdli6nP7W4HRUmDAzwBAyFHZYupz+9uDkUxgwI0AQMhR2WLqc/vbg5EsYMBLAEDIUdli6nP725NTBmDACQBAyFHZYupz+w==";
        AssetRegistry registry; TextureArtifact cooked, preserved; std::string error;
        Ktx2BasisTextureSource color { "Tests/Fixtures/CyanEtc1s.ktx2", TextureRole::BaseColor, TextureColorSpace::Srgb, decode(etc1s) };
        const bool colorBc = TextureImporter::CookKtx2Basis(color, registry, TextureTargetProfile::DesktopBC, cooked, error)
            && cooked.CookedFormat == TextureCookedFormat::Bc7Srgb && cooked.Mips.size() == 1
            && cooked.Mips[0].Width == 64 && cooked.Mips[0].Height == 64 && cooked.Mips[0].ByteSize == 4096;
        const bool fallback = TextureImporter::CookKtx2Basis(color, registry, TextureTargetProfile::RGBAFallback, cooked, error)
            && cooked.CookedFormat == TextureCookedFormat::R8G8B8A8Srgb && cooked.Payload.size() == 16384;
        TextureArtifact publishedColor;
        const AssetHandle colorAsset = registry.FindAssetByPath(AssetType::Texture, color.SourcePath);
        const bool colorPublished = fallback && ResolveTextureArtifact(registry, colorAsset, publishedColor, error);
        TextureArtifactVariantSet colorVariants;
        const bool colorVariantsCoResident = colorPublished
            && ResolveTextureArtifactVariantSet(
                registry, colorAsset, TextureTargetProfile::DesktopBC, colorVariants, error)
            && colorVariants.Preferred.CookedFormat == TextureCookedFormat::Bc7Srgb
            && colorVariants.RgbaFallback.has_value()
            && colorVariants.RgbaFallback->CookedFormat == TextureCookedFormat::R8G8B8A8Srgb;
        Ktx2BasisTextureSource compressedCompletion = color;
        compressedCompletion.MipPolicy = TextureMipPolicy::CompleteMissing;
        const TextureArtifact beforeUnsupportedCompletion = cooked;
        const bool compressedCompletionRejected = !TextureImporter::CookKtx2Basis(
            compressedCompletion, registry, TextureTargetProfile::RGBAFallback, cooked, error)
            && cooked.Payload == beforeUnsupportedCompletion.Payload
            && error.find("normalized RGBA8 source") != std::string::npos;
        Ktx2BasisTextureSource normal { "Tests/Fixtures/RgUastc.ktx2", TextureRole::Normal, TextureColorSpace::Linear, decode(uastc) };
        const bool normalTargets = TextureImporter::CookKtx2Basis(normal, registry, TextureTargetProfile::DesktopBC, cooked, error)
            && cooked.CookedFormat == TextureCookedFormat::Bc5Unorm && !cooked.HasAlpha && cooked.Mips.size() == 1
            && cooked.Mips[0].Width == 32 && cooked.Mips[0].Height == 32 && cooked.Mips[0].ByteSize == 1024
            && TextureImporter::CookKtx2Basis(normal, registry, TextureTargetProfile::Astc, cooked, error)
            && cooked.CookedFormat == TextureCookedFormat::Astc4x4Unorm && cooked.Payload.size() == 1024;
        preserved = cooked; Ktx2BasisTextureSource corrupt = color; corrupt.Bytes.resize(8);
        const size_t before = registry.GetAssets().size();
        const bool failureAtomic = !TextureImporter::CookKtx2Basis(corrupt, registry, TextureTargetProfile::DesktopBC, cooked, error)
            && cooked.Payload == preserved.Payload && registry.GetAssets().size() == before;
        TextureArtifact replacementResolved;
        const bool failedReplacementPreservesFile = failureAtomic && ResolveTextureArtifact(registry, colorAsset, replacementResolved, error)
            && replacementResolved.Payload == publishedColor.Payload && replacementResolved.CookedFormat == publishedColor.CookedFormat;
        const bool invalidTargetRejected = !TextureImporter::CookKtx2Basis(color, registry, static_cast<TextureTargetProfile>(255), cooked, error)
            && registry.GetAssets().size() == before && cooked.Payload == preserved.Payload;
        TextureArtifact invalidFormat = publishedColor;
        invalidFormat.CookedFormat = static_cast<TextureCookedFormat>(255);
        const bool invalidFormatRejected = !StoreTextureArtifact(
            GetCookedTextureArtifactPath(colorAsset, TextureTargetProfile::RGBAFallback), invalidFormat, error)
            && ResolveTextureArtifact(registry, colorAsset, replacementResolved, error) && replacementResolved.Payload == publishedColor.Payload;
        const AssetHandle legacyAsset = registry.RegisterAsset(AssetType::Texture, "Tests/Fixtures/LegacySchema1.raw");
        const std::filesystem::path legacyPath = GetCookedTextureArtifactPath(legacyAsset);
        std::filesystem::create_directories(legacyPath.parent_path());
        {
            std::ofstream legacyFile(legacyPath, std::ios::binary | std::ios::trunc);
            legacyFile << "SpiralTextureArtifact 1\nSource \"Tests/Fixtures/LegacySchema1.raw\"\nTextureAsset " << legacyAsset
                << "\nRole BaseColor\nColorSpace Srgb\nTargetProfile RGBAFallback\nCookedFormat R8G8B8A8Srgb\nMipCount 1\nMip 1 1 0 4\nPayloadBytes 4\nPayload\n";
            legacyFile.write("\x01\x02\x03\x04", 4);
        }
        TextureArtifact legacyResolved;
        const bool schemaOneCompatible = ResolveTextureArtifact(registry, legacyAsset, legacyResolved, error)
            && legacyResolved.HasAlpha && legacyResolved.Payload.size() == 4;
        std::error_code filesystemError;
        std::filesystem::remove(GetCookedTextureArtifactPath(
            colorAsset, TextureTargetProfile::DesktopBC), filesystemError);
        std::filesystem::remove(GetCookedTextureArtifactPath(
            colorAsset, TextureTargetProfile::RGBAFallback), filesystemError);
        const AssetHandle normalAsset = registry.FindAssetByPath(AssetType::Texture, normal.SourcePath);
        std::filesystem::remove(GetCookedTextureArtifactPath(
            normalAsset, TextureTargetProfile::DesktopBC), filesystemError);
        std::filesystem::remove(GetCookedTextureArtifactPath(
            normalAsset, TextureTargetProfile::Astc), filesystemError);
        std::filesystem::remove(legacyPath, filesystemError);
        return Expect(colorBc && fallback && colorPublished && colorVariantsCoResident,
                "ETC1S KTX2 retains and resolves co-resident deterministic BC7 sRGB and RGBA fallback artifacts")
            && Expect(normalTargets, "UASTC normal KTX2 cooks linear BC5 and ASTC artifacts")
            && Expect(compressedCompletionRejected, "incomplete compressed mip completion fails visibly and preserves the caller artifact")
            && Expect(failedReplacementPreservesFile, "KTX2 failed replacement preserves the published artifact file")
            && Expect(invalidTargetRejected && invalidFormatRejected, "texture invalid target and format enums reject without publication")
            && Expect(schemaOneCompatible, "schema-1 RGBA fallback artifact resolves with conservative alpha metadata");
    }

    bool TestTextureArtifactVariantSetResolution()
    {
        using namespace Engine;
        AssetRegistry registry;
        std::string error;
        std::error_code filesystemError;

        const auto removeAllPaths = [&filesystemError](AssetHandle asset)
        {
            std::filesystem::remove(GetCookedTextureArtifactPath(asset), filesystemError);
            std::filesystem::remove(GetCookedTextureArtifactPath(
                asset, TextureTargetProfile::DesktopBC), filesystemError);
            std::filesystem::remove(GetCookedTextureArtifactPath(
                asset, TextureTargetProfile::Astc), filesystemError);
            std::filesystem::remove(GetCookedTextureArtifactPath(
                asset, TextureTargetProfile::RGBAFallback), filesystemError);
        };
        const auto sameVariantSet = [](const TextureArtifactVariantSet& left,
            const TextureArtifactVariantSet& right)
        {
            if (left.Preferred.Asset != right.Preferred.Asset
                || left.Preferred.TargetProfile != right.Preferred.TargetProfile
                || left.Preferred.Payload != right.Preferred.Payload
                || left.RgbaFallback.has_value() != right.RgbaFallback.has_value())
                return false;
            return !left.RgbaFallback
                || (left.RgbaFallback->Asset == right.RgbaFallback->Asset
                    && left.RgbaFallback->TargetProfile == right.RgbaFallback->TargetProfile
                    && left.RgbaFallback->Payload == right.RgbaFallback->Payload);
        };
        const auto makePreferred = [&registry](AssetHandle asset)
        {
            TextureArtifact artifact = MakeTextureGpuCacheArtifact(asset);
            const AssetMetadata* metadata = registry.GetAsset(asset);
            if (metadata) artifact.SourcePath = metadata->SourcePath;
            return artifact;
        };

        const AssetHandle asset = registry.RegisterAsset(
            AssetType::Texture, "Tests/Variants/Normal.ktx2", "Variant normal");
        removeAllPaths(asset);
        const TextureArtifact preferred = makePreferred(asset);
        const TextureArtifact fallback = MakeTextureGpuCacheFallback(preferred);
        const std::filesystem::path preferredPath = GetCookedTextureArtifactPath(
            asset, TextureTargetProfile::DesktopBC);
        const std::filesystem::path fallbackPath = GetCookedTextureArtifactPath(
            asset, TextureTargetProfile::RGBAFallback);
        const bool pathsAreTargetSpecific = asset != kInvalidAssetHandle
            && preferredPath != fallbackPath && preferredPath != GetCookedTextureArtifactPath(asset)
            && fallbackPath != GetCookedTextureArtifactPath(asset);
        const bool stored = StoreTextureArtifact(preferredPath, preferred, error)
            && StoreTextureArtifact(fallbackPath, fallback, error);
        TextureArtifactVariantSet variants;
        const bool coResident = stored && ResolveTextureArtifactVariantSet(
            registry, asset, TextureTargetProfile::DesktopBC, variants, error)
            && variants.Preferred.Payload == preferred.Payload
            && variants.RgbaFallback.has_value()
            && variants.RgbaFallback->Payload == fallback.Payload;

        Renderer::PublishArtifactResolvers(registry);
        TextureArtifactVariantSet published;
        const bool publishedResolved = Renderer::ResolvePublishedTextureArtifactVariantSet(
            asset, TextureTargetProfile::DesktopBC, published, error)
            && sameVariantSet(published, variants);
        registry.RemoveAsset(asset);
        TextureArtifactVariantSet retainedPublished;
        const bool immutableCatalogRetained = Renderer::ResolvePublishedTextureArtifactVariantSet(
            asset, TextureTargetProfile::DesktopBC, retainedPublished, error)
            && sameVariantSet(retainedPublished, variants);

        const AssetHandle noFallbackAsset = registry.RegisterAsset(
            AssetType::Texture, "Tests/Variants/NoFallback.ktx2", "No fallback");
        removeAllPaths(noFallbackAsset);
        const TextureArtifact noFallbackPreferred = makePreferred(noFallbackAsset);
        TextureArtifactVariantSet noFallbackVariants = variants;
        const bool missingFallbackVisible = StoreTextureArtifact(GetCookedTextureArtifactPath(
                noFallbackAsset, TextureTargetProfile::DesktopBC), noFallbackPreferred, error)
            && ResolveTextureArtifactVariantSet(registry, noFallbackAsset,
                TextureTargetProfile::DesktopBC, noFallbackVariants, error)
            && noFallbackVariants.Preferred.Asset == noFallbackAsset
            && !noFallbackVariants.RgbaFallback.has_value();

        AssetRegistry failureRegistry;
        const AssetHandle failureAsset = failureRegistry.RegisterAsset(
            AssetType::Texture, "Tests/Variants/Failure.ktx2", "Failure variant");
        removeAllPaths(failureAsset);
        TextureArtifact failurePreferred = MakeTextureGpuCacheArtifact(failureAsset);
        failurePreferred.SourcePath = failureRegistry.GetAsset(failureAsset)->SourcePath;
        TextureArtifact failureFallback = MakeTextureGpuCacheFallback(failurePreferred);
        const std::filesystem::path failurePreferredPath = GetCookedTextureArtifactPath(
            failureAsset, TextureTargetProfile::DesktopBC);
        const std::filesystem::path failureFallbackPath = GetCookedTextureArtifactPath(
            failureAsset, TextureTargetProfile::RGBAFallback);
        const bool failureStored = StoreTextureArtifact(failurePreferredPath, failurePreferred, error)
            && StoreTextureArtifact(failureFallbackPath, failureFallback, error);
        TextureArtifactVariantSet failureSentinel = variants;
        {
            std::ofstream corruptFile(failureFallbackPath, std::ios::binary | std::ios::app);
            corruptFile.put('!');
        }
        const bool corruptFallbackRejected = failureStored
            && !ResolveTextureArtifactVariantSet(failureRegistry, failureAsset,
                TextureTargetProfile::DesktopBC, failureSentinel, error)
            && sameVariantSet(failureSentinel, variants);
        TextureArtifact mismatchedFallback = failureFallback;
        mismatchedFallback.Role = TextureRole::Orm;
        const bool mismatchStored = StoreTextureArtifact(
            failureFallbackPath, mismatchedFallback, error);
        const bool mismatchedFallbackRejected = mismatchStored
            && !ResolveTextureArtifactVariantSet(failureRegistry, failureAsset,
                TextureTargetProfile::DesktopBC, failureSentinel, error)
            && sameVariantSet(failureSentinel, variants);

        const AssetHandle legacyAsset = failureRegistry.RegisterAsset(
            AssetType::Texture, "Tests/Variants/Legacy.raw", "Legacy target");
        removeAllPaths(legacyAsset);
        TextureArtifact legacy = MakeTextureGpuCacheFallback(MakeTextureGpuCacheArtifact(legacyAsset));
        legacy.SourcePath = failureRegistry.GetAsset(legacyAsset)->SourcePath;
        TextureArtifact legacyResolved;
        const bool legacyOwnTargetResolves = StoreTextureArtifact(
                GetCookedTextureArtifactPath(legacyAsset), legacy, error)
            && ResolveTextureArtifact(failureRegistry, legacyAsset,
                TextureTargetProfile::RGBAFallback, legacyResolved, error)
            && legacyResolved.Payload == legacy.Payload;
        const TextureArtifact legacySentinel = legacyResolved;
        const bool legacyCannotSubstitute = !ResolveTextureArtifact(failureRegistry, legacyAsset,
                TextureTargetProfile::DesktopBC, legacyResolved, error)
            && legacyResolved.Payload == legacySentinel.Payload;

        Renderer::ClearArtifactResolvers();
        removeAllPaths(asset);
        removeAllPaths(noFallbackAsset);
        removeAllPaths(failureAsset);
        removeAllPaths(legacyAsset);
        return Expect(pathsAreTargetSpecific && coResident,
                "texture targets retain distinct deterministic files and resolve as one matching variant set")
            && Expect(publishedResolved && immutableCatalogRetained,
                "renderer variant resolution uses one immutable published catalog generation")
            && Expect(missingFallbackVisible,
                "an absent optional RGBA fallback is visible without rejecting the preferred target")
            && Expect(corruptFallbackRejected && mismatchedFallbackRejected,
                "present corrupt or semantically mismatched fallbacks preserve caller output")
            && Expect(legacyOwnTargetResolves && legacyCannotSubstitute,
                "legacy unsuffixed artifacts satisfy only their recorded target profile");
    }

    bool TestTextureArtifactUploadPlan()
    {
        using namespace Engine;
        TextureArtifact artifact;
        artifact.Asset = 9123;
        artifact.SourcePath = "Textures/Normal.ktx2";
        artifact.Role = TextureRole::Normal;
        artifact.ColorSpace = TextureColorSpace::Linear;
        artifact.TargetProfile = TextureTargetProfile::DesktopBC;
        artifact.CookedFormat = TextureCookedFormat::Bc5Unorm;
        artifact.Mips = { { 8, 8, 0, 64 }, { 4, 4, 64, 16 }, { 2, 2, 80, 16 }, { 1, 1, 96, 16 } };
        artifact.Payload.resize(112, 0x5a);

        TextureArtifactUploadPlan plan;
        std::string error;
        const bool built = BuildTextureArtifactUploadPlan(artifact, plan, error);
        const bool identity = built && plan.Asset == artifact.Asset && plan.SourcePath == artifact.SourcePath
            && plan.Role == TextureRole::Normal && plan.ColorSpace == TextureColorSpace::Linear
            && plan.TargetProfile == TextureTargetProfile::DesktopBC && plan.Payload
            && *plan.Payload == artifact.Payload;
        const bool description = built && plan.Texture.TextureFormat == RHI::Format::BC5Unorm
            && plan.Texture.Extent.Width == 8 && plan.Texture.Extent.Height == 8 && plan.Texture.MipLevels == 4
            && plan.Texture.ArrayLayers == 1 && plan.Texture.SampleCount == 1
            && plan.Texture.InitialState == RHI::ResourceState::CopyDest;
        const bool subresources = built && plan.Subresources.size() == 4
            && plan.Subresources[0].MipLevel == 0 && plan.Subresources[0].RowPitchBytes == 32
            && plan.Subresources[0].ByteSize == 64 && plan.Subresources[1].ByteOffset == 64
            && plan.Subresources[1].RowPitchBytes == 16 && plan.Subresources[3].ByteOffset == 96
            && plan.Subresources[3].RowPitchBytes == 16 && plan.Subresources[3].ByteSize == 16;

        TextureArtifact astc = artifact;
        astc.Role = TextureRole::BaseColor;
        astc.ColorSpace = TextureColorSpace::Srgb;
        astc.TargetProfile = TextureTargetProfile::Astc;
        astc.CookedFormat = TextureCookedFormat::Astc4x4Srgb;
        astc.HasAlpha = true;
        TextureArtifactUploadPlan astcPlan;
        const bool astcMapped = BuildTextureArtifactUploadPlan(astc, astcPlan, error)
            && astcPlan.Texture.TextureFormat == RHI::Format::ASTC4x4UnormSrgb && astcPlan.HasAlpha;

        RHI::TextureUploadBatch batch;
        const bool batchBuilt = BuildTextureUploadBatch(plan, batch, error)
            && RHI::IsReadOnlyTextureUploadCompatible(plan.Texture, batch)
            && batch.Subresources.size() == plan.Subresources.size()
            && batch.Subresources[2].ByteOffset == 80 && batch.Bytes == plan.Payload;

        TextureArtifact fallbackArtifact = artifact;
        fallbackArtifact.TargetProfile = TextureTargetProfile::RGBAFallback;
        fallbackArtifact.CookedFormat = TextureCookedFormat::R8G8B8A8Unorm;
        fallbackArtifact.Mips = { { 8, 8, 0, 256 }, { 4, 4, 256, 64 }, { 2, 2, 320, 16 }, { 1, 1, 336, 4 } };
        fallbackArtifact.Payload.assign(340, 0x7c);
        TextureArtifactUploadPlan fallbackPlan;
        const bool fallbackBuilt = BuildTextureArtifactUploadPlan(fallbackArtifact, fallbackPlan, error);

        MeshGpuCacheTestDevice device;
        device.SetFormatCapabilities({ { RHI::Format::R8G8B8A8Unorm,
            RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 } });
        TextureArtifactUploadSelection selection;
        const bool selectedFallback = fallbackBuilt
            && SelectTextureArtifactUploadPlan(device, plan, &fallbackPlan, selection, error)
            && selection.UsedExplicitRgbaFallback
            && selection.Plan.TargetProfile == TextureTargetProfile::RGBAFallback
            && selection.Plan.Payload == fallbackPlan.Payload
            && selection.Diagnostic.find("separately cooked") != std::string::npos;

        device.SetFormatCapabilities({
            { RHI::Format::BC5Unorm, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 },
            { RHI::Format::R8G8B8A8Unorm, RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 }
        });
        const bool selectedPreferred = SelectTextureArtifactUploadPlan(device, plan, &fallbackPlan, selection, error)
            && !selection.UsedExplicitRgbaFallback && selection.Plan.Payload == plan.Payload;

        const TextureArtifactUploadSelection preservedSelection = selection;
        TextureArtifactUploadPlan mismatchedFallback = fallbackPlan;
        mismatchedFallback.SourcePath = "Textures/AnotherNormal.ktx2";
        device.SetFormatCapabilities({ { RHI::Format::R8G8B8A8Unorm,
            RHI::FormatUsage::Sampled | RHI::FormatUsage::CopyDestination, 1 } });
        const bool mismatchTransactional = !SelectTextureArtifactUploadPlan(
            device, plan, &mismatchedFallback, selection, error)
            && selection.Plan.Payload == preservedSelection.Plan.Payload
            && error.find("no matching explicit RGBA fallback") != std::string::npos;

        RHI::TextureUploadBatch preservedBatch = batch;
        TextureArtifactUploadPlan malformedBatchPlan = plan;
        malformedBatchPlan.Subresources[1].ByteOffset += 1;
        const bool batchTransactional = !BuildTextureUploadBatch(malformedBatchPlan, batch, error)
            && batch.Bytes == preservedBatch.Bytes && batch.Subresources.size() == preservedBatch.Subresources.size();
        TextureArtifactUploadPlan relabeledPlan = plan;
        relabeledPlan.Texture.TextureFormat = RHI::Format::BC7Unorm;
        const bool relabelRejected = !BuildTextureUploadBatch(relabeledPlan, batch, error)
            && error.find("preserved target semantics") != std::string::npos;

        TextureArtifactUploadPlan preserved = plan;
        artifact.Mips[2].ByteSize = 15;
        const bool transactional = !BuildTextureArtifactUploadPlan(artifact, plan, error)
            && plan.Asset == preserved.Asset && plan.Subresources.size() == preserved.Subresources.size()
            && plan.Payload == preserved.Payload;

        u64 rowPitch = 0, byteCount = 0;
        const bool blockLayout = RHI::CalculateTextureSubresourceStorage(RHI::Format::BC7Unorm, { 7, 5 }, rowPitch, byteCount)
            && rowPitch == 32 && byteCount == 64
            && RHI::IsTextureReadbackFormatSupported(RHI::Format::R8G8B8A8Unorm)
            && RHI::IsTextureReadbackFormatSupported(RHI::Format::R16G16B16A16Float)
            && RHI::IsTextureReadbackFormatSupported(RHI::Format::R16G16Float)
            && RHI::IsTextureReadbackFormatSupported(RHI::Format::BC5Unorm)
            && RHI::IsTextureReadbackFormatSupported(RHI::Format::BC7UnormSrgb)
            && !RHI::IsTextureReadbackFormatSupported(RHI::Format::R8Unorm)
            && !RHI::IsTextureReadbackFormatSupported(RHI::Format::D32Float)
            && !RHI::IsTextureReadbackFormatSupported(RHI::Format::ASTC4x4Unorm);
        return Expect(identity && description, "texture upload plan preserves artifact identity, semantics, payload, and RHI description")
            && Expect(subresources && astcMapped, "texture upload plan maps exact compressed format and block-aware mip ranges")
            && Expect(transactional && blockLayout && batchBuilt && batchTransactional && relabelRejected,
                "texture upload plan rejects malformed artifacts and mip batches transactionally")
            && Expect(selectedFallback && selectedPreferred && mismatchTransactional,
                "exact-device format selection uses only a separately cooked semantic RGBA fallback");
    }

    bool TestSceneVersionFiveCanonicalPersistence()
    {
        using namespace Engine;
        using namespace Engine::Math;

        WorldGridPolicy policy;
        policy.SectorExtent = 8192.0;
        policy.OriginHysteresis = 128.0;
        policy.OriginMode = WorldOriginMode::SectorSnapped;
        Scene source("Canonical V5", policy);
        const Entity entity = source.CreateEntity("Far Entity");
        SectorLocalPosition expected;
        expected.Sector = { std::numeric_limits<i64>::max() - 17, -9007199254740993LL, 42 };
        expected.Local = { -4096.0, 17.25, 4095.5 };
        const bool assigned = source.SetEntitySectorLocalPosition(entity, expected);
        const Entity inspectorAxisEntity = source.CreateEntity("Inspector Axis");
        SectorLocalPosition inspectorAxisPosition;
        inspectorAxisPosition.Sector = { 7, std::numeric_limits<i64>::min() + 29, -9007199254740993LL };
        inspectorAxisPosition.Local = { 1.0, -4096.0, 4095.5 };
        const bool inspectorAssigned = source.SetEntitySectorLocalPosition(inspectorAxisEntity, inspectorAxisPosition);
        const bool inspectorAxisEdited = source.SetEntityWorldPositionAxis(inspectorAxisEntity, 0, 12.5);
        const TransformComponent* inspectorTransform = source.TryGetTransform(inspectorAxisEntity);

        const std::filesystem::path path = TestFilePath("scene-version-five.spiral");
        const bool saved = source.SaveToFile(path);
        std::ifstream savedFile(path);
        const std::string contents(
            (std::istreambuf_iterator<char>(savedFile)),
            std::istreambuf_iterator<char>());
        savedFile.close();

        Scene loaded;
        const bool loadedSuccessfully = Scene::LoadFromFile(path, loaded);
        const Entity loadedEntity = loaded.FindEntityByName("Far Entity");
        const TransformComponent* loadedTransform = loaded.TryGetTransform(loadedEntity);
        std::error_code error;
        std::filesystem::remove(path, error);

        const WorldGridPolicy& loadedPolicy = loaded.GetWorldGridPolicy();
        return Expect(assigned && saved && loadedSuccessfully, "canonical sector/local version 5 state saves and loads")
            && Expect(inspectorAssigned
                    && inspectorAxisEdited
                    && inspectorTransform
                    && inspectorTransform->GetPosition().Local.X == 12.5
                    && inspectorTransform->GetPosition().Sector.Y == inspectorAxisPosition.Sector.Y
                    && inspectorTransform->GetPosition().Local.Y == inspectorAxisPosition.Local.Y
                    && inspectorTransform->GetPosition().Sector.Z == inspectorAxisPosition.Sector.Z
                    && inspectorTransform->GetPosition().Local.Z == inspectorAxisPosition.Local.Z,
                "absolute inspector axis edits preserve untouched canonical sector/local axes")
            && Expect(contents.find("SpiralScene 5") != std::string::npos
                    && contents.find("[WorldGrid]") != std::string::npos
                    && contents.find("Version 1") != std::string::npos
                    && contents.find("SectorExtent 8192") != std::string::npos
                    && contents.find("OriginHysteresis 128") != std::string::npos
                    && contents.find("OriginMode SectorSnapped") != std::string::npos,
                "version 5 writes the explicit immutable world-grid policy")
            && Expect(contents.find("[MainCamera.Transform]") == std::string::npos,
                "version 5 does not write a duplicated main-camera transform authority")
            && Expect(loadedPolicy.Version == policy.Version
                    && loadedPolicy.SectorExtent == policy.SectorExtent
                    && loadedPolicy.OriginHysteresis == policy.OriginHysteresis
                    && loadedPolicy.OriginMode == policy.OriginMode,
                "the loaded scene retains the serialized world-grid policy")
            && Expect(loadedTransform
                    && loadedTransform->GetPosition().Sector == expected.Sector
                    && loadedTransform->GetPosition().Local.X == expected.Local.X
                    && loadedTransform->GetPosition().Local.Y == expected.Local.Y
                    && loadedTransform->GetPosition().Local.Z == expected.Local.Z,
                "sector identity and canonical locals round trip without absolute-double conversion");
    }

    bool TestSceneLoadsLegacyAbsoluteTransforms()
    {
        using namespace Engine;
        using namespace Engine::Math;

        bool loadedAll = true;
        for (int version : { 1, 2, 3 })
        {
            const std::filesystem::path path = TestFilePath("scene-version-" + std::to_string(version) + ".spiral");
            {
                std::ofstream file(path);
                file << "SpiralScene " << version << "\nName \"Legacy\"\n\n"
                     << "[MainCamera]\nPrimary true\nVerticalFovDegrees 60\nNearClip 0.1\nFarClip 100\n";
                if (version >= 2)
                    file << "BackgroundColor 0.1 0.2 0.3\n";
                file << "\n"
                     << "[MainCamera.Transform]\nPosition 10 20 30\nRotationDegrees 1 2 3\nScale 4 5 6\n\n"
                     << "[Entities]\nNextEntityId 3\nMainCameraEntity 1\n"
                     << "Entity 1 \"Main Camera\"\nTransform 1 0 0 -3.35 7 8 9 1 1 1\n"
                     << "Camera 1 true 60 0.1 100";
                if (version >= 2)
                    file << " 0.1 0.2 0.3";
                file << "\n"
                     << "Entity 2 \"Legacy Far\"\n"
                     << "Transform 2 1000000000000.25 -999999999999.5 500000000000.125 0 0 0 1 1 1\n";
            }

            Scene loaded;
            const bool result = Scene::LoadFromFile(path, loaded);
            const Entity entity = loaded.FindEntityByName("Legacy Far");
            const TransformComponent* transform = loaded.TryGetTransform(entity);
            Math::DVec3 mainCameraPosition;
            SectorLocalPosition expected;
            const bool expectedValid = TryDecomposeWorldPosition(
                { 1000000000000.25, -999999999999.5, 500000000000.125 },
                loaded.GetWorldGridPolicy(),
                expected);
            loadedAll = loadedAll
                && result
                && expectedValid
                && transform
                && transform->GetPosition().Sector == expected.Sector
                && transform->GetPosition().Local.X == expected.Local.X
                && transform->GetPosition().Local.Y == expected.Local.Y
                && transform->GetPosition().Local.Z == expected.Local.Z
                && loaded.TryGetEntityApproximateWorldPosition(loaded.GetMainCameraEntity(), mainCameraPosition)
                && mainCameraPosition.X == 0.0
                && mainCameraPosition.Y == 0.0
                && mainCameraPosition.Z == -3.35
                && loaded.GetMainCameraTransform().RotationDegrees.X == 7.0f
                && loaded.GetWorldGridPolicy().SectorExtent == 4096.0;

            std::error_code error;
            std::filesystem::remove(path, error);
        }

        const std::filesystem::path invalidPath = TestFilePath("scene-legacy-invalid-camera-scale.spiral");
        {
            std::ofstream file(invalidPath);
            file << "SpiralScene 1\nName \"Invalid legacy\"\n\n[MainCamera]\nPrimary true\nVerticalFovDegrees 60\nNearClip 0.1\nFarClip 100\n\n"
                 << "[MainCamera.Transform]\nPosition 0 0 -3.35\nRotationDegrees 0 0 0\nScale 2 1 1\n";
        }
        Scene invalidLegacy;
        const bool invalidRejected = !Scene::LoadFromFile(invalidPath, invalidLegacy);
        std::error_code invalidError;
        std::filesystem::remove(invalidPath, invalidError);

        const std::filesystem::path cameraLessPath = TestFilePath(
            "scene-legacy-empty-camera-less.spiral");
        {
            std::ofstream file(cameraLessPath);
            file << "SpiralScene 1\nName \"Empty legacy\"\n\n[Entities]\n"
                 << "NextEntityId 1\nMainCameraEntity 0\n";
        }
        Scene cameraLessLegacy;
        const bool cameraLessLoaded = Scene::LoadFromFile(cameraLessPath, cameraLessLegacy)
            && !cameraLessLegacy.GetMainCameraEntity()
            && cameraLessLegacy.GetEntities().empty();
        std::error_code cameraLessError;
        std::filesystem::remove(cameraLessPath, cameraLessError);
        return Expect(loadedAll,
                   "scene formats 1-3 migrate absolute doubles using the default grid and retain entity main-camera precedence")
            && Expect(invalidRejected,
                "legacy MainCamera.Transform rejects a non-unit camera scale")
            && Expect(cameraLessLoaded,
                "an explicitly empty legacy Scene remains valid without a main-camera target");
    }

    bool TestSceneRejectsInvalidVersionFourWorldState()
    {
        const std::filesystem::path noncanonicalPath = TestFilePath("scene-v4-noncanonical.spiral");
        {
            std::ofstream file(noncanonicalPath);
            file << "SpiralScene 4\nName \"Invalid\"\n\n"
                 << "[WorldGrid]\nVersion 1\nSectorExtent 4096\nOriginHysteresis 256\nOriginMode ExactCamera\n\n"
                 << "[Entities]\nNextEntityId 2\nMainCameraEntity 1\n"
                 << "Entity 1 \"Main Camera\"\nTransform 1 0 0 0 2048 0 0 0 0 0 1 1 1\n";
        }

        const std::filesystem::path invalidPolicyPath = TestFilePath("scene-v4-invalid-policy.spiral");
        {
            std::ofstream file(invalidPolicyPath);
            file << "SpiralScene 4\nName \"Invalid\"\n\n"
                 << "[WorldGrid]\nVersion 1\nSectorExtent 0\nOriginHysteresis 256\nOriginMode ExactCamera\n\n"
                 << "[Entities]\nNextEntityId 1\nMainCameraEntity 0\n";
        }

        Engine::Scene loaded("Unchanged Destination");
        const Engine::Entity preserved = loaded.CreateEntity("Preserved");
        const bool positioned = loaded.SetEntityWorldPosition(preserved, { 17.0, -23.0, 5.0 });
        const bool rejectedNoncanonical = !Engine::Scene::LoadFromFile(noncanonicalPath, loaded);
        const bool rejectedInvalidPolicy = !Engine::Scene::LoadFromFile(invalidPolicyPath, loaded);
        Engine::Math::DVec3 preservedPosition;
        const bool destinationPreserved = loaded.GetName() == "Unchanged Destination"
            && loaded.FindEntityByName("Preserved") == preserved
            && loaded.TryGetEntityApproximateWorldPosition(preserved, preservedPosition)
            && preservedPosition.X == 17.0
            && preservedPosition.Y == -23.0
            && preservedPosition.Z == 5.0;
        std::error_code error;
        std::filesystem::remove(noncanonicalPath, error);
        std::filesystem::remove(invalidPolicyPath, error);

        return Expect(rejectedNoncanonical, "version 4 rejects noncanonical centered-half-open locals")
            && Expect(rejectedInvalidPolicy, "version 4 rejects invalid immutable world-grid policies")
            && Expect(positioned && destinationPreserved,
                "rejected version 4 records leave the destination scene unchanged");
    }

    bool TestCameraRelativeLargeWorldTransform()
    {
        const Engine::Math::DVec3 translationOrigin {
            1000000000000.25,
            -999999999999.5,
            500000000000.125
        };
        Engine::Scene scene("Camera Relative");
        const Engine::Entity entity = scene.CreateEntity("Transform");
        scene.SetEntityWorldPosition(entity, {
            translationOrigin.X + 12.5,
            translationOrigin.Y - 7.25,
            translationOrigin.Z + 0.125
        });
        const Engine::TransformComponent* transform = scene.TryGetTransform(entity);

        const Engine::Math::Mat4 translated = transform
            ? transform->GetCameraRelativeTransform(translationOrigin, scene.GetWorldGridPolicy())
            : Engine::Math::Mat4::Identity();

        Engine::EditorCamera camera;
        camera.SetPosition(translationOrigin);
        const Engine::CameraView& view = camera.GetCameraView();
        return Expect(std::abs(translated.Values[12] - 12.5f) < 0.001f, "large-world X translation is camera relative")
            && Expect(std::abs(translated.Values[13] + 7.25f) < 0.001f, "large-world Y translation is camera relative")
            && Expect(std::abs(translated.Values[14] - 0.125f) < 0.001f, "large-world Z translation is camera relative")
            && Expect(view.TranslationOrigin.X == translationOrigin.X
                    && view.TranslationOrigin.Y == translationOrigin.Y
                    && view.TranslationOrigin.Z == translationOrigin.Z,
                "the camera publishes its exact double-precision translation origin")
            && Expect(view.WorldPosition.X == translationOrigin.X
                    && view.WorldPosition.Y == translationOrigin.Y
                    && view.WorldPosition.Z == translationOrigin.Z,
                "the camera view retains its double-precision world position")
            && Expect(view.View.Values[12] == 0.0f && view.View.Values[13] == 0.0f && view.View.Values[14] == 0.0f,
                "the float view matrix does not contain an absolute-world translation");
    }

    bool TestWorldGridCanonicalizationAndBounds()
    {
        using namespace Engine::Math;

        const WorldGridPolicy policy;
        const double extent = policy.SectorExtent;
        const double halfExtent = extent * 0.5;
        const double belowZero = std::nextafter(0.0, -1.0);
        const double belowNegativeBoundary = std::nextafter(-halfExtent, -extent);
        const double belowPositiveBoundary = std::nextafter(halfExtent, 0.0);
        const struct
        {
            double World;
            Engine::i64 Sector;
            double Local;
        } cases[] = {
            { -extent, -1, 0.0 },
            { belowNegativeBoundary, -1, halfExtent - std::abs(belowNegativeBoundary + halfExtent) },
            { -halfExtent, 0, -halfExtent },
            { -0.25, 0, -0.25 },
            { belowZero, 0, belowZero },
            { 0.0, 0, 0.0 },
            { 0.25, 0, 0.25 },
            { belowPositiveBoundary, 0, belowPositiveBoundary },
            { halfExtent, 1, -halfExtent },
            { extent, 1, 0.0 },
            { 1000000000000.25, 244140625, 0.25 }
        };

        bool canonicalCases = true;
        for (const auto& testCase : cases)
        {
            SectorLocalPosition decomposed;
            DVec3 recomposed;
            const bool decomposedValid = TryDecomposeWorldPosition({ testCase.World, 0.0, 0.0 }, policy, decomposed);
            const bool caseValid = decomposedValid
                && decomposed.Sector.X == testCase.Sector
                && decomposed.Local.X == testCase.Local
                && IsCanonical(decomposed, policy)
                && TryComposeApproximateWorldPosition(decomposed, policy, recomposed)
                && recomposed.X == testCase.World;
            if (!caseValid)
            {
                std::cerr << "  World grid case failed: world=" << testCase.World
                          << ", expected sector=" << testCase.Sector
                          << ", actual sector=" << decomposed.Sector.X
                          << ", expected local=" << testCase.Local
                          << ", actual local=" << decomposed.Local.X << '\n';
            }
            canonicalCases = canonicalCases && caseValid;
        }

        SectorLocalPosition noncanonical;
        noncanonical.Sector = { -2, 3, 0 };
        noncanonical.Local = { extent * 2.0 + 0.5, -0.25, extent };
        SectorLocalPosition normalized;
        const bool normalizedValid = TryNormalizeSectorLocal(noncanonical, policy, normalized)
            && normalized.Sector == SectorIndex { 0, 3, 1 }
            && normalized.Local.X == 0.5
            && normalized.Local.Y == -0.25
            && normalized.Local.Z == 0.0
            && IsCanonical(normalized, policy);

        WorldGridPolicy customPolicy;
        customPolicy.SectorExtent = 3.0;
        customPolicy.OriginHysteresis = 0.25;
        SectorLocalPosition customDecomposed;
        DVec3 customRecomposed;
        const bool customExtentValid = TryDecomposeWorldPosition({ 10.0, -10.0, 0.0 }, customPolicy, customDecomposed)
            && customDecomposed.Sector == SectorIndex { 3, -3, 0 }
            && customDecomposed.Local.X == 1.0
            && customDecomposed.Local.Y == -1.0
            && TryComposeApproximateWorldPosition(customDecomposed, customPolicy, customRecomposed)
            && customRecomposed.X == 10.0
            && customRecomposed.Y == -10.0;

        const SectorRange crossing = GetOverlappingSectorRange(
            { -halfExtent - 1.0, -halfExtent - 1.0, -halfExtent },
            { halfExtent, halfExtent, halfExtent },
            policy,
            32);
        const bool crossingValid = crossing.Status == SectorRangeStatus::Finite
            && crossing.Min == SectorIndex { -1, -1, 0 }
            && crossing.Max == SectorIndex { 0, 0, 0 }
            && crossing.SectorCount == 4;
        const SectorRange exactBoundary = GetOverlappingSectorRange(
            { -halfExtent, -halfExtent, -halfExtent },
            { halfExtent, halfExtent, halfExtent },
            policy,
            8);
        const SectorRange oversized = GetOverlappingSectorRange(
            { -extent * 4.0, -extent * 4.0, -extent * 4.0 },
            { extent * 4.0, extent * 4.0, extent * 4.0 },
            policy,
            64);
        const SectorRange empty = GetOverlappingSectorRange(
            { 1.0, 0.0, 0.0 },
            { 1.0, 2.0, 3.0 },
            policy,
            8);

        WorldGridPolicy invalidPolicy = policy;
        invalidPolicy.SectorExtent = 0.0;
        WorldGridPolicy invalidOriginMode = policy;
        invalidOriginMode.OriginMode = static_cast<WorldOriginMode>(99);
        SectorLocalPosition rejected;
        const bool invalidInputsRejected = !TryDecomposeWorldPosition({ 0.0, 0.0, 0.0 }, invalidPolicy, rejected)
            && !TryDecomposeWorldPosition({ 0.0, 0.0, 0.0 }, invalidOriginMode, rejected)
            && !TryDecomposeWorldPosition({ std::numeric_limits<double>::infinity(), 0.0, 0.0 }, policy, rejected);
        SectorLocalPosition overflowing;
        overflowing.Sector.X = std::numeric_limits<Engine::i64>::max();
        overflowing.Local.X = extent;
        const bool overflowRejected = !TryNormalizeSectorLocal(overflowing, policy, rejected)
            && !TryDecomposeWorldPosition({ std::numeric_limits<double>::max(), 0.0, 0.0 }, policy, rejected);

        SectorLocalPosition positiveExtreme;
        positiveExtreme.Sector.X = std::numeric_limits<Engine::i64>::max();
        SectorLocalPosition negativeExtreme;
        negativeExtreme.Sector.X = std::numeric_limits<Engine::i64>::min();
        DVec3 rejectedRelative { 7.0, 8.0, 9.0 };
        const bool relativeOverflowRejected = !TryGetSectorLocalRelativePosition(
                positiveExtreme, negativeExtreme, policy, rejectedRelative)
            && !TryGetSectorLocalRelativePosition(
                negativeExtreme, positiveExtreme, policy, rejectedRelative)
            && rejectedRelative.X == 7.0
            && rejectedRelative.Y == 8.0
            && rejectedRelative.Z == 9.0;

        WorldGridPolicy floatRangePolicy;
        floatRangePolicy.SectorExtent = 1.0e39;
        SectorLocalPosition oneSectorAway;
        oneSectorAway.Sector.X = 1;
        SectorLocalPosition zeroOrigin;
        const bool floatRangeRejected = IsWorldGridPolicyValid(floatRangePolicy)
            && !TryGetSectorLocalRelativePosition(
                oneSectorAway, zeroOrigin, floatRangePolicy, rejectedRelative);

        WorldGridPolicy nonFiniteRelativePolicy;
        nonFiniteRelativePolicy.SectorExtent = 1.0e308;
        SectorLocalPosition twoSectorsAway;
        twoSectorsAway.Sector.X = 2;
        const bool nonFiniteRelativeRejected = IsWorldGridPolicyValid(nonFiniteRelativePolicy)
            && !TryGetSectorLocalRelativePosition(
                twoSectorsAway, zeroOrigin, nonFiniteRelativePolicy, rejectedRelative);

        return Expect(canonicalCases, "signed world coordinates decompose into one canonical centered half-open sector/local form")
            && Expect(normalizedValid, "noncanonical local coordinates carry across signed sectors deterministically")
            && Expect(customExtentValid, "valid project-specific non-power-of-two sector extents remain canonical")
            && Expect(crossingValid, "cross-sector bounds cover negative and positive sectors")
            && Expect(exactBoundary.Status == SectorRangeStatus::Finite
                    && exactBoundary.Min == SectorIndex {}
                    && exactBoundary.Max == SectorIndex {}
                    && exactBoundary.SectorCount == 1,
                "max-exclusive bounds do not include a sector touched only at the exact boundary")
            && Expect(oversized.Status == SectorRangeStatus::Oversized && oversized.SectorCount == 0,
                "oversized bounds are classified without unbounded sector enumeration")
            && Expect(empty.Status == SectorRangeStatus::Empty,
                "degenerate max-exclusive bounds are reported as empty")
            && Expect(invalidInputsRejected, "invalid grid policies and non-finite positions are rejected")
            && Expect(overflowRejected, "sector carries and absolute decomposition reject signed-sector overflow")
            && Expect(relativeOverflowRejected, "relative conversion rejects signed-sector subtraction overflow transactionally")
            && Expect(floatRangeRejected, "relative conversion rejects finite results outside the float translated-space range")
            && Expect(nonFiniteRelativeRejected, "relative conversion rejects non-finite sector-delta products");
    }

    bool TestPerViewSectorSnappedOriginTracking()
    {
        using namespace Engine;
        using namespace Engine::Math;

        WorldGridPolicy snappedPolicy;
        snappedPolicy.OriginMode = WorldOriginMode::SectorSnapped;
        CameraViewOriginTracker tracker;
        TrackedCameraViewRequest request;
        request.StableViewId = 101;
        request.Projection = {};
        request.AspectRatio = 16.0f / 9.0f;

        request.WorldPosition = { 0.0, 0.0, 0.0 };
        const CameraView initial = tracker.BuildView(request, snappedPolicy);
        request.WorldPosition = { 2200.0, 0.0, 0.0 };
        const CameraView insideForwardBand = tracker.BuildView(request, snappedPolicy);
        request.WorldPosition = { 2310.0, 0.0, 0.0 };
        const CameraView crossedForwardBand = tracker.BuildView(request, snappedPolicy);
        request.WorldPosition = { 2200.0, 0.0, 0.0 };
        const CameraView insideReturnBand = tracker.BuildView(request, snappedPolicy);

        request.WorldPosition = { 10.0 * 4096.0 + 17.0, 0.0, 0.0 };
        request.DiscontinuousRelocation = true;
        const CameraView teleported = tracker.BuildView(request, snappedPolicy);
        request.DiscontinuousRelocation = false;
        // The exposure of a view starts over at a cut, not when its floating origin moves.
        if (!initial.Cut || !crossedForwardBand.TemporalHistoryInvalidated || crossedForwardBand.Cut || !teleported.Cut)
            return false;

        TrackedCameraViewRequest secondView = request;
        secondView.StableViewId = 202;
        secondView.WorldPosition = { -10.0 * 4096.0 - 17.0, 0.0, 0.0 };
        const CameraView secondInitial = tracker.BuildView(secondView, snappedPolicy);
        Scene scene("Per-view origin epochs", snappedPolicy);
        const std::shared_ptr<const SceneRenderSnapshot> firstViewEpoch =
            std::make_shared<const SceneRenderSnapshot>(scene.ExtractRenderSnapshot(1, teleported));
        const std::shared_ptr<const SceneRenderSnapshot> secondViewEpoch =
            std::make_shared<const SceneRenderSnapshot>(scene.ExtractRenderSnapshot(2, secondInitial));
        request.WorldPosition = { 10.0 * 4096.0 + 32.0, 0.0, 0.0 };
        const CameraView firstAfterSecond = tracker.BuildView(request, snappedPolicy);

        WorldGridPolicy exactPolicy = snappedPolicy;
        exactPolicy.OriginMode = WorldOriginMode::ExactCamera;
        request.WorldPosition = { 1234567890123.25, -8.0, 4.0 };
        const CameraView exact = tracker.BuildView(request, exactPolicy);

        const double threshold = snappedPolicy.SectorExtent * 0.5 + snappedPolicy.OriginHysteresis;
        CameraViewOriginTracker positiveBoundaryTracker;
        TrackedCameraViewRequest positiveBoundaryRequest = request;
        positiveBoundaryRequest.StableViewId = 303;
        positiveBoundaryRequest.WorldPosition = { 0.0, 0.0, 0.0 };
        positiveBoundaryTracker.BuildView(positiveBoundaryRequest, snappedPolicy);
        positiveBoundaryRequest.WorldPosition = { threshold, 0.0, 0.0 };
        const CameraView positiveBoundary = positiveBoundaryTracker.BuildView(positiveBoundaryRequest, snappedPolicy);
        positiveBoundaryRequest.WorldPosition = { std::nextafter(threshold, std::numeric_limits<double>::infinity()), 0.0, 0.0 };
        const CameraView positiveBeyondBoundary = positiveBoundaryTracker.BuildView(positiveBoundaryRequest, snappedPolicy);

        CameraViewOriginTracker negativeBoundaryTracker;
        TrackedCameraViewRequest negativeBoundaryRequest = request;
        negativeBoundaryRequest.StableViewId = 404;
        negativeBoundaryRequest.WorldPosition = { 0.0, 0.0, 0.0 };
        negativeBoundaryTracker.BuildView(negativeBoundaryRequest, snappedPolicy);
        negativeBoundaryRequest.WorldPosition = { -threshold, 0.0, 0.0 };
        const CameraView negativeBoundary = negativeBoundaryTracker.BuildView(negativeBoundaryRequest, snappedPolicy);
        negativeBoundaryRequest.WorldPosition = { std::nextafter(-threshold, -std::numeric_limits<double>::infinity()), 0.0, 0.0 };
        const CameraView negativeBeyondBoundary = negativeBoundaryTracker.BuildView(negativeBoundaryRequest, snappedPolicy);

        CameraViewOriginTracker transactionalTracker;
        TrackedCameraViewRequest transactionalRequest = request;
        transactionalRequest.StableViewId = 505;
        transactionalRequest.WorldPosition = {};
        transactionalTracker.BuildView(transactionalRequest, snappedPolicy);
        transactionalRequest.AspectRatio = std::numeric_limits<float>::quiet_NaN();
        const CameraView invalidModeChange = transactionalTracker.BuildView(transactionalRequest, exactPolicy);
        transactionalRequest.AspectRatio = 16.0f / 9.0f;
        const CameraView validModeChange = transactionalTracker.BuildView(transactionalRequest, exactPolicy);
        WorldGridPolicy changedPolicy = snappedPolicy;
        changedPolicy.SectorExtent = 8192.0;
        transactionalRequest.AspectRatio = std::numeric_limits<float>::quiet_NaN();
        const CameraView invalidPolicyChange = transactionalTracker.BuildView(transactionalRequest, changedPolicy);
        transactionalRequest.AspectRatio = 16.0f / 9.0f;
        const CameraView validPolicyChange = transactionalTracker.BuildView(transactionalRequest, changedPolicy);

        const bool noFlap = initial.Valid
            && initial.TranslationOriginSector.X == 0
            && insideForwardBand.TranslationOriginSector.X == 0
            && crossedForwardBand.TranslationOriginSector.X == 1
            && insideReturnBand.TranslationOriginSector.X == 1
            && !insideForwardBand.TemporalHistoryInvalidated
            && crossedForwardBand.TemporalHistoryInvalidated
            && !insideReturnBand.TemporalHistoryInvalidated;
        const bool teleportAndViewsIndependent = teleported.Valid
            && teleported.TranslationOriginSector.X == 10
            && teleported.TemporalHistoryInvalidated
            && secondInitial.Valid
            && secondInitial.TranslationOriginSector.X == -10
            && firstAfterSecond.Valid
            && firstAfterSecond.TranslationOriginSector.X == 10
            && teleported.TranslationOriginSector.X == 10
            && secondInitial.TranslationOriginSector.X == -10
            && firstViewEpoch->Views[0].Camera.StableViewId == 101
            && firstViewEpoch->Views[0].Camera.TranslationOriginSector.X == 10
            && secondViewEpoch->Views[0].Camera.StableViewId == 202
            && secondViewEpoch->Views[0].Camera.TranslationOriginSector.X == -10;
        const bool exactCameraRemainsDefaultBehavior = exact.Valid
            && exact.TranslationOrigin.X == request.WorldPosition.X
            && exact.TranslationOrigin.Y == request.WorldPosition.Y
            && exact.TranslationOrigin.Z == request.WorldPosition.Z
            && exact.StableViewId == request.StableViewId;
        const bool exactBoundaries = positiveBoundary.Valid
            && positiveBoundary.TranslationOriginSector.X == 0
            && !positiveBoundary.TemporalHistoryInvalidated
            && positiveBeyondBoundary.TranslationOriginSector.X == 1
            && positiveBeyondBoundary.TemporalHistoryInvalidated
            && negativeBoundary.Valid
            && negativeBoundary.TranslationOriginSector.X == 0
            && !negativeBoundary.TemporalHistoryInvalidated
            && negativeBeyondBoundary.TranslationOriginSector.X == -1
            && negativeBeyondBoundary.TemporalHistoryInvalidated;
        const bool failedRequestsDoNotCommitState = !invalidModeChange.Valid
            && validModeChange.Valid
            && validModeChange.TemporalHistoryInvalidated
            && !invalidPolicyChange.Valid
            && validPolicyChange.Valid
            && validPolicyChange.TemporalHistoryInvalidated;
        const i64 maxSector = std::numeric_limits<i64>::max();
        const i64 minSector = std::numeric_limits<i64>::min();
        const double positiveExactLocal = -snappedPolicy.SectorExtent * 0.5 + snappedPolicy.OriginHysteresis;
        const double negativeExactLocal = snappedPolicy.SectorExtent * 0.5 - snappedPolicy.OriginHysteresis;
        const bool extremeSectorPrecision = !ShouldRebaseCameraOriginAxis(
                maxSector, positiveExactLocal, maxSector - 1, snappedPolicy)
            && ShouldRebaseCameraOriginAxis(
                maxSector,
                std::nextafter(positiveExactLocal, std::numeric_limits<double>::infinity()),
                maxSector - 1,
                snappedPolicy)
            && !ShouldRebaseCameraOriginAxis(
                minSector, negativeExactLocal, minSector + 1, snappedPolicy)
            && ShouldRebaseCameraOriginAxis(
                minSector,
                std::nextafter(negativeExactLocal, -std::numeric_limits<double>::infinity()),
                minSector + 1,
                snappedPolicy)
            && ShouldRebaseCameraOriginAxis(maxSector, 0.0, minSector, snappedPolicy);

        return Expect(noFlap, "sector-snapped origins retain an axis inside the hysteresis band without flapping")
            && Expect(teleportAndViewsIndependent, "stable view IDs retain independent origins and teleports jump directly to the destination sector")
            && Expect(exactCameraRemainsDefaultBehavior, "exact-camera mode publishes the exact camera origin without sector hysteresis")
            && Expect(exactBoundaries, "sector-snapped hysteresis retains exact positive and negative boundaries, then changes just beyond them")
            && Expect(failedRequestsDoNotCommitState, "invalid mode or policy-change requests leave prior view state intact for the next valid epoch")
            && Expect(extremeSectorPrecision, "adjacent extreme signed sectors retain local hysteresis detail without double-precision sector collapse");
    }

    bool TestSceneRasterOriginEpochInvariance()
    {
        // Preparation needs a published resolver catalog; do not depend on an earlier test.
        Engine::Renderer::PublishArtifactResolvers(Engine::AssetRegistry {});
        constexpr double base = 1000000000000.0;
        Engine::Scene scene("Raster Origin Epochs");
        const Engine::Entity mesh = scene.CreateEntity("Origin Mesh");
        Engine::MeshRendererComponent meshRenderer;
        meshRenderer.MeshAsset = 42;
        meshRenderer.MaterialAsset = 84;
        scene.AddMeshRendererComponent(mesh, meshRenderer);

        Engine::CameraProjection projection;
        const Engine::Math::DVec3 cameraA { base, -base, base - 3.35 };
        const Engine::Math::DVec3 meshA { base, -base, base };
        scene.SetEntityWorldPosition(mesh, meshA);
        const Engine::CameraView viewA = Engine::BuildCameraView(
            cameraA, {}, projection, 16.0f / 9.0f, cameraA);
        const std::shared_ptr<const Engine::SceneRenderSnapshot> snapshotA =
            std::make_shared<const Engine::SceneRenderSnapshot>(scene.ExtractRenderSnapshot(100, viewA));
        const Engine::SceneRasterFrame rasterA = Engine::PrepareSceneRasterFrame(*snapshotA);

        scene.SetEntityWorldPosition(mesh, { meshA.X + 1.0, meshA.Y, meshA.Z });
        const Engine::SceneRenderSnapshot snapshotB = scene.ExtractRenderSnapshot(101, viewA);
        const Engine::SceneRasterFrame rasterB = Engine::PrepareSceneRasterFrame(snapshotB);

        const Engine::Math::DVec3 cameraC { cameraA.X + 1.0, cameraA.Y, cameraA.Z };
        const Engine::CameraView viewC = Engine::BuildCameraView(
            cameraC, {}, projection, 16.0f / 9.0f, cameraC);
        const Engine::SceneRenderSnapshot snapshotC = scene.ExtractRenderSnapshot(102, viewC);
        const Engine::SceneRasterFrame rasterC = Engine::PrepareSceneRasterFrame(snapshotC);

        const Engine::Math::DVec3 alternateOrigin {
            cameraA.X + 4096.0,
            cameraA.Y - 2048.0,
            cameraA.Z + 1024.0
        };
        const Engine::CameraView alternateView = Engine::BuildCameraView(
            cameraA, {}, projection, 16.0f / 9.0f, alternateOrigin);
        scene.SetEntityWorldPosition(mesh, meshA);
        const Engine::SceneRasterFrame alternateRaster = Engine::PrepareSceneRasterFrame(
            scene.ExtractRenderSnapshot(103, alternateView));

        const Engine::SceneRasterFrame invalidRaster = Engine::PrepareSceneRasterFrame(
            scene.ExtractRenderSnapshot(104, {}));

        Engine::Scene positiveExtremeScene("Positive Canonical Raster Extreme");
        const Engine::Entity positiveExtremeMesh = positiveExtremeScene.CreateEntity("Positive Extreme Mesh");
        positiveExtremeScene.AddMeshRendererComponent(positiveExtremeMesh, meshRenderer);
        Engine::Math::SectorLocalPosition positiveCameraPosition;
        positiveCameraPosition.Sector.X = std::numeric_limits<Engine::i64>::max() - 1;
        positiveCameraPosition.Local.X = 0.25;
        Engine::Math::SectorLocalPosition positiveMeshPosition = positiveCameraPosition;
        positiveMeshPosition.Local.X = 0.5;
        const bool positiveExtremeAssigned = positiveExtremeScene.SetEntitySectorLocalPosition(
            positiveExtremeMesh, positiveMeshPosition);
        Engine::Math::DVec3 positiveApproximateCamera;
        Engine::Math::DVec3 positiveApproximateMesh;
        const bool positiveApproximateAliased = Engine::Math::TryComposeApproximateWorldPosition(
                positiveCameraPosition, positiveExtremeScene.GetWorldGridPolicy(), positiveApproximateCamera)
            && Engine::Math::TryComposeApproximateWorldPosition(
                positiveMeshPosition, positiveExtremeScene.GetWorldGridPolicy(), positiveApproximateMesh)
            && positiveApproximateCamera.X == positiveApproximateMesh.X;
        Engine::TrackedCameraViewRequest positiveViewRequest;
        positiveViewRequest.StableViewId = 901;
        positiveViewRequest.WorldPosition = positiveApproximateCamera;
        positiveViewRequest.CanonicalWorldPosition = positiveCameraPosition;
        positiveViewRequest.HasCanonicalWorldPosition = true;
        positiveViewRequest.Projection = projection;
        positiveViewRequest.AspectRatio = 16.0f / 9.0f;
        Engine::CameraViewOriginTracker positiveTracker;
        const Engine::CameraView positiveView = positiveTracker.BuildView(
            positiveViewRequest, positiveExtremeScene.GetWorldGridPolicy());
        const Engine::SceneRasterFrame positiveExtremeRaster = Engine::PrepareSceneRasterFrame(
            positiveExtremeScene.ExtractRenderSnapshot(105, positiveView));

        Engine::Scene negativeExtremeScene("Negative Canonical Raster Extreme");
        const Engine::Entity negativeExtremeMesh = negativeExtremeScene.CreateEntity("Negative Extreme Mesh");
        negativeExtremeScene.AddMeshRendererComponent(negativeExtremeMesh, meshRenderer);
        Engine::Math::SectorLocalPosition negativeCameraPosition;
        negativeCameraPosition.Sector.X = std::numeric_limits<Engine::i64>::min() + 1;
        negativeCameraPosition.Local.X = -0.25;
        Engine::Math::SectorLocalPosition negativeMeshPosition = negativeCameraPosition;
        negativeMeshPosition.Local.X = 0.25;
        const bool negativeExtremeAssigned = negativeExtremeScene.SetEntitySectorLocalPosition(
            negativeExtremeMesh, negativeMeshPosition);
        Engine::Math::DVec3 negativeApproximateCamera;
        Engine::Math::DVec3 negativeApproximateMesh;
        const bool negativeApproximateAliased = Engine::Math::TryComposeApproximateWorldPosition(
                negativeCameraPosition, negativeExtremeScene.GetWorldGridPolicy(), negativeApproximateCamera)
            && Engine::Math::TryComposeApproximateWorldPosition(
                negativeMeshPosition, negativeExtremeScene.GetWorldGridPolicy(), negativeApproximateMesh)
            && negativeApproximateCamera.X == negativeApproximateMesh.X;
        Engine::TrackedCameraViewRequest negativeViewRequest;
        negativeViewRequest.StableViewId = 902;
        negativeViewRequest.WorldPosition = negativeApproximateCamera;
        negativeViewRequest.CanonicalWorldPosition = negativeCameraPosition;
        negativeViewRequest.HasCanonicalWorldPosition = true;
        negativeViewRequest.Projection = projection;
        negativeViewRequest.AspectRatio = 16.0f / 9.0f;
        Engine::CameraViewOriginTracker negativeTracker;
        const Engine::CameraView negativeView = negativeTracker.BuildView(
            negativeViewRequest, negativeExtremeScene.GetWorldGridPolicy());
        const Engine::SceneRasterFrame negativeExtremeRaster = Engine::PrepareSceneRasterFrame(
            negativeExtremeScene.ExtractRenderSnapshot(106, negativeView));

        const bool epochDataValid = rasterA.HasValidView
            && rasterA.SnapshotFrameIndex == 100
            && rasterA.Instances.size() == 1
            && rasterA.Instances[0].SourceEntity == mesh.Id
            && rasterA.Instances[0].CameraRelativePosition.X == 0.0f
            && rasterB.Instances.size() == 1
            && rasterB.Instances[0].CameraRelativePosition.X == 1.0f
            && rasterC.Instances.size() == 1
            && rasterC.Instances[0].CameraRelativePosition.X == 0.0f;
        const bool canonicalExtremeValid = positiveExtremeAssigned
            && positiveApproximateAliased
            && positiveView.Valid
            && positiveView.HasCanonicalTranslationOrigin
            && positiveView.TranslationOriginPosition.Sector == positiveCameraPosition.Sector
            && positiveView.TranslationOriginPosition.Local.X == positiveCameraPosition.Local.X
            && positiveExtremeRaster.HasValidView
            && positiveExtremeRaster.Instances.size() == 1
            && positiveExtremeRaster.Instances[0].CameraRelativePosition.X == 0.25f
            && negativeExtremeAssigned
            && negativeApproximateAliased
            && negativeView.Valid
            && negativeView.HasCanonicalTranslationOrigin
            && negativeView.TranslationOriginPosition.Sector == negativeCameraPosition.Sector
            && negativeView.TranslationOriginPosition.Local.X == negativeCameraPosition.Local.X
            && negativeExtremeRaster.HasValidView
            && negativeExtremeRaster.Instances.size() == 1
            && negativeExtremeRaster.Instances[0].CameraRelativePosition.X == 0.5f;
        const bool retainedEpochValid = snapshotA->FrameIndex == 100
            && snapshotA->Views.size() == 1
            && snapshotA->Views[0].Camera.TranslationOrigin.X == cameraA.X
            && snapshotA->Meshes[0].Transform.Position.Sector.X == 244140625
            && snapshotA->Meshes[0].Transform.Position.Local.X == 0.0;
        const bool equivalentViewsValid = alternateRaster.Instances.size() == 1
            && MatricesNear(rasterA.Instances[0].ModelViewProjection,
                alternateRaster.Instances[0].ModelViewProjection);

        return Expect(epochDataValid, "each raster frame uses one snapshot's view, origin, and mesh transforms")
            && Expect(!MatricesNear(rasterA.Instances[0].ModelViewProjection, rasterB.Instances[0].ModelViewProjection),
                "moving only the mesh changes its raster transform")
            && Expect(MatricesNear(rasterA.Instances[0].ModelViewProjection, rasterC.Instances[0].ModelViewProjection),
                "moving camera and mesh together across an origin transition preserves the raster transform")
            && Expect(retainedEpochValid, "a newer origin epoch does not mutate a retained snapshot")
            && Expect(equivalentViewsValid, "an arbitrary translated origin preserves the same camera-relative raster result")
            && Expect(canonicalExtremeValid, "tracker-derived canonical snapshot/raster conversion preserves nonzero local deltas when extreme absolute doubles alias")
            && Expect(!invalidRaster.HasValidView && invalidRaster.Instances.empty(),
                "a snapshot without a valid view cannot produce raster instances");
    }

    bool TestSceneSurfaceBasisAndMaterialRows()
    {
        using namespace Engine;
        AssetRegistry registry;
        const AssetHandle wrongTypeMaterial = registry.RegisterAsset(
            AssetType::Texture, "Tests/Generated/row-padding-a.rgba8", "padding a");
        registry.RegisterAsset(AssetType::Texture, "Tests/Generated/row-padding-b.rgba8", "padding b");
        const AssetHandle firstMaterial = registry.RegisterAsset(
            AssetType::Material, "Tests/Generated/first-row.spiralmat", "First row");
        const AssetHandle secondMaterial = registry.RegisterAsset(
            AssetType::Material, "Tests/Generated/second-row.spiralmat", "Second row");
        const AssetHandle missingLibraryMaterial = registry.RegisterAsset(
            AssetType::Material, "Tests/Generated/missing-row.spiralmat", "Missing library row");
        MaterialAsset first;
        first.Name = "First row";
        first.BaseColor = { 0.2f, 0.3f, 0.4f };
        MaterialAsset second = first;
        second.Name = "Second row";
        second.BaseColor = { 0.7f, 0.6f, 0.5f };
        MaterialLibrary materials;
        const bool catalogReady = firstMaterial != kInvalidAssetHandle
            && secondMaterial != kInvalidAssetHandle
            && wrongTypeMaterial != kInvalidAssetHandle
            && missingLibraryMaterial != kInvalidAssetHandle
            && materials.Set(firstMaterial, first) && materials.Set(secondMaterial, second);
        Renderer::PublishArtifactResolvers(registry, materials);

        SceneRenderSnapshot snapshot;
        snapshot.FrameIndex = 401;
        SceneRenderView view;
        view.Camera.Valid = true;
        view.Camera.ViewProjection = Math::Mat4::Identity();
        view.Camera.HasCanonicalTranslationOrigin = Math::TryDecomposeWorldPosition(
            {}, snapshot.WorldGridPolicy, view.Camera.TranslationOriginPosition);
        snapshot.Views.push_back(view);
        const auto mesh = [](EntityId entity, AssetHandle material, Math::Vec3 scale = { 1,1,1 })
        {
            SceneRenderMesh result;
            result.SourceEntity = entity;
            result.MeshAsset = 700;
            result.MaterialAsset = material;
            result.Transform.Scale = scale;
            return result;
        };
        snapshot.Meshes = {
            mesh(11, secondMaterial, { 2.0f, 3.0f, 4.0f }),
            mesh(12, 999999), mesh(13, firstMaterial),
            mesh(14, secondMaterial), mesh(15, kInvalidAssetHandle),
            mesh(16, wrongTypeMaterial), mesh(17, missingLibraryMaterial)
        };
        const SceneRasterFrame firstFrame = PrepareSceneRasterFrame(snapshot);
        MaterialLibrary editedMaterials = materials;
        MaterialAsset* editedFirst = editedMaterials.Get(firstMaterial);
        if (editedFirst)
            editedFirst->BaseColor = { 0.9f, 0.1f, 0.2f };
        Renderer::PublishArtifactResolvers(registry, editedMaterials);
        MaterialAsset retainedMaterial;
        MaterialAsset currentMaterial;
        u64 retainedGeneration = 0;
        u64 currentGeneration = 0;
        std::string retainedError;
        const bool retainedCatalog = firstFrame.ArtifactResolvers
            && Renderer::ResolvePublishedMaterialAsset(
                *firstFrame.ArtifactResolvers, firstMaterial, retainedMaterial,
                retainedGeneration, retainedError)
            && Renderer::ResolvePublishedMaterialAsset(firstMaterial,
                currentMaterial, currentGeneration, retainedError)
            && retainedGeneration == firstFrame.MaterialCatalogGeneration
            && currentGeneration > retainedGeneration
            && retainedMaterial.BaseColor.X == first.BaseColor.X
            && retainedMaterial.BaseColor.Y == first.BaseColor.Y
            && retainedMaterial.BaseColor.Z == first.BaseColor.Z
            && editedFirst
            && currentMaterial.BaseColor.X == editedFirst->BaseColor.X
            && currentMaterial.BaseColor.Y == editedFirst->BaseColor.Y
            && currentMaterial.BaseColor.Z == editedFirst->BaseColor.Z;
        SceneRenderSnapshot reordered = snapshot;
        reordered.FrameIndex = 402;
        std::reverse(reordered.Meshes.begin(), reordered.Meshes.end());
        const SceneRasterFrame secondFrame = PrepareSceneRasterFrame(reordered);
        SceneRenderSnapshot singularSnapshot = snapshot;
        singularSnapshot.FrameIndex = 403;
        singularSnapshot.Meshes.push_back(mesh(18, firstMaterial, { 1.0f, 0.0f, 1.0f }));
        const SceneRasterFrame singularFrame = PrepareSceneRasterFrame(singularSnapshot);
        Renderer::ClearArtifactResolvers();

        const auto materialIdFor = [](const SceneRasterFrame& frame, EntityId entity)
        {
            const auto found = std::find_if(frame.Instances.begin(), frame.Instances.end(),
                [entity](const SceneRasterInstance& instance) { return instance.SourceEntity == entity; });
            return found == frame.Instances.end() ? std::numeric_limits<u32>::max() : found->MaterialId;
        };
        const bool stableRows = catalogReady && firstFrame.HasValidView && secondFrame.HasValidView
            && firstFrame.MaterialRows.size() == 3 && secondFrame.MaterialRows.size() == 3
            && firstFrame.MaterialRows[0].Id == 0 && firstFrame.MaterialRows[0].IsError
            && firstFrame.MaterialRows[0].SourceAsset == kInvalidAssetHandle
            && firstFrame.MaterialRows[1].SourceAsset == std::min(firstMaterial, secondMaterial)
            && firstFrame.MaterialRows[2].SourceAsset == std::max(firstMaterial, secondMaterial)
            && !firstFrame.MaterialRows[1].IsError && !firstFrame.MaterialRows[2].IsError
            && firstMaterial > 2 && secondMaterial > 2
            && materialIdFor(firstFrame, 11) == (secondMaterial < firstMaterial ? 1u : 2u)
            && materialIdFor(firstFrame, 14) == (secondMaterial < firstMaterial ? 1u : 2u)
            && materialIdFor(firstFrame, 13) == (firstMaterial < secondMaterial ? 1u : 2u)
            && materialIdFor(firstFrame, 12) == 0 && materialIdFor(firstFrame, 15) == 0
            && materialIdFor(firstFrame, 16) == 0 && materialIdFor(firstFrame, 17) == 0
            && materialIdFor(secondFrame, 11) == (secondMaterial < firstMaterial ? 1u : 2u)
            && materialIdFor(secondFrame, 14) == (secondMaterial < firstMaterial ? 1u : 2u)
            && materialIdFor(secondFrame, 13) == (firstMaterial < secondMaterial ? 1u : 2u)
            && materialIdFor(secondFrame, 12) == 0 && materialIdFor(secondFrame, 15) == 0
            && materialIdFor(secondFrame, 16) == 0 && materialIdFor(secondFrame, 17) == 0;

        const SceneRasterInstance& instance = firstFrame.Instances.front();
        Math::Mat4 preserved = Math::Mat4::Identity();
        const bool normalTransformValid = std::abs(instance.NormalTransform.Values[0] - 0.5f) < 0.00001f
            && std::abs(instance.NormalTransform.Values[5] - 1.0f / 3.0f) < 0.00001f
            && std::abs(instance.NormalTransform.Values[10] - 0.25f) < 0.00001f
            && instance.NormalTransform.Values[12] == 0.0f
            && !BuildSceneNormalTransform({ 1.0f, 0.0f, 1.0f }, {}, preserved)
            && preserved.Values[0] == 1.0f && preserved.Values[5] == 1.0f && preserved.Values[10] == 1.0f;

        MaterialTextureBindingSet bindings;
        bindings.Material = firstFrame.MaterialRows[instance.MaterialId].Material;
        SceneSurfaceConstants constants;
        const bool constantsBuilt = TryBuildSceneSurfaceConstants(instance, bindings, false, constants);
        const auto errorInstance = std::find_if(firstFrame.Instances.begin(), firstFrame.Instances.end(),
            [](const SceneRasterInstance& candidate) { return candidate.MaterialId == 0; });
        MaterialTextureBindingSet errorBindings;
        errorBindings.Material = firstFrame.MaterialRows[0].Material;
        SceneSurfaceConstants errorConstants;
        const bool errorConstantsBuilt = errorInstance != firstFrame.Instances.end()
            && TryBuildSceneSurfaceConstants(*errorInstance, errorBindings, true, errorConstants);
        SceneRasterInstance stableDebugInstance = instance;
        stableDebugInstance.MaterialAsset = 0x1122334455667788ull;
        stableDebugInstance.MaterialId = 3;
        SceneRasterInstance renumberedDebugInstance = stableDebugInstance;
        renumberedDebugInstance.MaterialId = 91;
        SceneDebugVisualizationSettings materialIdDebug;
        materialIdDebug.View = SceneDebugView::MaterialId;
        materialIdDebug.SelectedEntity = stableDebugInstance.SourceEntity;
        SceneSurfaceConstants stableDebugConstants;
        SceneSurfaceConstants renumberedDebugConstants;
        const bool stableDebugBuilt = TryBuildSceneSurfaceConstants(
                stableDebugInstance, bindings, false, stableDebugConstants)
            && TryBuildSceneSurfaceConstants(renumberedDebugInstance, bindings,
                false, renumberedDebugConstants)
            && TryApplySceneDebugVisualizationConstants(stableDebugInstance,
                materialIdDebug, stableDebugConstants)
            && TryApplySceneDebugVisualizationConstants(renumberedDebugInstance,
                materialIdDebug, renumberedDebugConstants);
        constexpr u32 expectedPersistentMaterialFold = 0x444444ccu;
        const bool stableDebugIdentity = stableDebugBuilt
            && stableDebugConstants.MaterialState[0] == 3
            && renumberedDebugConstants.MaterialState[0] == 91
            && stableDebugConstants.MaterialState[2]
                == static_cast<u32>(SceneDebugView::MaterialId)
            && renumberedDebugConstants.MaterialState[2]
                == static_cast<u32>(SceneDebugView::MaterialId)
            && stableDebugConstants.MaterialState[3]
                == expectedPersistentMaterialFold
            && renumberedDebugConstants.MaterialState[3]
                == expectedPersistentMaterialFold;
        SceneDebugVisualizationSettings invalidDebug = materialIdDebug;
        invalidDebug.View = static_cast<SceneDebugView>(99);
        SceneSurfaceConstants preservedDebugConstants = stableDebugConstants;
        const bool invalidDebugRejected =
            !TryApplySceneDebugVisualizationConstants(stableDebugInstance,
                invalidDebug, preservedDebugConstants)
            && preservedDebugConstants.MaterialState[0]
                == stableDebugConstants.MaterialState[0]
            && preservedDebugConstants.MaterialState[2]
                == stableDebugConstants.MaterialState[2]
            && preservedDebugConstants.MaterialState[3]
                == stableDebugConstants.MaterialState[3];
        SceneSurfaceConstants preservedConstants;
        preservedConstants.MaterialState[0] = 91;
        MaterialTextureBindingSet invalidBindings = bindings;
        invalidBindings.Material.Roughness = std::numeric_limits<float>::quiet_NaN();
        const bool nonfiniteRejected = !TryBuildSceneSurfaceConstants(
            instance, invalidBindings, false, preservedConstants)
            && preservedConstants.MaterialState[0] == 91;
        invalidBindings = bindings;
        invalidBindings.Material.BaseColor.X = 1.01f;
        const bool invalidBaseColorRejected = !TryBuildSceneSurfaceConstants(
            instance, invalidBindings, false, preservedConstants)
            && preservedConstants.MaterialState[0] == 91;
        invalidBindings = bindings;
        invalidBindings.Material.AlphaMode = static_cast<MaterialAlphaMode>(99);
        const bool invalidAlphaModeRejected = !TryBuildSceneSurfaceConstants(
            instance, invalidBindings, false, preservedConstants)
            && preservedConstants.MaterialState[0] == 91;
        invalidBindings = bindings;
        invalidBindings.Material.ShadingModel = static_cast<MaterialShadingModel>(99);
        const bool invalidShadingModelRejected = !TryBuildSceneSurfaceConstants(
            instance, invalidBindings, false, preservedConstants)
            && preservedConstants.MaterialState[0] == 91;
        const bool constantBoundary = constantsBuilt && errorConstantsBuilt
            && sizeof(SceneSurfaceConstants) == 512
            && offsetof(SceneSurfaceConstants, NormalTransform) == 64
            && offsetof(SceneSurfaceConstants, BaseColorAndAlphaCutoff) == 128
            && offsetof(SceneSurfaceConstants, MaterialState) == 240
            && offsetof(SceneSurfaceConstants, ModelView) == 256
            && offsetof(SceneSurfaceConstants, NormalViewTransform) == 320
            && offsetof(SceneSurfaceConstants, ShadowViewProjection) == 384
            && offsetof(SceneSurfaceConstants, ShadowParameters) == 448
            && offsetof(SceneSurfaceConstants, ShadowState) == 464
            && offsetof(SceneSurfaceConstants, SkyIrradianceUpper) == 480
            && offsetof(SceneSurfaceConstants, SkyIrradianceLower) == 496
            && constants.NormalTransform[0] == instance.NormalTransform.Values[0]
            && constants.NormalTransform[5] == instance.NormalTransform.Values[5]
            && constants.ModelView[0] == instance.ModelView.Values[0]
            && constants.NormalViewTransform[5] == instance.NormalViewTransform.Values[5]
            && constants.MaterialState[0] == instance.MaterialId && constants.MaterialState[1] == 0
            && errorConstants.MaterialState[0] == 0 && errorConstants.MaterialState[1] == 1
            && errorConstants.MaterialState[2] == 0 && errorConstants.MaterialState[3] == 0
            && stableDebugIdentity && invalidDebugRejected
            && nonfiniteRejected && invalidBaseColorRejected
            && invalidAlphaModeRejected && invalidShadingModelRejected;
        const bool singularWholeFrameRejected = !singularFrame.HasValidView
            && singularFrame.Instances.empty() && singularFrame.MaterialRows.empty();
        return Expect(stableRows,
                "sorted unique material handles publish stable rows while duplicate invalid wrong-type and missing-library handles use row zero")
            && Expect(retainedCatalog,
                "a prepared frame retains one exact immutable artifact catalog while a live edit publishes the next generation")
            && Expect(normalTransformValid && singularWholeFrameRejected,
                "nonuniform scale publishes the row-vector inverse-transpose while any singular mesh rejects the complete prepared frame")
            && Expect(constantBoundary,
                "the exact 512-byte Scene payload carries model/view, shadow, sky, and stable persistent-material debug identity transactionally");
    }

    bool TestSceneDebugVisualizationPublicationIsFrameCoherent()
    {
        using namespace Engine;
        const SceneDebugVisualizationPublication original =
            Renderer::GetSceneDebugVisualization();
        SceneDebugVisualizationSettings first;
        first.View = SceneDebugView::MaterialId;
        first.SelectedEntity = 701;
        first.ShowSelectedBounds = true;
        const bool firstAccepted = Renderer::SetSceneDebugVisualization(first);
        const SceneDebugVisualizationPublication firstPublication =
            Renderer::GetSceneDebugVisualization();
        const bool noOpAccepted = Renderer::SetSceneDebugVisualization(first);
        const SceneDebugVisualizationPublication noOpPublication =
            Renderer::GetSceneDebugVisualization();

        SceneRenderSnapshot snapshot;
        snapshot.FrameIndex = 444;
        const SceneRasterFrame retainedFrame = PrepareSceneRasterFrame(snapshot);

        SceneDebugVisualizationSettings second = first;
        second.View = SceneDebugView::GeometricNormal;
        second.SelectedEntity = 702;
        second.ShowSelectedBounds = false;
        second.ShowOccludedSelectionBounds = true;
        const bool secondAccepted = Renderer::SetSceneDebugVisualization(second);
        const SceneDebugVisualizationPublication secondPublication =
            Renderer::GetSceneDebugVisualization();
        const SceneRasterFrame nextFrame = PrepareSceneRasterFrame(snapshot);

        SceneDebugView parsed = SceneDebugView::ShadowCaster;
        const bool parsesAll = TryParseSceneDebugView("Lit", parsed)
            && parsed == SceneDebugView::Lit
            && TryParseSceneDebugView("MaterialId", parsed)
            && parsed == SceneDebugView::MaterialId
            && TryParseSceneDebugView("GeometricNormal", parsed)
            && parsed == SceneDebugView::GeometricNormal
            && TryParseSceneDebugView("ShadowCaster", parsed)
            && parsed == SceneDebugView::ShadowCaster
            && std::string_view(ToString(SceneDebugView::Lit)) == "Lit"
            && std::string_view(ToString(SceneDebugView::MaterialId)) == "MaterialId"
            && std::string_view(ToString(SceneDebugView::GeometricNormal)) == "GeometricNormal"
            && std::string_view(ToString(SceneDebugView::ShadowCaster)) == "ShadowCaster"
            && TryParseSceneDebugView("AmbientOcclusion", parsed)
            && parsed == SceneDebugView::AmbientOcclusion
            && std::string_view(ToString(SceneDebugView::AmbientOcclusion)) == "AmbientOcclusion";
        const SceneDebugView beforeUnknownParse = parsed;
        const bool unknownRejected = !TryParseSceneDebugView("material-id", parsed)
            && parsed == beforeUnknownParse;

        SceneDebugVisualizationSettings invalid = second;
        invalid.View = static_cast<SceneDebugView>(99);
        const bool invalidRejected = !Renderer::SetSceneDebugVisualization(invalid)
            && !IsValidSceneDebugVisualizationSettings(invalid)
            && Renderer::GetSceneDebugVisualization().Settings == second
            && Renderer::GetSceneDebugVisualization().Generation
                == secondPublication.Generation;

        constexpr u32 workerCount = 8;
        constexpr u32 writesPerWorker = 128;
        constexpr EntityId firstConcurrentEntity = 100000;
        std::atomic<u32> readyWorkers { 0 };
        std::atomic<bool> startWriters { false };
        std::atomic<bool> concurrentWritesAccepted { true };
        std::atomic<bool> observedGenerationsMonotonic { true };
        std::vector<std::thread> writers;
        writers.reserve(workerCount);
        for (u32 worker = 0; worker < workerCount; ++worker)
        {
            writers.emplace_back([&, worker]
            {
                readyWorkers.fetch_add(1, std::memory_order_acq_rel);
                while (!startWriters.load(std::memory_order_acquire))
                    std::this_thread::yield();
                u64 lastObservedGeneration = secondPublication.Generation;
                for (u32 write = 0; write < writesPerWorker; ++write)
                {
                    SceneDebugVisualizationSettings concurrent;
                    concurrent.View = static_cast<SceneDebugView>(
                        (worker + write) % 4u);
                    concurrent.SelectedEntity = firstConcurrentEntity
                        + static_cast<EntityId>(worker) * writesPerWorker + write;
                    concurrent.ShowSelectedBounds = (worker + write) % 2u == 0u;
                    if (!Renderer::SetSceneDebugVisualization(concurrent))
                        concurrentWritesAccepted.store(false,
                            std::memory_order_release);
                    const SceneDebugVisualizationPublication observed =
                        Renderer::GetSceneDebugVisualization();
                    if (observed.Generation < lastObservedGeneration)
                        observedGenerationsMonotonic.store(false,
                            std::memory_order_release);
                    lastObservedGeneration = observed.Generation;
                }
            });
        }
        while (readyWorkers.load(std::memory_order_acquire) != workerCount)
            std::this_thread::yield();
        startWriters.store(true, std::memory_order_release);
        for (std::thread& writer : writers)
            writer.join();
        const SceneDebugVisualizationPublication concurrentPublication =
            Renderer::GetSceneDebugVisualization();
        const u64 expectedConcurrentGeneration = secondPublication.Generation
            + static_cast<u64>(workerCount) * writesPerWorker;
        const bool finalEntityInRange =
            concurrentPublication.Settings.SelectedEntity >= firstConcurrentEntity
            && concurrentPublication.Settings.SelectedEntity
                < firstConcurrentEntity
                    + static_cast<EntityId>(workerCount) * writesPerWorker;
        const EntityId concurrentOffset = finalEntityInRange
            ? concurrentPublication.Settings.SelectedEntity - firstConcurrentEntity
            : static_cast<EntityId>(workerCount) * writesPerWorker;
        const u32 finalWorker = static_cast<u32>(
            concurrentOffset / writesPerWorker);
        const u32 finalWrite = static_cast<u32>(
            concurrentOffset % writesPerWorker);
        const bool finalPublicationExact = finalEntityInRange
            && finalWorker < workerCount
            && finalWrite < writesPerWorker
            && concurrentPublication.Generation == expectedConcurrentGeneration
            && concurrentPublication.Settings.View == static_cast<SceneDebugView>(
                (finalWorker + finalWrite) % 4u)
            && concurrentPublication.Settings.ShowSelectedBounds
                == ((finalWorker + finalWrite) % 2u == 0u);

        std::atomic<bool> concurrentNoOpsAccepted { true };
        std::vector<std::thread> noOpWriters;
        noOpWriters.reserve(workerCount);
        for (u32 worker = 0; worker < workerCount; ++worker)
        {
            noOpWriters.emplace_back([&]
            {
                for (u32 write = 0; write < writesPerWorker; ++write)
                    if (!Renderer::SetSceneDebugVisualization(
                            concurrentPublication.Settings))
                        concurrentNoOpsAccepted.store(false,
                            std::memory_order_release);
            });
        }
        for (std::thread& writer : noOpWriters)
            writer.join();
        const SceneDebugVisualizationPublication afterConcurrentNoOps =
            Renderer::GetSceneDebugVisualization();
        const bool concurrentPublicationExact =
            concurrentWritesAccepted.load(std::memory_order_acquire)
            && observedGenerationsMonotonic.load(std::memory_order_acquire)
            && finalPublicationExact
            && concurrentNoOpsAccepted.load(std::memory_order_acquire)
            && afterConcurrentNoOps.Settings == concurrentPublication.Settings
            && afterConcurrentNoOps.Generation == expectedConcurrentGeneration;
        const bool restored = Renderer::SetSceneDebugVisualization(original.Settings);

        const bool publication = firstAccepted && noOpAccepted && secondAccepted
            && firstPublication.Settings == first
            && firstPublication.Generation > original.Generation
            && noOpPublication.Settings == first
            && noOpPublication.Generation == firstPublication.Generation
            && secondPublication.Settings == second
            && secondPublication.Generation == firstPublication.Generation + 1;
        const bool coherent = retainedFrame.SnapshotFrameIndex == snapshot.FrameIndex
            && retainedFrame.DebugVisualization == first
            && retainedFrame.DebugVisualizationGeneration == firstPublication.Generation
            && nextFrame.DebugVisualization == second
            && nextFrame.DebugVisualizationGeneration == secondPublication.Generation
            // Occluded edges default off and ride the same immutable per-frame
            // settings publication as every other debug setting.
            && !SceneDebugVisualizationSettings {}.ShowOccludedSelectionBounds
            && !retainedFrame.DebugVisualization.ShowOccludedSelectionBounds
            && nextFrame.DebugVisualization.ShowOccludedSelectionBounds
            && !(first == second);

        return Expect(parsesAll && unknownRejected,
                "scene debug view names round-trip exactly and reject unknown spellings transactionally")
            && Expect(publication && invalidRejected && restored,
                "debug settings publish monotonic generations, preserve no-op generations, and reject invalid views")
            && Expect(concurrentPublicationExact,
                "bounded concurrent unique writes publish one exact monotonic generation each while concurrent no-ops preserve the final generation")
            && Expect(coherent,
                "each prepared raster frame retains the exact debug settings generation observed at preparation");
    }

    bool TestSceneDebugVisualizationOverlayClipsAndPacksTransactionally()
    {
        using namespace Engine;
        SceneRasterFrame frame;
        frame.HasValidView = true;
        frame.DebugVisualization.View = SceneDebugView::ShadowCaster;
        frame.DebugVisualization.SelectedEntity = 81;
        frame.DebugVisualization.ShowSelectedBounds = true;
        frame.DebugVisualizationGeneration = 17;
        frame.ProjectionDepthScale = 1.001f;
        frame.ProjectionDepthOffset = -0.1001f;
        SceneRasterInstance selected;
        selected.SourceEntity = 81;
        selected.ModelViewProjection = Math::Mat4::Identity();
        frame.Instances.push_back(selected);

        std::string error;
        SceneDebugOverlayFrame projected;
        const std::vector<SceneObjectBounds> visibleBounds {
            { { -0.5f, -0.25f, 0.25f }, { 0.5f, 0.75f, 0.75f } }
        };
        const bool projectedAccepted = TryPrepareSceneDebugOverlay(
            frame, visibleBounds, 800, 600, projected, error);
        const bool projectedShape = projectedAccepted && error.empty()
            && projected.Settings == frame.DebugVisualization
            && projected.SettingsGeneration == 17
            && projected.ViewportWidth == 800 && projected.ViewportHeight == 600
            && projected.SegmentCount == SceneDebugOverlayFrame::MaximumSegmentCount
            && projected.HasPostToneMapOverlay();
        bool projectedNormalized = projectedShape;
        for (size_t segment = 0; segment < projected.SegmentCount; ++segment)
            for (float value : projected.Segments[segment].Values)
                projectedNormalized = projectedNormalized && std::isfinite(value)
                    && value >= 0.0f && value <= 1.0f;

        SceneDebugOverlayFrame nearClipped;
        const std::vector<SceneObjectBounds> nearBounds {
            { { -0.5f, -0.25f, -0.25f }, { 0.5f, 0.75f, 0.75f } }
        };
        const bool nearAccepted = TryPrepareSceneDebugOverlay(
            frame, nearBounds, 800, 600, nearClipped, error);
        bool nearFinite = nearAccepted && error.empty()
            && nearClipped.SegmentCount == 8;
        for (size_t segment = 0; segment < nearClipped.SegmentCount; ++segment)
            for (float value : nearClipped.Segments[segment].Values)
                nearFinite = nearFinite && std::isfinite(value)
                    && value >= 0.0f && value <= 1.0f;

        SceneRasterFrame missingSelection = frame;
        missingSelection.DebugVisualization.SelectedEntity = 999;
        SceneDebugOverlayFrame absent;
        const bool missingAccepted = TryPrepareSceneDebugOverlay(
                missingSelection, visibleBounds, 800, 600, absent, error)
            && !absent.HasPostToneMapOverlay()
            && absent.SettingsGeneration == frame.DebugVisualizationGeneration;
        SceneRasterFrame disabledSelection = frame;
        disabledSelection.DebugVisualization.ShowSelectedBounds = false;
        const bool disabledAccepted = TryPrepareSceneDebugOverlay(
                disabledSelection, visibleBounds, 800, 600, absent, error)
            && !absent.HasPostToneMapOverlay();

        SceneDebugOverlayGpuConstants gpu;
        const bool gpuAccepted = TryBuildSceneDebugOverlayGpuConstants(
                projected, gpu, error)
            && error.empty()
            && sizeof(SceneDebugOverlayGpuConstants) == 352
            && gpu.OverlayState[0]
                == static_cast<float>(SceneDebugOverlayFrame::MaximumSegmentCount)
            && gpu.OverlayState[1] == 800.0f
            && gpu.OverlayState[2] == 600.0f
            && gpu.OverlayState[3] == 2.0f
            && gpu.OverlayColorAndOpacity[0] == 69.0f / 255.0f
            && gpu.OverlayColorAndOpacity[1] == 133.0f / 255.0f
            && gpu.OverlayColorAndOpacity[2] == 179.0f / 255.0f
            && gpu.OverlayColorAndOpacity[3] == 0.92f
            && gpu.OccludedState[0] == 0.0f
            && gpu.OccludedState[1] == 0.25f && gpu.OccludedState[2] == 1.0f
            && gpu.DepthState[0] == 1.001f && gpu.DepthState[1] == -0.1001f;

        SceneRasterFrame unmappedDepth = frame;
        unmappedDepth.ProjectionDepthScale = 0.0f;
        unmappedDepth.ProjectionDepthOffset = 0.0f;
        SceneDebugOverlayFrame preservedUnmapped = projected;
        preservedUnmapped.SettingsGeneration = 4242;
        const bool unmappedRejected = !TryPrepareSceneDebugOverlay(
                unmappedDepth, visibleBounds, 800, 600, preservedUnmapped, error)
            && !error.empty() && preservedUnmapped.SettingsGeneration == 4242
            && preservedUnmapped.SegmentCount == projected.SegmentCount;

        SceneDebugOverlayFrame preservedOverlay = projected;
        preservedOverlay.SettingsGeneration = 991;
        const std::vector<SceneObjectBounds> malformedBounds {
            { { -0.5f, -0.25f, 0.25f },
                { std::numeric_limits<float>::quiet_NaN(), 0.75f, 0.75f } }
        };
        const bool malformedRejected = !TryPrepareSceneDebugOverlay(
                frame, malformedBounds, 800, 600, preservedOverlay, error)
            && !error.empty() && preservedOverlay.SettingsGeneration == 991
            && preservedOverlay.SegmentCount == projected.SegmentCount;
        SceneDebugOverlayGpuConstants preservedGpu;
        preservedGpu.OverlayState[0] = 991.0f;
        SceneDebugOverlayFrame malformedGpu = projected;
        malformedGpu.Segments[0].Values[0] = 1.01f;
        const bool malformedGpuRejected = !TryBuildSceneDebugOverlayGpuConstants(
                malformedGpu, preservedGpu, error)
            && !error.empty() && preservedGpu.OverlayState[0] == 991.0f;
        SceneDebugOverlayFrame empty = projected;
        empty.SegmentCount = 0;
        const bool emptyGpuRejected = !TryBuildSceneDebugOverlayGpuConstants(
                empty, preservedGpu, error)
            && preservedGpu.OverlayState[0] == 991.0f;

        return Expect(projectedNormalized,
                "a selected identity-space AABB projects all twelve normalized viewport edges")
            && Expect(nearFinite,
                "an AABB crossing the zero-to-one near plane clips to eight finite visible edges")
            && Expect(missingAccepted && disabledAccepted,
                "missing or disabled selection publishes an explicit overlay-free frame")
            && Expect(gpuAccepted,
                "overlay constants preserve every edge plus exact color, opacity, viewport, and thickness state")
            && Expect(malformedRejected && malformedGpuRejected && emptyGpuRejected
                    && unmappedRejected,
                "malformed bounds, a missing perspective depth mapping, and empty or out-of-range GPU inputs reject without replacing caller state");
    }

    bool TestSceneDebugOverlayDepthIsPerspectiveCorrectAndOcclusionToleranceHolds()
    {
        using namespace Engine;
        using Style = SceneDebugOverlayStyle;
        constexpr double nearPlane = 0.1;
        constexpr double farPlane = 100.0;
        const Math::Mat4 projection = Math::PerspectiveLH(
            Math::DegreesToRadians(60.0f), 4.0f / 3.0f,
            static_cast<float>(nearPlane), static_cast<float>(farPlane));
        // Independent closed form from near and far, not from the matrix entries
        // the implementation reads: ndc = far / (far - near) * (1 - near / z).
        const auto expectedNdc = [](double viewDepth)
        {
            return farPlane / (farPlane - nearPlane) * (1.0 - nearPlane / viewDepth);
        };

        SceneRasterFrame frame;
        frame.HasValidView = true;
        frame.DebugVisualization.SelectedEntity = 7;
        frame.DebugVisualization.ShowSelectedBounds = true;
        frame.DebugVisualization.ShowOccludedSelectionBounds = true;
        frame.ProjectionDepthScale = projection.Values[10];
        frame.ProjectionDepthOffset = projection.Values[14];
        SceneRasterInstance selected;
        selected.SourceEntity = 7;
        selected.ModelViewProjection = Math::Multiply(
            Math::Translation({ 0.0f, 0.0f, 5.0f }), projection);
        frame.Instances.push_back(selected);
        const std::vector<SceneObjectBounds> bounds {
            { { -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f } }
        };
        std::string error;
        SceneDebugOverlayFrame overlay;
        const bool prepared = TryPrepareSceneDebugOverlay(
            frame, bounds, 640, 480, overlay, error);
        u32 frontEdges = 0, backEdges = 0, connectingEdges = 0;
        bool endpointDepthsExact = prepared && overlay.SegmentCount == 12;
        const double frontNdc = expectedNdc(4.5);
        const double backNdc = expectedNdc(5.5);
        for (u32 segment = 0; endpointDepthsExact && segment < overlay.SegmentCount; ++segment)
        {
            const double first = overlay.Segments[segment].Depth[0];
            const double second = overlay.Segments[segment].Depth[1];
            const bool firstFront = std::abs(first - frontNdc) < 2.0e-6;
            const bool firstBack = std::abs(first - backNdc) < 2.0e-6;
            const bool secondFront = std::abs(second - frontNdc) < 2.0e-6;
            const bool secondBack = std::abs(second - backNdc) < 2.0e-6;
            if (firstFront && secondFront) ++frontEdges;
            else if (firstBack && secondBack) ++backEdges;
            else if ((firstFront && secondBack) || (firstBack && secondFront)) ++connectingEdges;
            else endpointDepthsExact = false;
        }
        endpointDepthsExact = endpointDepthsExact && frontEdges == 4
            && backEdges == 4 && connectingEdges == 4;

        // The shader interpolates inverse view depth linearly in screen space.
        // Ground truth: walk the world-space connecting edge at (0.5, 0.5) and
        // compare against the interpolation at the matching screen parameter.
        SceneDebugOverlayGpuConstants gpu;
        const bool gpuBuilt = prepared && TryBuildSceneDebugOverlayGpuConstants(
            overlay, gpu, error);
        bool interpolationMatchesGroundTruth = gpuBuilt;
        for (u32 segment = 0; gpuBuilt && segment < overlay.SegmentCount; ++segment)
        {
            const float* depths = &gpu.SegmentDepths[segment / 2][(segment % 2) * 2];
            const double u0 = depths[0];
            const double u1 = depths[1];
            if (std::abs(u0 - u1) < 1.0e-6)
                continue;
            const double x0 = overlay.Segments[segment].Values[0];
            const double x1 = overlay.Segments[segment].Values[2];
            const double y0 = overlay.Segments[segment].Values[1];
            const double y1 = overlay.Segments[segment].Values[3];
            const bool useX = std::abs(x1 - x0) >= std::abs(y1 - y0);
            for (double lambda : { 0.25, 0.5, 0.75 })
            {
                const double viewDepth0 = 1.0 / u0;
                const double viewDepth1 = 1.0 / u1;
                const double viewDepth = viewDepth0 + (viewDepth1 - viewDepth0) * lambda;
                // Screen coordinate of the world point at that view depth: both
                // x and y scale by the corner's lateral offset over view depth.
                const double lateral0 = useX ? (x0 - 0.5) * 2.0 * viewDepth0
                    : (0.5 - y0) * 2.0 * viewDepth0;
                const double lateral1 = useX ? (x1 - 0.5) * 2.0 * viewDepth1
                    : (0.5 - y1) * 2.0 * viewDepth1;
                const double lateral = lateral0 + (lateral1 - lateral0) * lambda;
                const double screen = lateral / viewDepth;
                const double screen0 = useX ? (x0 - 0.5) * 2.0 : (0.5 - y0) * 2.0;
                const double screen1 = useX ? (x1 - 0.5) * 2.0 : (0.5 - y1) * 2.0;
                const double t = (screen - screen0) / (screen1 - screen0);
                const double interpolated = u0 + (u1 - u0) * t;
                interpolationMatchesGroundTruth = interpolationMatchesGroundTruth
                    && std::abs(interpolated * viewDepth - 1.0) < 1.0e-4;
            }
        }

        // Occlusion tolerance. A float32 D32 value near one resolves 2^-24, and
        // the edge itself is computed in float32 from the same matrices. Sweep
        // view depth across the whole frustum and require: an edge lying on a
        // face (agreeing to 8 quantization steps, the worst case a float32 MVP
        // chain produces) stays visible, and a real occluder 1 percent nearer
        // than the edge hides it, at every depth.
        const float depthScale = static_cast<float>(farPlane / (farPlane - nearPlane));
        const float depthOffset = -static_cast<float>(nearPlane * farPlane / (farPlane - nearPlane));
        bool onFaceStaysVisible = true;
        bool occluderHides = true;
        bool nearerEdgeStaysVisible = true;
        for (double viewDepth = 0.12; viewDepth < 99.0; viewDepth *= 1.07)
        {
            const float edgeNdc = static_cast<float>(expectedNdc(viewDepth));
            const float edgeU = SceneDebugInverseViewDepth(edgeNdc, depthScale, depthOffset);
            for (int step = -8; step <= 8; ++step)
            {
                const float sceneNdc = std::min(1.0f, edgeNdc
                    + static_cast<float>(step) * static_cast<float>(Style::DepthQuantizationStep));
                const float sceneU = SceneDebugInverseViewDepth(sceneNdc, depthScale, depthOffset);
                onFaceStaysVisible = onFaceStaysVisible
                    && IsSceneDebugEdgeVisible(edgeU, sceneU, 0.0f, depthOffset);
            }
            const float occluderNdc = static_cast<float>(expectedNdc(viewDepth * 0.99));
            const float occluderU = SceneDebugInverseViewDepth(occluderNdc, depthScale, depthOffset);
            occluderHides = occluderHides
                && !IsSceneDebugEdgeVisible(edgeU, occluderU, 0.0f, depthOffset);
            const float behindNdc = static_cast<float>(expectedNdc(viewDepth * 1.5));
            const float behindU = SceneDebugInverseViewDepth(behindNdc, depthScale, depthOffset);
            nearerEdgeStaysVisible = nearerEdgeStaysVisible
                && IsSceneDebugEdgeVisible(edgeU, behindU, 0.0f, depthOffset);
        }

        // Slope: inverse depth is affine on a planar face, so an edge lying on a
        // face with gradient g differs from the face at a pixel d away by g * d.
        // Covered fringe pixels (d up to 2.75) stay visible; d = 3.5 px does not.
        const float sceneU = 0.2f;
        const float gradient = 0.01f;
        const bool slopeCovered =
            IsSceneDebugEdgeVisible(sceneU - gradient * 2.75f, sceneU, gradient, depthOffset)
            && !IsSceneDebugEdgeVisible(sceneU - gradient * 3.5f - 0.01f * sceneU, sceneU,
                gradient, depthOffset);

        SceneDebugOverlayFrame hidden = overlay;
        hidden.Settings.ShowOccludedSelectionBounds = false;
        SceneDebugOverlayGpuConstants hiddenGpu;
        const bool settingFlows = gpuBuilt
            && gpu.OccludedState[0] == 1.0f
            && TryBuildSceneDebugOverlayGpuConstants(hidden, hiddenGpu, error)
            && hiddenGpu.OccludedState[0] == 0.0f
            && hiddenGpu.OccludedState[1] == Style::OccludedOpacity
            && hiddenGpu.OccludedState[2] == Style::OccludedThicknessPixels
            && Style::OccludedOpacity < 0.3f && Style::OccludedOpacity > 0.2f
            && Style::OccludedThicknessPixels < Style::VisibleThicknessPixels;

        SceneDebugOverlayFrame badDepth = overlay;
        badDepth.Segments[3].Depth[1] = 1.5f;
        SceneDebugOverlayGpuConstants preserved;
        preserved.OverlayState[0] = 991.0f;
        SceneDebugOverlayFrame badMapping = overlay;
        badMapping.DepthScale = 0.5f;
        const bool badRejected = !TryBuildSceneDebugOverlayGpuConstants(badDepth, preserved, error)
            && preserved.OverlayState[0] == 991.0f
            && !TryBuildSceneDebugOverlayGpuConstants(badMapping, preserved, error)
            && preserved.OverlayState[0] == 991.0f;

        return Expect(endpointDepthsExact,
                "selected-bounds endpoints carry the exact zero-to-one NDC depth of the perspective closed form (four front, four back, four connecting edges)")
            && Expect(interpolationMatchesGroundTruth,
                "inverse view depth interpolated in screen space reproduces world-space ground truth along perspective edges")
            && Expect(onFaceStaysVisible && nearerEdgeStaysVisible,
                "an edge lying on a face stays visible within 8 depth quantization steps at every depth, and an edge in front of a farther surface stays visible")
            && Expect(occluderHides,
                "a surface 1 percent nearer than the edge hides it at every depth")
            && Expect(slopeCovered,
                "the slope term covers the 2.75 px antialias footprint on a sloped face but not 3.5 px")
            && Expect(settingFlows && badRejected,
                "the occluded setting reaches the GPU constants with dim thin style, and invalid depth or mapping rejects transactionally");
    }

    bool TestSceneSkyAtmospherePreparationIsDeterministicAndBounded()
    {
        using namespace Engine;
        SceneRenderSnapshot snapshot;
        snapshot.FrameIndex = 450;
        SceneRenderView view;
        view.Camera = BuildCameraView({}, {}, {}, 16.0f / 9.0f, {});
        snapshot.Views.push_back(view);

        SceneRenderLight point;
        point.SourceEntity = 40;
        point.Type = LightType::Point;
        point.PhotometricUnit = LightPhotometricUnit::Lumens;
        point.PhotometricValue = 500.0;
        SceneRenderLight sun;
        sun.SourceEntity = 41;
        sun.Type = LightType::Directional;
        sun.PhotometricUnit = LightPhotometricUnit::Lux;
        sun.PhotometricValue = 100000.0;
        sun.Transform.RotationDegrees = { 45.0f, 0.0f, 0.0f };
        snapshot.Lights = { point, sun };

        SceneSkyAtmosphereFrame full;
        std::string error;
        const bool accepted = TryPrepareSceneSkyAtmosphere(
            snapshot, 0, full, error);
        const auto near = [](float left, float right, float tolerance)
        { return std::abs(left - right) <= tolerance; };
        const bool model = accepted && error.empty() && full.Enabled
            && full.SunEntity == 41 && full.SunLightIndex == 1
            && near(full.Settings.Turbidity, 3.0f, 0.0f)
            && near(full.Settings.GroundColor.Y, 0.1f, 0.0f)
            && near(full.SunAngularRadiusRadians,
                Math::DegreesToRadians(0.266f), 0.0000001f)
            && near(full.SunZenithRadians,
                Math::DegreesToRadians(45.0f), 0.000001f)
            && near(full.SurfaceToSunWorld.X, 0.0f, 0.000001f)
            && near(full.SurfaceToSunWorld.Y, 0.70710677f, 0.000001f)
            && near(full.SurfaceToSunWorld.Z, -0.70710677f, 0.000001f)
            // Path-traced reference (Tests/Reference/SkyPathTracer.cpp), sun at 45
            // degrees: 0.62479 of the sunlight above the atmosphere reaches the ground,
            // and the sky adds 0.13417, 0.1713, 0.23143 of it as diffuse light.
            && near(full.SunIlluminanceAboveAtmosphere, 100000.0f / 0.62479f, 1600.0f)
            && near(full.UpperDiffuseIrradiance.X, 0.13417f * 100000.0f / 0.62479f, 2150.0f)
            && near(full.UpperDiffuseIrradiance.Y, 0.1713f * 100000.0f / 0.62479f, 2750.0f)
            && near(full.UpperDiffuseIrradiance.Z, 0.23143f * 100000.0f / 0.62479f, 3700.0f)
            && full.CameraAltitudeMeters == 1.0f
            && full.UpperDiffuseIrradiance.X > 0.0f
            && full.UpperDiffuseIrradiance.Y > 0.0f
            && full.UpperDiffuseIrradiance.Z > 0.0f
            // By hand: 100000 lux at 45 degrees puts 100000 * 0.70710678 lux on
            // the ground, and a 0.1 albedo returns 7071.068 of it plus a tenth of the sky.
            && near(full.LowerDiffuseIrradiance.X - full.UpperDiffuseIrradiance.X * 0.1f, 7071.068f, 0.02f)
            && near(full.LowerDiffuseIrradiance.Y - full.UpperDiffuseIrradiance.Y * 0.1f, 7071.068f, 0.02f)
            && near(full.LowerDiffuseIrradiance.Z - full.UpperDiffuseIrradiance.Z * 0.1f, 7071.068f, 0.02f)
            && near(full.GroundRadiance.X * 3.14159265f, full.LowerDiffuseIrradiance.X, 0.02f)
            && IsValidSceneSkyAtmosphereFrame(full);

        // By hand: Rec.709 luminance of (1, 0.5, 0.25) is 0.2126 + 0.3576 + 0.01805
        // = 0.58825, so the ground bounce is 7071.0678 / 0.58825 = 12020.51 times the tint.
        SceneRenderSnapshot tintedSnapshot = snapshot;
        tintedSnapshot.Lights[1].Color = { 1.0f, 0.5f, 0.25f };
        SceneSkyAtmosphereFrame tinted;
        const bool tintedBounce = TryPrepareSceneSkyAtmosphere(tintedSnapshot, 0, tinted, error)
            && near(tinted.LowerDiffuseIrradiance.X - tinted.UpperDiffuseIrradiance.X * 0.1f, 12020.51f, 0.05f)
            && near(tinted.LowerDiffuseIrradiance.Y - tinted.UpperDiffuseIrradiance.Y * 0.1f, 6010.26f, 0.05f)
            && near(tinted.LowerDiffuseIrradiance.Z - tinted.UpperDiffuseIrradiance.Z * 0.1f, 3005.13f, 0.05f);

        SceneRenderSnapshot halfSnapshot = snapshot;
        halfSnapshot.Lights[1].PhotometricValue = 50000.0;
        SceneSkyAtmosphereFrame half;
        const bool halfAccepted = TryPrepareSceneSkyAtmosphere(
            halfSnapshot, 0, half, error);
        const bool scales = halfAccepted && half.Enabled
            && half.Scattering.Multiple == full.Scattering.Multiple
            && near(half.SunIlluminanceAboveAtmosphere,
                full.SunIlluminanceAboveAtmosphere * 0.5f, 0.01f)
            && near(half.SunRadiance.X, full.SunRadiance.X * 0.5f, 8.0f)
            && near(half.UpperDiffuseIrradiance.X,
                full.UpperDiffuseIrradiance.X * 0.5f, 0.02f)
            && near(half.UpperDiffuseIrradiance.Y,
                full.UpperDiffuseIrradiance.Y * 0.5f, 0.02f)
            && near(half.UpperDiffuseIrradiance.Z,
                full.UpperDiffuseIrradiance.Z * 0.5f, 0.02f);

        SceneSkyAtmosphereGpuConstants gpu;
        const bool gpuBuilt = TryBuildSceneSkyAtmosphereGpuConstants(
                full, 1.0f / 2048.0f, gpu, error)
            && sizeof(SceneSkyAtmosphereGpuConstants) == 3952
            && gpu.ProjectionAndExposure[0] == full.TanHalfVerticalFov
            && gpu.ProjectionAndExposure[1] == full.AspectRatio
            && gpu.ProjectionAndExposure[2] == 1.0f / 2048.0f
            && gpu.ViewUpAndEnabled[3] == 1.0f
            && gpu.ProjectionAndExposure[3] == full.CameraAltitudeMeters
            && gpu.SkyTable[0][0] == full.Scattering.Rayleigh[0][0] * full.SunIlluminanceAboveAtmosphere
            && gpu.SkyTable[80][1] == full.Scattering.Mie[0][1] * full.SunIlluminanceAboveAtmosphere
            && gpu.SkyTable[239][2] == full.Scattering.Multiple[79][2] * full.SunIlluminanceAboveAtmosphere
            && gpu.MieExtinction[1] == GetSkyExtinction().Mie[1];

        SceneSurfaceConstants surface;
        const bool surfaceApplied = TryApplySceneSkyIrradianceConstants(
                full, surface)
            && sizeof(SceneSurfaceConstants) == 512
            && offsetof(SceneSurfaceConstants, SkyIrradianceUpper) == 480
            && offsetof(SceneSurfaceConstants, SkyIrradianceLower) == 496
            && surface.SkyIrradianceUpper[0]
                == full.UpperDiffuseIrradiance.X
            && surface.SkyIrradianceUpper[3] == 1.0f
            && surface.SkyIrradianceLower[2]
                == full.LowerDiffuseIrradiance.Z
            && surface.SkyIrradianceLower[3] == 0.0f;

        SceneRenderSnapshot night = snapshot;
        night.Lights[1].Transform.RotationDegrees.X = -15.0f;
        SceneSkyAtmosphereFrame disabled;
        const bool nightAccepted = TryPrepareSceneSkyAtmosphere(
                night, 0, disabled, error)
            && !disabled.Enabled && IsValidSceneSkyAtmosphereFrame(disabled);
        SceneSurfaceConstants disabledSurface = surface;
        const bool disabledClears = nightAccepted
            && TryApplySceneSkyIrradianceConstants(disabled, disabledSurface)
            && disabledSurface.SkyIrradianceUpper[0] == 0.0f
            && disabledSurface.SkyIrradianceUpper[3] == 0.0f
            && disabledSurface.SkyIrradianceLower[2] == 0.0f;

        SceneSkyAtmosphereFrame preserved = full;
        SceneRenderSnapshot invalid = snapshot;
        invalid.Views[0].Camera.Projection.Values[5] =
            std::numeric_limits<float>::quiet_NaN();
        const bool invalidRejected = !TryPrepareSceneSkyAtmosphere(
                invalid, 0, preserved, error)
            && preserved.SunEntity == full.SunEntity && preserved.Enabled
            && !error.empty();
        SceneSkyAtmosphereGpuConstants preservedGpu;
        preservedGpu.ViewUpAndEnabled[3] = 77.0f;
        const bool invalidGpuRejected = !TryBuildSceneSkyAtmosphereGpuConstants(
                full, 0.0f, preservedGpu, error)
            && preservedGpu.ViewUpAndEnabled[3] == 77.0f;

        return Expect(model,
                "the first directional lights the fixed clear sky and finite upper/lower irradiance")
            && Expect(tintedBounce, "the ground returns the tinted sun as well as the sky")
            && Expect(scales,
                "sky luminance, sun radiance, and diffuse irradiance scale linearly with authored lux")
            && Expect(gpuBuilt && surfaceApplied,
                "sky GPU and exact 512-byte surface constants preserve model, exposure, and irradiance inputs")
            && Expect(disabledClears,
                "a below-horizon sun publishes an explicit disabled sky and clears stale indirect input")
            && Expect(invalidRejected && invalidGpuRejected,
                "invalid sky projection or exposure rejects transactionally without replacing caller state");
    }

    bool TestSceneShadowMapPreparationIsStableAndExplicit()
    {
        using namespace Engine;
        SceneRasterFrame frame;
        frame.HasValidView = true;
        SceneMaterialRow errorRow;
        errorRow.Id = 0;
        errorRow.IsError = true;
        SceneMaterialRow opaqueRow;
        opaqueRow.Id = 1;
        opaqueRow.IsError = false;
        opaqueRow.Material.AlphaMode = MaterialAlphaMode::Opaque;
        SceneMaterialRow maskedRow = opaqueRow;
        maskedRow.Id = 2;
        maskedRow.Material.AlphaMode = MaterialAlphaMode::Mask;
        SceneMaterialRow blendedRow = opaqueRow;
        blendedRow.Id = 3;
        blendedRow.Material.AlphaMode = MaterialAlphaMode::Blend;
        // Glass casts no shadow in any alpha mode.
        SceneMaterialRow glassRow = maskedRow;
        glassRow.Id = 4;
        glassRow.Material.Transmission = 0.5f;
        frame.MaterialRows = { errorRow, opaqueRow, maskedRow, blendedRow, glassRow };
        const auto instance = [](u32 materialId, bool casts, Math::Vec3 translation)
        {
            SceneRasterInstance result;
            result.MaterialId = materialId;
            result.CastsShadows = casts;
            result.CameraRelativeModel = Math::Translation(translation);
            return result;
        };
        frame.Instances = {
            instance(1, true, { -2.0f, 0.0f, 4.0f }),
            instance(2, true, { 0.0f, 0.0f, 4.0f }),
            instance(3, true, { 2.0f, 0.0f, 4.0f }),
            instance(1, false, { 0.0f, 2.0f, 4.0f }),
            instance(0, true, { 0.0f, -2.0f, 4.0f }),
            instance(4, true, { 0.0f, 0.0f, 5.0f })
        };
        ClusteredLightRecord light;
        light.SourceEntity = 91;
        light.Type = LightType::Directional;
        light.WorldDirection = { 0.25f, -0.75f, 0.5f };
        light.CastsShadows = true;
        frame.LightGrid.Lights = { light };
        frame.LightGrid.GlobalLightIndices = { 0 };
        const std::vector<SceneObjectBounds> bounds(frame.Instances.size(),
            { { -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f } });

        SceneShadowMapFrame prepared;
        std::string error;
        const bool accepted = TryPrepareSceneShadowMap(
            frame, bounds, kSceneShadowMapResolution, prepared, error);
        const bool classified = accepted && error.empty() && prepared.Enabled
            && prepared.Resolution == kSceneShadowMapResolution
            && prepared.PrimaryLightIndex == 0 && prepared.PrimaryLightEntity == 91
            && prepared.EligibleDirectionalLightCount == 1
            && prepared.OpaqueCasterCount == 1
            && prepared.AlphaTestedCasterCount == 1
            && prepared.ConservativeErrorCasterCount == 1
            && prepared.BlendExcludedCount == 2
            && prepared.ComponentExcludedCount == 1
            && prepared.Casters.size() == 3
            && prepared.Casters[0].InstanceIndex == 0
            && prepared.Casters[0].Mode == SceneShadowCasterMode::Opaque
            && prepared.Casters[1].InstanceIndex == 1
            && prepared.Casters[1].Mode == SceneShadowCasterMode::AlphaTested
            && prepared.Casters[2].InstanceIndex == 4
            && prepared.Casters[2].Mode == SceneShadowCasterMode::ConservativeError
            && prepared.WorldUnitsPerTexel > 0.0f
            && prepared.ConstantDepthBias > 0.0f
            && prepared.SlopeDepthBias > prepared.ConstantDepthBias
            // At least two texels of depth, or large receivers show acne.
            && prepared.ConstantDepthBias >= 1.999f * prepared.WorldUnitsPerTexel
                * std::hypot(prepared.CameraRelativeToShadowClip.Values[2],
                    prepared.CameraRelativeToShadowClip.Values[6],
                    prepared.CameraRelativeToShadowClip.Values[10]);

        SceneRasterFrame rebased = frame;
        constexpr float originShift = 123.25f;
        for (SceneRasterInstance& item : rebased.Instances)
            item.CameraRelativeModel = Math::Multiply(item.CameraRelativeModel,
                Math::Translation({ -originShift, 0.0f, 0.0f }));
        SceneShadowMapFrame rebasedPrepared;
        const bool rebasedAccepted = TryPrepareSceneShadowMap(
            rebased, bounds, kSceneShadowMapResolution, rebasedPrepared, error);
        float maximumClipDelta = 0.0f;
        if (rebasedAccepted && rebasedPrepared.Casters.size() == prepared.Casters.size())
        {
            for (size_t casterIndex = 0; casterIndex < prepared.Casters.size(); ++casterIndex)
                for (size_t component = 0; component < 16; ++component)
                    maximumClipDelta = std::max(maximumClipDelta,
                        std::abs(prepared.Casters[casterIndex].ModelToShadowClip.Values[component]
                            - rebasedPrepared.Casters[casterIndex].ModelToShadowClip.Values[component]));
        }
        const bool stabilized = rebasedAccepted && rebasedPrepared.Enabled
            && maximumClipDelta <= 2.0f / static_cast<float>(kSceneShadowMapResolution);

        SceneSurfaceConstants shadowConstants;
        const bool constantsApplied = TryApplySceneShadowMapConstants(
                frame.Instances[0], prepared, SceneShadowCasterMode::Opaque,
                shadowConstants)
            && shadowConstants.ShadowState[0] == 1u
            && shadowConstants.ShadowState[1] == prepared.PrimaryLightIndex
            && shadowConstants.ShadowState[2] == kSceneShadowMapResolution
            && shadowConstants.ShadowState[3]
                == static_cast<u32>(SceneShadowCasterMode::Opaque)
            && shadowConstants.ShadowParameters[0]
                == 1.0f / static_cast<float>(kSceneShadowMapResolution)
            && shadowConstants.ShadowParameters[1] == prepared.ConstantDepthBias
            && shadowConstants.ShadowParameters[2] == prepared.SlopeDepthBias
            && shadowConstants.ShadowParameters[3] == prepared.WorldUnitsPerTexel;
        SceneSurfaceConstants preservedConstants;
        preservedConstants.ShadowState[0] = 77u;
        SceneShadowMapFrame invalidShadow = prepared;
        invalidShadow.Resolution = 0;
        const bool invalidConstantsRejected = !TryApplySceneShadowMapConstants(
                frame.Instances[0], invalidShadow, SceneShadowCasterMode::Opaque,
                preservedConstants)
            && preservedConstants.ShadowState[0] == 77u;

        SceneShadowMapFrame preserved;
        preserved.Enabled = true;
        preserved.PrimaryLightEntity = 777;
        std::vector<SceneObjectBounds> invalidBounds = bounds;
        invalidBounds[0].Minimum.X = std::numeric_limits<float>::quiet_NaN();
        const bool invalidRejected = !TryPrepareSceneShadowMap(
                frame, invalidBounds, kSceneShadowMapResolution, preserved, error)
            && preserved.Enabled && preserved.PrimaryLightEntity == 777
            && !error.empty();

        SceneRasterFrame unshadowed = frame;
        unshadowed.LightGrid.Lights[0].CastsShadows = false;
        SceneShadowMapFrame disabled;
        const bool disabledAccepted = TryPrepareSceneShadowMap(
                unshadowed, bounds, kSceneShadowMapResolution, disabled, error)
            && !disabled.Enabled && disabled.Casters.empty()
            && disabled.PrimaryLightIndex == std::numeric_limits<u32>::max();
        SceneSurfaceConstants disabledConstants;
        const bool disabledConstantsApplied = disabledAccepted
            && TryApplySceneShadowMapConstants(frame.Instances[0], disabled,
                SceneShadowCasterMode::Excluded, disabledConstants)
            && disabledConstants.ShadowState[0] == 0u
            && disabledConstants.ShadowState[1] == std::numeric_limits<u32>::max()
            && disabledConstants.ShadowState[2] == kSceneShadowMapResolution
            && disabledConstants.ShadowState[3]
                == static_cast<u32>(SceneShadowCasterMode::Excluded)
            && disabledConstants.ShadowParameters[1] == 0.0f
            && disabledConstants.ShadowParameters[2] == 0.0f
            && disabledConstants.ShadowParameters[3] == 0.0f;

        return Expect(classified,
                "shadow preparation selects one stable directional and classifies every caster/material mode")
            && Expect(stabilized,
                "camera-origin rebasing preserves caster clip transforms within one stabilized texel")
            && Expect(constantsApplied && invalidConstantsRejected,
                "shadow constants publish the exact receiver/caster ABI and reject invalid input transactionally")
            && Expect(invalidRejected,
                "invalid shadow bounds reject transactionally without replacing the previous publication")
            && Expect(disabledConstantsApplied,
                "a scene without a shadow-enabled directional publishes explicit disabled frame and shader constants");
    }

    // One 1 m caster at casterPosition over a 2 km ground at y=0 that casts nothing.
    bool PrepareShadowOverLargeGround(const Engine::Math::Vec3& casterPosition, bool groundPresent,
        bool casterCasts, Engine::SceneShadowMapFrame& outShadow)
    {
        using namespace Engine;
        SceneRasterFrame frame;
        frame.HasValidView = true;
        SceneMaterialRow opaque;
        opaque.IsError = false;
        opaque.Material.AlphaMode = MaterialAlphaMode::Opaque;
        frame.MaterialRows = { opaque };
        SceneRasterInstance caster;
        caster.MaterialId = 0;
        caster.CastsShadows = casterCasts;
        caster.CameraRelativeModel = Math::Translation(casterPosition);
        frame.Instances = { caster };
        std::vector<SceneObjectBounds> bounds { { { -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f } } };
        if (groundPresent)
        {
            SceneRasterInstance ground;
            ground.MaterialId = 0;
            ground.CastsShadows = false;
            ground.CameraRelativeModel = Math::Mat4::Identity();
            frame.Instances.push_back(ground);
            bounds.push_back({ { -1000.0f, 0.0f, -1000.0f }, { 1000.0f, 0.0f, 1000.0f } });
        }
        ClusteredLightRecord light;
        light.SourceEntity = 7;
        light.Type = LightType::Directional;
        light.WorldDirection = { 0.6f, -0.8f, 0.0f };
        light.CastsShadows = true;
        frame.LightGrid.Lights = { light };
        frame.LightGrid.GlobalLightIndices = { 0 };
        std::string error;
        return TryPrepareSceneShadowMap(frame, bounds, kSceneShadowMapResolution, outShadow, error);
    }

    bool TestSceneShadowMapFitsCastersAndReachesEveryReceiver()
    {
        using namespace Engine;
        const auto project = [](const SceneShadowMapFrame& shadow, const Math::Vec3& point)
        {
            const float* m = shadow.CameraRelativeToShadowClip.Values;
            return Math::Vec3 {
                point.X * m[0] + point.Y * m[4] + point.Z * m[8] + m[12],
                point.X * m[1] + point.Y * m[5] + point.Z * m[9] + m[13],
                point.X * m[2] + point.Y * m[6] + point.Z * m[10] + m[14] };
        };
        SceneShadowMapFrame alone, grounded, high, moved, empty;
        const bool prepared = PrepareShadowOverLargeGround({ 0.0f, 0.5f, 0.0f }, false, true, alone)
            && PrepareShadowOverLargeGround({ 0.0f, 0.5f, 0.0f }, true, true, grounded)
            && PrepareShadowOverLargeGround({ 0.0f, 80.0f, 0.0f }, true, true, high)
            && PrepareShadowOverLargeGround({ 0.37f, 0.5f, -0.21f }, true, true, moved)
            && alone.Enabled && grounded.Enabled && high.Enabled && moved.Enabled;
        const bool sameDetail = prepared && grounded.WorldUnitsPerTexel == alone.WorldUnitsPerTexel
            && grounded.WorldUnitsPerTexel < 0.005f;
        // Depth covers the far corners of the ground on both sides of the light.
        const Math::Vec3 west = project(grounded, { -1000.0f, 0.0f, 0.0f });
        const Math::Vec3 east = project(grounded, { 1000.0f, 0.0f, 0.0f });
        const bool depthCovers = prepared && west.Z > 0.0f && west.Z < 1.0f && east.Z > 0.0f && east.Z < 1.0f;
        // From 80 m up, a (0.6, -0.8, 0) light throws the shadow 60 m sideways.
        const Math::Vec3 casterClip = project(high, { 0.0f, 80.0f, 0.0f });
        const Math::Vec3 shadowClip = project(high, { 60.0f, 0.0f, 0.0f });
        const bool distantShadowFound = prepared && std::abs(shadowClip.X) < 1.0f && std::abs(shadowClip.Y) < 1.0f
            && std::abs(shadowClip.X - casterClip.X) < 0.001f && std::abs(shadowClip.Y - casterClip.Y) < 0.001f
            && shadowClip.Z > casterClip.Z + high.SlopeDepthBias && shadowClip.Z < 1.0f;
        // The same world point keeps its place inside a texel when the caster moves.
        const auto fraction = [&](const SceneShadowMapFrame& shadow, bool vertical)
        {
            const Math::Vec3 clip = project(shadow, { 0.0f, 0.0f, 0.0f });
            const double texel = (static_cast<double>(vertical ? clip.Y : clip.X) * 0.5 + 0.5) * shadow.Resolution;
            return texel - std::floor(texel);
        };
        const auto wrapped = [](double a, double b)
        { const double d = std::abs(a - b); return std::min(d, 1.0 - d); };
        const bool stable = prepared && moved.WorldUnitsPerTexel == grounded.WorldUnitsPerTexel
            && wrapped(fraction(moved, false), fraction(grounded, false)) < 0.02
            && wrapped(fraction(moved, true), fraction(grounded, true)) < 0.02;
        // A long depth range must not turn the bias into a visible gap.
        const float depthRange = 1.0f / std::hypot(grounded.CameraRelativeToShadowClip.Values[2],
            grounded.CameraRelativeToShadowClip.Values[6], grounded.CameraRelativeToShadowClip.Values[10]);
        const bool attached = prepared && grounded.ConstantDepthBias * depthRange < 0.02f;
        const bool noCasters = PrepareShadowOverLargeGround({ 0.0f, 0.5f, 0.0f }, true, false, empty)
            && !empty.Enabled && empty.Casters.empty();
        return Expect(sameDetail, "a ground that casts nothing does not cost shadow detail")
            && Expect(depthCovers, "the shadow depth range reaches both ends of a large receiver")
            && Expect(distantShadowFound, "a shadow far from its caster falls inside the map, behind the caster")
            && Expect(stable, "a moving caster keeps the texel size and the world-fixed texel grid")
            && Expect(attached, "the depth bias stays under two centimetres on a kilometre-long range")
            && Expect(noCasters, "receivers without a caster publish a valid disabled shadow");
    }

    bool TestNewSceneHasLitGroundAndRoomForAnImport()
    {
        using namespace Engine;
        AssetRegistry registry;
        DefaultScene::Assets assets { 0, 11, 0, 12 };
        AssetHandle surface = kInvalidAssetHandle;
        std::string error;
        const bool cooked = EnsureDefaultSceneMeshArtifact(registry, assets.CubeMesh, error)
            && EnsureDefaultFloorMeshArtifact(registry, assets.FloorMesh, error)
            && EnsureDefaultSurfaceTextureArtifact(registry, surface, error);
        MeshArtifactBounds cube, floorBounds;
        const bool bounded = cooked && ResolveMeshArtifactBounds(registry, assets.CubeMesh, cube, error)
            && ResolveMeshArtifactBounds(registry, assets.FloorMesh, floorBounds, error);
        for (AssetHandle mesh : { assets.CubeMesh, assets.FloorMesh })
        {
            std::error_code ignored;
            std::filesystem::remove(GetCookedMeshArtifactPath(mesh), ignored);
        }

        Scene scene;
        const DefaultScene::Entities entities = DefaultScene::Populate(scene, assets);
        const MeshRendererComponent* floor = scene.TryGetMeshRendererComponent(entities.Floor);
        const LightComponent* sun = scene.TryGetLightComponent(entities.DirectionalLight);
        Math::DVec3 floorPosition, cubePosition;
        const bool placed = scene.TryGetEntityApproximateWorldPosition(entities.Floor, floorPosition)
            && scene.TryGetEntityApproximateWorldPosition(entities.PrototypeMesh, cubePosition);
        const bool ground = bounded && placed && floor && floor->Visible && !floor->CastsShadows
            && floor->MeshAsset == assets.FloorMesh && floor->MaterialAsset == assets.FloorMaterial
            && floorPosition.Y == 0.0 && floorBounds.Max[1] == 0.0f
            // The far plane of a wide viewport reaches past its own distance at the edges.
            && floorBounds.Max[0] >= 2.0f * scene.GetMainCamera().Projection.FarClip;
        const bool lit = sun && sun->Type == LightType::Directional && sun->CastsShadows
            && sun->PhotometricValue > 0.0
            && scene.TryGetTransform(entities.DirectionalLight)->RotationDegrees.X > 0.0f;
        // The cube rests on the ground and even its corners stay off the origin.
        const bool room = bounded && placed && cubePosition.Y + cube.Min[1] == 0.0
            && std::hypot(cubePosition.X, cubePosition.Z) > 0.75 * std::sqrt(2.0);
        const bool materials = DefaultScene::FloorMaterial(surface).Textures.BaseColor == surface
            && DefaultScene::CubeMaterial(surface).Textures.BaseColor == surface
            && surface != kInvalidAssetHandle;
        return Expect(ground, "a new scene has a visible ground at y=0 that reaches past the far clip and casts nothing")
            && Expect(lit, "a new scene has a shadow-casting sun above the horizon")
            && Expect(room, "the default cube stands on the ground and leaves the origin free")
            && Expect(materials, "the default materials use the generated surface texture");
    }

    bool TestBasicPbrCpuReferenceUsesAcceptedConvention()
    {
        using Vec = std::array<double, 3>;
        const auto dot = [](const Vec& a, const Vec& b)
        { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        const auto normalize = [&dot](Vec value)
        {
            const double length = std::sqrt(dot(value, value));
            for (double& component : value)
                component /= length;
            return value;
        };
        const auto evaluate = [dot, normalize](Vec baseColor, double metallic,
            double roughness, double viewX)
        {
            constexpr double pi = 3.14159265358979323846;
            const Vec normal { 0.0, 0.0, -1.0 };
            const Vec light { 0.96, 0.0, -0.28 };
            const Vec view = normalize({ -viewX, -0.03125, -0.25 });
            const Vec halfVector = normalize({
                view[0] + light[0], view[1] + light[1], view[2] + light[2]
            });
            const double noV = std::clamp(dot(normal, view), 0.0, 1.0);
            const double noL = std::clamp(dot(normal, light), 0.0, 1.0);
            const double noH = std::clamp(dot(normal, halfVector), 0.0, 1.0);
            const double voH = std::clamp(dot(view, halfVector), 0.0, 1.0);
            const double perceptual = std::max(std::clamp(roughness, 0.0, 1.0), 0.045);
            const double alpha = perceptual * perceptual;
            const double alphaSquared = alpha * alpha;
            const double denominator = noH * noH * (alphaSquared - 1.0) + 1.0;
            const double distribution = alphaSquared / (pi * denominator * denominator);
            const double visibility = 0.5 / (
                noL * std::sqrt(noV * noV * (1.0 - alphaSquared) + alphaSquared)
                + noV * std::sqrt(noL * noL * (1.0 - alphaSquared) + alphaSquared));
            const double fresnelFactor = std::pow(1.0 - voH, 5.0);
            const double fd90 = 0.5 + 2.0 * alpha * voH * voH;
            const double lightScatter = 1.0 + (fd90 - 1.0) * std::pow(1.0 - noL, 5.0);
            const double viewScatter = 1.0 + (fd90 - 1.0) * std::pow(1.0 - noV, 5.0);
            Vec result {};
            for (size_t channel = 0; channel < result.size(); ++channel)
            {
                const double f0 = 0.04 * (1.0 - metallic) + baseColor[channel] * metallic;
                const double fresnel = f0 + (1.0 - f0) * fresnelFactor;
                const double specular = distribution * visibility * fresnel;
                const double diffuse = baseColor[channel] * (1.0 - metallic)
                    * lightScatter * viewScatter / pi;
                result[channel] = (diffuse + specular) * 4.0 * noL;
            }
            return result;
        };

        const Vec roughDielectric = evaluate(
            { 0.62, 0.18, 0.055 }, 0.0, 0.83, 7.5 / 32.0 - 1.0);
        const Vec blueMetal = evaluate(
            { 0.12, 0.55, 0.90 }, 1.0, 0.52, 39.5 / 32.0 - 1.0);
        const bool dielectricReference = std::abs(roughDielectric[0] - 0.3026868496343908) < 1e-12
            && std::abs(roughDielectric[1] - 0.09407282386218895) < 1e-12
            && std::abs(roughDielectric[2] - 0.0348074756314498) < 1e-12;
        const bool metallicReference = std::abs(blueMetal[0] - 0.17829592959190155) < 1e-12
            && std::abs(blueMetal[1] - 0.7070486432332693) < 1e-12
            && std::abs(blueMetal[2] - 1.1374287589878709) < 1e-12
            && blueMetal[2] > 1.0;
        const Vec zeroRoughness = evaluate(
            { 0.5, 0.5, 0.5 }, 0.0, 0.0, 7.5 / 32.0 - 1.0);
        const Vec belowFloor = evaluate(
            { 0.5, 0.5, 0.5 }, 0.0, 0.02, 7.5 / 32.0 - 1.0);
        const bool exactFloor = zeroRoughness == belowFloor;
        return Expect(dielectricReference && metallicReference,
                "the independent CPU reference pins GGX, correlated Smith, Schlick F0, alpha-remapped Burley, and unclamped HDR")
            && Expect(exactFloor,
                "perceptual roughness values below 0.045 share the accepted analytical-light alpha floor");
    }

    bool TestClusteredLightGridBuildsBoundedDeterministicAssignments()
    {
        Engine::Scene scene("Clustered Light Grid");
        const Engine::Entity directionalEntity = scene.CreateEntity("Directional");
        Engine::LightComponent directional;
        directional.Type = Engine::LightType::Directional;
        directional.Color = { 1.0f, 0.8f, 0.6f };
        directional.PhotometricValue = 30000.0;
        scene.AddLightComponent(directionalEntity, directional);
        if (Engine::TransformComponent* transform = scene.TryGetTransform(directionalEntity))
            transform->RotationDegrees = { 45.0f, -35.0f, 0.0f };

        Engine::LightComponent point;
        point.Type = Engine::LightType::Point;
        point.PhotometricUnit = Engine::LightPhotometricUnit::Lumens;
        point.Range = 0.5f;
        point.PhotometricValue = 2000.0;
        const Engine::Entity firstPointEntity = scene.CreateEntity("First Point");
        scene.SetEntityWorldPosition(firstPointEntity, { -2.0, 0.0, 5.0 });
        scene.AddLightComponent(firstPointEntity, point);
        const Engine::Entity secondPointEntity = scene.CreateEntity("Second Point");
        scene.SetEntityWorldPosition(secondPointEntity, { -2.0, 0.0, 5.0 });
        scene.AddLightComponent(secondPointEntity, point);
        const Engine::Entity offscreenPointEntity = scene.CreateEntity("Offscreen Point");
        scene.SetEntityWorldPosition(offscreenPointEntity, { 50.0, 0.0, 5.0 });
        scene.AddLightComponent(offscreenPointEntity, point);

        Engine::CameraProjection projection;
        const Engine::CameraView view = Engine::BuildCameraView(
            {}, {}, projection, 2.0f, {});
        const Engine::SceneRenderSnapshot snapshot = scene.ExtractRenderSnapshot(77, view);
        Engine::ClusteredLightGridConfig config;
        config.TileSizePixels = 64;
        config.DepthSliceCount = 4;
        config.MaximumLocalLightsPerCluster = 1;
        Engine::ClusteredLightGrid grid;
        std::string error;
        const bool built = Engine::BuildClusteredLightGrid(
            snapshot, 0, 128, 64, config, grid, error);

        const size_t assignedCluster = grid.GetClusterIndex(
            0, 0, grid.SelectDepthSlice(5.0f));
        const bool dimensionsValid = built && error.empty()
            && grid.TileCountX == 2 && grid.TileCountY == 1
            && grid.DepthSliceCount == 4 && grid.GetClusterCount() == 8
            && grid.ClusterOffsets.size() == 9;
        const bool globalValid = dimensionsValid
            && grid.Lights.size() == 4
            && grid.GlobalLightIndices == std::vector<Engine::u32> { 0 }
            && grid.Lights[0].SourceEntity == directionalEntity.Id
            && std::abs(grid.Lights[0].WorldDirection.Y + 0.7071067f) < 0.0001f;
        const bool localValid = dimensionsValid
            && grid.LocalLightIndices.size() == 1
            && grid.LocalLightIndices[0] == 1
            && grid.ClusterOffsets[assignedCluster + 1] - grid.ClusterOffsets[assignedCluster] == 1
            && grid.OverflowedLocalLightReferences == 1;

        Engine::Scene rowScene("Clustered Light Grid Screen Rows");
        Engine::LightComponent rowPoint = point;
        rowPoint.Range = 0.1f;
        const Engine::Entity rowPointEntity = rowScene.CreateEntity("Upper Point");
        rowScene.SetEntityWorldPosition(rowPointEntity, { 0.0, 2.0, 5.0 });
        rowScene.AddLightComponent(rowPointEntity, rowPoint);
        const Engine::CameraView squareView = Engine::BuildCameraView(
            {}, {}, projection, 1.0f, {});
        const Engine::SceneRenderSnapshot rowSnapshot =
            rowScene.ExtractRenderSnapshot(78, squareView);
        Engine::ClusteredLightGridConfig rowConfig;
        rowConfig.TileSizePixels = 64;
        rowConfig.DepthSliceCount = 4;
        rowConfig.MaximumLocalLightsPerCluster = 4;
        Engine::ClusteredLightGrid rowGrid;
        const bool rowBuilt = Engine::BuildClusteredLightGrid(
            rowSnapshot, 0, 128, 128, rowConfig, rowGrid, error);
        const auto rowContainsLight = [&rowGrid](Engine::u32 tileY)
        {
            for (Engine::u32 depth = 0; depth < rowGrid.DepthSliceCount; ++depth)
            {
                for (Engine::u32 tileX = 0; tileX < rowGrid.TileCountX; ++tileX)
                {
                    const size_t cluster = rowGrid.GetClusterIndex(tileX, tileY, depth);
                    if (cluster + 1 >= rowGrid.ClusterOffsets.size())
                        continue;
                    for (Engine::u32 cursor = rowGrid.ClusterOffsets[cluster];
                        cursor < rowGrid.ClusterOffsets[cluster + 1]; ++cursor)
                    {
                        if (cursor < rowGrid.LocalLightIndices.size()
                            && rowGrid.LocalLightIndices[cursor] == 0)
                            return true;
                    }
                }
            }
            return false;
        };
        const bool screenRowsMatchShader = rowBuilt && rowGrid.TileCountY == 2
            && rowContainsLight(0) && !rowContainsLight(1);

        Engine::ClusteredLightGrid retained = grid;
        retained.ViewportWidth = 7;
        Engine::ClusteredLightGridConfig invalidConfig = config;
        invalidConfig.MaximumLocalLightsPerCluster = 0;
        const bool rejected = !Engine::BuildClusteredLightGrid(
            snapshot, 0, 128, 64, invalidConfig, retained, error);
        Engine::SceneRenderSnapshot nonfiniteSnapshot = snapshot;
        nonfiniteSnapshot.Views[0].Camera.View.Values[0] =
            std::numeric_limits<float>::quiet_NaN();
        const bool nonfiniteDerivedRejected = !Engine::BuildClusteredLightGrid(
            nonfiniteSnapshot, 0, 128, 64, config, retained, error)
            && retained.ViewportWidth == 7;
        Engine::CameraProjection zeroFovProjection = projection;
        zeroFovProjection.VerticalFovDegrees = 0.0f;
        const Engine::CameraView zeroFovView = Engine::BuildCameraView(
            {}, {}, zeroFovProjection, 2.0f, {});
        const Engine::SceneRenderSnapshot zeroFovSnapshot =
            scene.ExtractRenderSnapshot(79, zeroFovView);
        const bool zeroFovRejected = !Engine::BuildClusteredLightGrid(
            zeroFovSnapshot, 0, 128, 64, config, retained, error)
            && retained.ViewportWidth == 7;
        Engine::SceneRenderSnapshot overflowingProjectionSnapshot = snapshot;
        overflowingProjectionSnapshot.Views[0].Camera.Projection.Values[0] =
            std::numeric_limits<float>::max();
        overflowingProjectionSnapshot.Views[0].Camera.Projection.Values[5] =
            std::numeric_limits<float>::max();
        const bool overflowingProjectionRejected = !Engine::BuildClusteredLightGrid(
            overflowingProjectionSnapshot, 0, 128, 64, config, retained, error)
            && retained.ViewportWidth == 7;
        Engine::Scene directionalLimitScene("Directional Light Bound");
        for (Engine::u32 index = 0;
            index < Engine::kMaximumDirectionalLightCount; ++index)
        {
            const Engine::Entity entity = directionalLimitScene.CreateEntity(
                "Bounded Directional " + std::to_string(index));
            directionalLimitScene.AddLightComponent(entity, directional);
        }
        const Engine::SceneRenderSnapshot acceptedDirectionalLimitSnapshot =
            directionalLimitScene.ExtractRenderSnapshot(80, view);
        Engine::ClusteredLightGrid acceptedDirectionalLimitGrid;
        Engine::SceneLightPayload acceptedDirectionalLimitPayload;
        const bool directionalLimitAccepted = Engine::BuildClusteredLightGrid(
                acceptedDirectionalLimitSnapshot, 0, 128, 64, config,
                acceptedDirectionalLimitGrid, error)
            && acceptedDirectionalLimitGrid.GlobalLightIndices.size()
                == Engine::kMaximumDirectionalLightCount
            && Engine::BuildSceneLightPayload(acceptedDirectionalLimitSnapshot,
                0, acceptedDirectionalLimitGrid,
                Engine::RendererColorPipelineSettings {}, 80,
                acceptedDirectionalLimitPayload, error)
            && acceptedDirectionalLimitPayload.Words[1][3]
                == Engine::kMaximumDirectionalLightCount;
        const Engine::Entity overLimitEntity = directionalLimitScene.CreateEntity(
            "Bounded Directional Overflow");
        directionalLimitScene.AddLightComponent(overLimitEntity, directional);
        const Engine::SceneRenderSnapshot directionalLimitSnapshot =
            directionalLimitScene.ExtractRenderSnapshot(81, view);
        const bool directionalLimitRejected = !Engine::BuildClusteredLightGrid(
            directionalLimitSnapshot, 0, 128, 64, config, retained, error)
            && retained.ViewportWidth == 7;
        return Expect(dimensionsValid, "the clustered grid derives bounded screen tiles and logarithmic depth slices")
            && Expect(globalValid, "directional lights retain deterministic compact global identity and orientation")
            && Expect(localValid, "local-light CSR assignment is conservative, stable, and explicitly overflow bounded")
            && Expect(screenRowsMatchShader,
                "positive view-space Y maps to the top shader tile row")
            && Expect(directionalLimitAccepted,
                "the exact directional hard bound remains accepted and payload-visible")
            && Expect(rejected && nonfiniteDerivedRejected && zeroFovRejected
                    && overflowingProjectionRejected && directionalLimitRejected
                    && retained.ViewportWidth == 7 && !error.empty(),
                "invalid, nonfinite, overflowing, or directionally unbounded grid requests preserve the prior grid");
    }

    bool TestSceneLightPayloadPacksTransactionally()
    {
        using namespace Engine;
        Scene scene("Scene Light Payload");
        const Entity directionalEntity = scene.CreateEntity("Directional");
        LightComponent directional;
        directional.Color = { 0.25f, 0.5f, 1.0f };
        directional.PhotometricValue = 10000.125;
        directional.CastsShadows = false;
        scene.AddLightComponent(directionalEntity, directional);
        if (TransformComponent* transform = scene.TryGetTransform(directionalEntity))
            transform->RotationDegrees = { 17.0f, -31.0f, 0.0f };

        const Entity pointEntity = scene.CreateEntity("Point");
        LightComponent point;
        point.Type = LightType::Point;
        point.Color = { 1.0f, 0.5f, 0.25f };
        point.PhotometricValue = 1234.5;
        point.PhotometricUnit = LightPhotometricUnit::Lumens;
        point.Range = 2.5f;
        scene.AddLightComponent(pointEntity, point);
        scene.SetEntityWorldPosition(pointEntity, { -0.25, 0.0, 5.0 });

        const Entity spotEntity = scene.CreateEntity("Spot");
        LightComponent spot;
        spot.Type = LightType::Spot;
        spot.Color = { 0.125f, 0.75f, 0.375f };
        spot.PhotometricValue = 6789.25;
        spot.PhotometricUnit = LightPhotometricUnit::Lumens;
        spot.Range = 3.0f;
        spot.InnerConeDegrees = 21.0f;
        spot.OuterConeDegrees = 47.0f;
        scene.AddLightComponent(spotEntity, spot);
        scene.SetEntityWorldPosition(spotEntity, { 0.25, 0.0, 5.0 });
        if (TransformComponent* transform = scene.TryGetTransform(spotEntity))
            transform->RotationDegrees = { -12.0f, 23.0f, 0.0f };

        CameraProjection projection;
        projection.NearClip = 0.1f;
        projection.FarClip = 100.0f;
        const CameraView view = BuildCameraView({}, {}, projection, 2.0f, {});
        const SceneRenderSnapshot snapshot = scene.ExtractRenderSnapshot(7, view);
        ClusteredLightGridConfig config;
        config.TileSizePixels = 64;
        config.DepthSliceCount = 2;
        config.MaximumLocalLightsPerCluster = 4;
        ClusteredLightGrid grid;
        const RendererColorPipelineSettings colorSettings;
        std::string error;
        const bool gridBuilt = BuildClusteredLightGrid(
            snapshot, 0, 128, 64, config, grid, error);

        SceneLightPayload payload;
        const bool packed = gridBuilt
            && BuildSceneLightPayload(snapshot, 0, grid,
                colorSettings, 7, payload, error);
        const SceneLightPayload retained = payload;
        const auto floatBits = [](float value) { return std::bit_cast<u32>(value); };
        const auto doubleLow = [](double value)
        {
            return static_cast<u32>(std::bit_cast<u64>(value));
        };
        const auto doubleHigh = [](double value)
        {
            return static_cast<u32>(std::bit_cast<u64>(value) >> 32u);
        };
        const auto packedWords = [](size_t count)
        {
            return static_cast<u32>((count + 3u) / 4u);
        };
        const auto prepared = [](const ClusteredLightRecord& record)
        {
            constexpr double pi = 3.14159265358979323846;
            const double luminance = 0.2126 * static_cast<double>(record.Color.X)
                + 0.7152 * static_cast<double>(record.Color.Y)
                + 0.0722 * static_cast<double>(record.Color.Z);
            const double normalization = luminance > 0.0 ? 1.0 / luminance : 0.0;
            double axialValue = record.PhotometricValue;
            double inverseSpan = 0.0;
            if (record.Type == LightType::Point)
                axialValue /= 4.0 * pi;
            else if (record.Type == LightType::Spot)
            {
                const double inner = static_cast<double>(record.InnerConeCosine);
                const double outer = static_cast<double>(record.OuterConeCosine);
                const double span = inner - outer;
                const double solidAngle = span == 0.0
                    ? 2.0 * pi * (1.0 - outer)
                    : 2.0 * pi * ((1.0 - inner) + span / 3.0);
                axialValue = solidAngle > 0.0
                    ? record.PhotometricValue / solidAngle : 0.0;
                inverseSpan = span > 0.0 ? 1.0 / span : 0.0;
            }
            const double inverseRange = record.Type != LightType::Directional
                    && record.Range > 0.0f
                ? 1.0 / static_cast<double>(record.Range) : 0.0;
            return std::array<float, 5> {
                static_cast<float>(static_cast<double>(record.Color.X)
                    * normalization * axialValue),
                static_cast<float>(static_cast<double>(record.Color.Y)
                    * normalization * axialValue),
                static_cast<float>(static_cast<double>(record.Color.Z)
                    * normalization * axialValue),
                static_cast<float>(inverseSpan), static_cast<float>(inverseRange)
            };
        };
        const u32 recordsOffset = SceneLightPayload::HeaderWordCount;
        const u32 directionalOffset = recordsOffset
            + static_cast<u32>(grid.Lights.size()) * SceneLightPayload::LightRecordWordCount;
        const u32 offsetsOffset = directionalOffset + packedWords(grid.GlobalLightIndices.size());
        const u32 localOffset = offsetsOffset + packedWords(grid.ClusterOffsets.size());
        const u32 totalWords = localOffset + packedWords(grid.LocalLightIndices.size());
        std::vector<SceneLightPayloadWord> expected(totalWords, { 0, 0, 0, 0 });
        if (gridBuilt)
        {
            expected[0] = { 0x504C5347u, SceneLightPayload::Version,
                totalWords, SceneLightPayload::HeaderWordCount };
            expected[1] = { recordsOffset, static_cast<u32>(grid.Lights.size()),
                directionalOffset, static_cast<u32>(grid.GlobalLightIndices.size()) };
            expected[2] = { offsetsOffset, static_cast<u32>(grid.ClusterOffsets.size()),
                localOffset, static_cast<u32>(grid.LocalLightIndices.size()) };
            expected[3] = { grid.ViewportWidth, grid.ViewportHeight,
                grid.TileSizePixels, grid.DepthSliceCount };
            expected[4] = { grid.TileCountX, grid.TileCountY,
                floatBits(grid.NearClip), floatBits(grid.FarClip) };
            expected[5] = { grid.MaximumLocalLightsPerCluster,
                grid.OverflowedLocalLightReferences,
                SceneLightPayload::LightRecordWordCount, floatBits(1.0f) };
            u32 cursor = recordsOffset;
            for (const ClusteredLightRecord& record : grid.Lights)
            {
                const std::array<float, 5> light = prepared(record);
                expected[cursor++] = { record.SourceEntity, static_cast<u32>(record.Type),
                    static_cast<u32>(record.PhotometricUnit), record.CastsShadows ? 1u : 0u };
                expected[cursor++] = { doubleLow(record.PhotometricValue),
                    doubleHigh(record.PhotometricValue),
                    floatBits(static_cast<float>(record.PhotometricValue)), 0 };
                expected[cursor++] = { floatBits(record.ViewPosition.X),
                    floatBits(record.ViewPosition.Y), floatBits(record.ViewPosition.Z),
                    floatBits(record.Range) };
                expected[cursor++] = { floatBits(record.WorldDirection.X),
                    floatBits(record.WorldDirection.Y), floatBits(record.WorldDirection.Z),
                    floatBits(record.InnerConeCosine) };
                expected[cursor++] = { floatBits(record.ViewDirection.X),
                    floatBits(record.ViewDirection.Y), floatBits(record.ViewDirection.Z),
                    floatBits(record.OuterConeCosine) };
                expected[cursor++] = { floatBits(record.Color.X), floatBits(record.Color.Y),
                    floatBits(record.Color.Z), floatBits(light[3]) };
                expected[cursor++] = { floatBits(light[0]), floatBits(light[1]),
                    floatBits(light[2]), floatBits(light[4]) };
            }
            for (size_t index = 0; index < grid.GlobalLightIndices.size(); ++index)
                expected[directionalOffset + index / 4u][index % 4u]
                    = grid.GlobalLightIndices[index];
            for (size_t index = 0; index < grid.ClusterOffsets.size(); ++index)
                expected[offsetsOffset + index / 4u][index % 4u]
                    = grid.ClusterOffsets[index];
            for (size_t index = 0; index < grid.LocalLightIndices.size(); ++index)
                expected[localOffset + index / 4u][index % 4u]
                    = grid.LocalLightIndices[index];
        }
        const bool layout = packed && error.empty() && payload.Generation == 7
            && payload.ColorSettings == colorSettings
            && payload.PreExposure == ScenePreExposureState {}
            && payload.Words == expected && payload.Words[0][0] == 0x504C5347u
            && payload.Words[1][0] == recordsOffset
            && payload.Words[1][2] == directionalOffset
            && payload.Words[directionalOffset][0] == 0;

        Scene edgeScene("Scene Light Payload Photometric Edges");
        LightComponent blackDirectional;
        blackDirectional.Color = {};
        const Entity blackEntity = edgeScene.CreateEntity("Black Directional");
        const bool blackAdded = edgeScene.AddLightComponent(
            blackEntity, blackDirectional) != nullptr;
        LightComponent zeroPoint;
        zeroPoint.Type = LightType::Point;
        zeroPoint.PhotometricUnit = LightPhotometricUnit::Lumens;
        zeroPoint.PhotometricValue = 0.0;
        zeroPoint.Range = 0.0f;
        const Entity zeroPointEntity = edgeScene.CreateEntity("Zero Point");
        const bool zeroPointAdded = edgeScene.AddLightComponent(
            zeroPointEntity, zeroPoint) != nullptr;
        LightComponent hardSpot;
        hardSpot.Type = LightType::Spot;
        hardSpot.PhotometricUnit = LightPhotometricUnit::Lumens;
        hardSpot.PhotometricValue = 1000.0;
        hardSpot.Range = 1.0f;
        hardSpot.InnerConeDegrees = 60.0f;
        hardSpot.OuterConeDegrees = 60.0f;
        const Entity hardSpotEntity = edgeScene.CreateEntity("Hard Spot");
        const bool hardSpotAdded = edgeScene.AddLightComponent(
            hardSpotEntity, hardSpot) != nullptr;
        LightComponent zeroConeSpot = hardSpot;
        zeroConeSpot.PhotometricValue = 0.0;
        zeroConeSpot.InnerConeDegrees = 0.0f;
        zeroConeSpot.OuterConeDegrees = 0.0f;
        const Entity zeroConeEntity = edgeScene.CreateEntity("Zero Cone Spot");
        const bool zeroConeAdded = edgeScene.AddLightComponent(
            zeroConeEntity, zeroConeSpot) != nullptr;
        const SceneRenderSnapshot edgeSnapshot = edgeScene.ExtractRenderSnapshot(9, view);
        ClusteredLightGrid edgeGrid;
        SceneLightPayload edgePayload;
        const bool edgeGridBuilt = BuildClusteredLightGrid(
            edgeSnapshot, 0, 64, 64, config, edgeGrid, error);
        const bool edgePacked = edgeGridBuilt && BuildSceneLightPayload(
            edgeSnapshot, 0, edgeGrid, colorSettings, 9, edgePayload, error);
        const u32 edgeRecords = SceneLightPayload::HeaderWordCount;
        const u32 blackPrepared = edgeRecords + 6u;
        const u32 pointPrepared = edgeRecords
            + SceneLightPayload::LightRecordWordCount + 6u;
        const u32 hardAuthored = edgeRecords
            + 2u * SceneLightPayload::LightRecordWordCount + 5u;
        const u32 hardPrepared = hardAuthored + 1u;
        const u32 zeroConePrepared = edgeRecords
            + 3u * SceneLightPayload::LightRecordWordCount + 6u;
        const float hardCosine = std::cos(Math::DegreesToRadians(60.0f));
        const float hardCandela = static_cast<float>(1000.0
            / (2.0 * 3.14159265358979323846 * (1.0 - hardCosine)));
        const bool edgeValues = blackAdded && zeroPointAdded && hardSpotAdded
            && zeroConeAdded && edgePacked && edgeGrid.Lights.size() == 4
            && edgePayload.Words[blackPrepared]
                == SceneLightPayloadWord { 0u, 0u, 0u, 0u }
            && edgePayload.Words[pointPrepared]
                == SceneLightPayloadWord { 0u, 0u, 0u, 0u }
            && edgePayload.Words[hardAuthored][3] == floatBits(0.0f)
            && edgePayload.Words[hardPrepared]
                == SceneLightPayloadWord { floatBits(hardCandela),
                    floatBits(hardCandela), floatBits(hardCandela), floatBits(1.0f) }
            && edgePayload.Words[zeroConePrepared]
                == SceneLightPayloadWord { 0u, 0u, 0u, floatBits(1.0f) };
        LightComponent positiveZeroCone = zeroConeSpot;
        positiveZeroCone.PhotometricValue = 1.0;
        LightComponent collapsedCone = positiveZeroCone;
        collapsedCone.OuterConeDegrees = std::numeric_limits<float>::denorm_min();
        LightComponent unrepresentableRange = zeroPoint;
        unrepresentableRange.Range = std::numeric_limits<float>::denorm_min();
        const bool zeroSolidAngleRejected = !IsValidLightComponent(positiveZeroCone)
            && !IsValidLightComponent(collapsedCone)
            && !IsValidLightComponent(unrepresentableRange);

        const auto rejectsGrid = [&](const ClusteredLightGrid& invalid)
        {
            return !BuildSceneLightPayload(snapshot, 0, invalid,
                    colorSettings, 8, payload, error)
                && payload.Generation == retained.Generation
                && payload.ColorSettings == retained.ColorSettings
                && payload.PreExposure == retained.PreExposure
                && payload.Words == retained.Words && !error.empty();
        };
        const auto rejectsSnapshot = [&](const SceneRenderSnapshot& invalid, size_t viewIndex = 0)
        {
            return !BuildSceneLightPayload(invalid, viewIndex, grid,
                    colorSettings, 8, payload, error)
                && payload.Generation == retained.Generation
                && payload.ColorSettings == retained.ColorSettings
                && payload.PreExposure == retained.PreExposure
                && payload.Words == retained.Words && !error.empty();
        };
        ClusteredLightGrid invalid = grid;
        invalid.Lights[1].Color.X = std::nextafter(
            invalid.Lights[1].Color.X, std::numeric_limits<float>::infinity());
        const bool copiedFieldRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.Lights[2].ViewDirection.Z = std::nextafter(
            invalid.Lights[2].ViewDirection.Z, std::numeric_limits<float>::infinity());
        const bool derivedFieldRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.Lights[2].ViewDirection.X =
            std::numeric_limits<float>::quiet_NaN();
        const bool nonfiniteDerivedFieldRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.GlobalLightIndices = { 1 };
        const bool globalRejected = rejectsGrid(invalid);
        invalid = grid;
        if (!invalid.LocalLightIndices.empty())
            invalid.LocalLightIndices[0] = 0;
        const bool localRejected = !grid.LocalLightIndices.empty() && rejectsGrid(invalid);
        invalid = grid;
        invalid.ClusterOffsets[1] = 1;
        invalid.ClusterOffsets[2] = 0;
        const bool csrRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.LocalLightIndices.clear();
        std::fill(invalid.ClusterOffsets.begin(), invalid.ClusterOffsets.end(), 0);
        invalid.ClusterOffsets[1] = 1;
        const bool csrBoundsRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.TileCountX += 1;
        const bool dimensionsRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.NearClip = std::nextafter(
            invalid.NearClip, std::numeric_limits<float>::infinity());
        const bool clipRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.ViewportWidth = std::numeric_limits<u32>::max();
        invalid.ViewportHeight = std::numeric_limits<u32>::max();
        invalid.TileSizePixels = 1;
        invalid.TileCountX = std::numeric_limits<u32>::max();
        invalid.TileCountY = std::numeric_limits<u32>::max();
        invalid.DepthSliceCount = 2;
        const bool overflowRejected = rejectsGrid(invalid);
        invalid = grid;
        invalid.MaximumLocalLightsPerCluster =
            SceneLightPayload::MaximumLocalLightsPerCluster + 1u;
        const bool shaderBoundRejected = rejectsGrid(invalid);
        SceneRenderSnapshot invalidSnapshot = snapshot;
        invalidSnapshot.Lights[1].SourceEntity = invalidSnapshot.Lights[0].SourceEntity;
        const bool duplicateIdentityRejected = rejectsSnapshot(invalidSnapshot);
        invalidSnapshot = snapshot;
        invalidSnapshot.Lights[1].PhotometricUnit = LightPhotometricUnit::Lux;
        const bool unitRejected = rejectsSnapshot(invalidSnapshot);
        const bool viewRejected = rejectsSnapshot(snapshot, snapshot.Views.size());
        const bool generationRejected = !BuildSceneLightPayload(
            snapshot, 0, grid, colorSettings, 0, payload, error)
            && payload.Generation == retained.Generation && payload.Words == retained.Words;
        RendererColorPipelineSettings invalidColorSettings = colorSettings;
        invalidColorSettings.ManualExposureEV100 =
            std::numeric_limits<double>::quiet_NaN();
        const bool colorSettingsRejected = !BuildSceneLightPayload(
            snapshot, 0, grid, invalidColorSettings, 8, payload, error)
            && payload.Generation == retained.Generation
            && payload.ColorSettings == retained.ColorSettings
            && payload.PreExposure == retained.PreExposure
            && payload.Words == retained.Words;
        const bool invalidRejected = copiedFieldRejected && derivedFieldRejected
            && nonfiniteDerivedFieldRejected && globalRejected && localRejected
            && csrRejected && csrBoundsRejected
            && dimensionsRejected && clipRejected && overflowRejected
            && shaderBoundRejected && duplicateIdentityRejected
            && unitRejected && viewRejected && generationRejected
            && colorSettingsRejected;

        MeshGpuCacheTestDevice publicationDevice(91);
        SceneLightPayloadPublication publication;
        Ref<SceneLightPayloadSlot> firstSlot;
        const bool acquired = publication.Acquire(publicationDevice,
            snapshot, 0, grid, colorSettings, 1, firstSlot, error);
        const auto* firstStaging = acquired
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(firstSlot->Staging.get()) : nullptr;
        const RHI::BufferDescription* stagingDescription = acquired
            ? &firstSlot->Staging->GetDescription() : nullptr;
        const RHI::BufferDescription* gpuDescription = acquired
            ? &firstSlot->Gpu->GetDescription() : nullptr;
        const u64 expectedSize = retained.Words.size() * sizeof(SceneLightPayloadWord);
        const u32 expectedGpuUsage = static_cast<u32>(RHI::BufferUsage::Structured)
            | static_cast<u32>(RHI::BufferUsage::CopyDest);
        const u64 expectedCapacity = SceneLightPayloadPublication::GetSlotCapacityBytes(expectedSize);
        // Slot buffers are capacity-bucketed: a power of two at least as large as the
        // payload, with the payload in the leading bytes.
        const bool uploadedExactly = firstStaging
            && expectedCapacity >= expectedSize && (expectedCapacity & (expectedCapacity - 1)) == 0
            && firstStaging->Bytes.size() == expectedCapacity
            && std::memcmp(firstStaging->Bytes.data(), retained.Words.data(),
                static_cast<size_t>(expectedSize)) == 0;
        const bool descriptionsValid = stagingDescription && gpuDescription
            && stagingDescription->SizeBytes == expectedCapacity
            && stagingDescription->Usage == RHI::BufferUsage::CopySource
            && stagingDescription->CpuAccess == RHI::BufferCpuAccess::Write
            && stagingDescription->InitialState == RHI::ResourceState::CopySource
            && gpuDescription->SizeBytes == expectedCapacity
            && gpuDescription->StrideBytes
                == RHI::kFixedReadOnlyStructuredBufferStrideBytes
            && static_cast<u32>(gpuDescription->Usage) == expectedGpuUsage
            && gpuDescription->CpuAccess == RHI::BufferCpuAccess::None
            && gpuDescription->InitialState == RHI::ResourceState::CopyDest;
        const bool uncommittedInvisible = acquired
            && !publication.GetLastAcceptedPayload()
            && publication.GetLastAcceptedGeneration() == 0;
        const bool firstCommitted = acquired && publication.Commit(firstSlot, error)
            && publication.GetLastAcceptedPayload() == firstSlot->Payload
            && publication.GetLastAcceptedGeneration() == 1;

        ClusteredLightGrid rejectedGrid = grid;
        rejectedGrid.ClusterOffsets[1] =
            static_cast<u32>(rejectedGrid.LocalLightIndices.size() + 1u);
        Ref<SceneLightPayloadSlot> rejectedSlot;
        const bool rejectedPreservesAccepted = !publication.Acquire(publicationDevice,
                snapshot, 0, rejectedGrid, colorSettings, 2, rejectedSlot, error)
            && publication.GetLastAcceptedPayload() == firstSlot->Payload
            && publication.GetLastAcceptedGeneration() == 1;

        std::array<Ref<SceneLightPayloadSlot>, SceneLightPayloadPublication::Capacity> heldSlots;
        heldSlots[0] = firstSlot;
        firstSlot.reset();
        bool filledCapacity = true;
        for (u64 generation = 2; generation <= 4; ++generation)
        {
            Ref<SceneLightPayloadSlot> slot;
            filledCapacity = filledCapacity
                && publication.Acquire(publicationDevice, snapshot, 0, grid,
                    colorSettings, generation, slot, error)
                && publication.Commit(slot, error);
            heldSlots[static_cast<size_t>(generation - 1)] = std::move(slot);
        }
        Ref<SceneLightPayloadSlot> overCapacitySlot;
        const bool boundedRetention = filledCapacity
            && !publication.Acquire(publicationDevice, snapshot, 0, grid,
                colorSettings, 5, overCapacitySlot, error)
            && publication.GetLastAcceptedGeneration() == 4;

        SceneLightPayloadSlot* releasedSlotAddress = heldSlots[0].get();
        const auto* releasedStaging = releasedSlotAddress
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(releasedSlotAddress->Staging.get())
            : nullptr;
        const std::vector<u8> releasedBytes = releasedStaging
            ? releasedStaging->Bytes : std::vector<u8> {};
        heldSlots[0].reset();
        RendererColorPipelineSettings changedColorSettings = colorSettings;
        changedColorSettings.ManualExposureEV100 = 2.0;
        Ref<SceneLightPayloadSlot> reusedSlot;
        const bool reused = publication.Acquire(publicationDevice, snapshot, 0,
                grid, changedColorSettings, 5, reusedSlot, error)
            && reusedSlot.get() == releasedSlotAddress
            && reusedSlot->Payload->ColorSettings == changedColorSettings
            && reusedSlot->Payload->PreExposure.Scale == 0.25f
            && reusedSlot->Payload->Words[5][3] == floatBits(0.25f);
        const auto* reusedStaging = reused
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(reusedSlot->Staging.get()) : nullptr;
        const bool rewriteVisible = reusedStaging
            && reusedStaging->Bytes.size() == releasedBytes.size()
            && reusedStaging->Bytes != releasedBytes;
        const bool reusedCommitted = reused && rewriteVisible
            && publication.Commit(reusedSlot, error)
            && publication.GetLastAcceptedGeneration() == 5;

        SceneLightPayloadSlot* failureSlotAddress = heldSlots[1].get();
        const Ref<const SceneLightPayload> failureSlotPayload =
            heldSlots[1] ? heldSlots[1]->Payload : nullptr;
        const auto* failureStagingBefore = failureSlotAddress
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(
                failureSlotAddress->Staging.get()) : nullptr;
        const std::vector<u8> failureBytesBefore = failureStagingBefore
            ? failureStagingBefore->Bytes : std::vector<u8> {};
        heldSlots[1].reset();
        publicationDevice.FailMap = true;
        Ref<SceneLightPayloadSlot> mapFailureSlot;
        const bool mapFailureTransactional = failureSlotAddress
            && !publication.Acquire(publicationDevice,
                snapshot, 0, grid, changedColorSettings, 6,
                mapFailureSlot, error)
            && publication.GetLastAcceptedGeneration() == 5
            && failureSlotAddress->Payload == failureSlotPayload;
        publicationDevice.FailMap = false;
        const auto* failureStagingAfterMap = failureSlotAddress
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(
                failureSlotAddress->Staging.get()) : nullptr;
        const bool mapFailurePreservedSlot = failureStagingAfterMap
            && failureStagingAfterMap->Bytes == failureBytesBefore;

        ClusteredLightGrid differentSizeGrid;
        // Large enough that its payload falls in a different capacity bucket, so
        // acquiring it must allocate (and is therefore subject to the injected failure).
        const bool differentSizeGridBuilt = BuildClusteredLightGrid(
            snapshot, 0, 2048, 2048, config, differentSizeGrid, error);
        SceneLightPayload differentSizePayload;
        const bool differentBucket = differentSizeGridBuilt
            && BuildSceneLightPayload(snapshot, 0, differentSizeGrid,
                colorSettings, 6, differentSizePayload, error)
            && SceneLightPayloadPublication::GetSlotCapacityBytes(
                differentSizePayload.Words.size() * sizeof(SceneLightPayloadWord))
                != expectedCapacity;
        publicationDevice.FailCreate = true;
        Ref<SceneLightPayloadSlot> allocationFailureSlot;
        const bool allocationFailureTransactional = failureSlotAddress
            && differentSizeGridBuilt && differentBucket
            && !publication.Acquire(publicationDevice, snapshot, 0,
                differentSizeGrid, changedColorSettings, 6,
                allocationFailureSlot, error)
            && publication.GetLastAcceptedGeneration() == 5
            && failureSlotAddress->Payload == failureSlotPayload;
        publicationDevice.FailCreate = false;
        const auto* failureStagingAfterAllocation = failureSlotAddress
            ? dynamic_cast<const MeshGpuCacheTestBuffer*>(
                failureSlotAddress->Staging.get()) : nullptr;
        const bool allocationFailurePreservedSlot = failureStagingAfterAllocation
            && failureStagingAfterAllocation->Bytes == failureBytesBefore;
        const bool staleCommitRejected = !publication.Commit(heldSlots[2], error)
            && publication.GetLastAcceptedGeneration() == 5;
        const SceneLightPayloadPublicationDiagnostics diagnostics =
            publication.GetDiagnostics();
        const bool publicationLifecycle = uploadedExactly && descriptionsValid
            && uncommittedInvisible && firstCommitted && rejectedPreservesAccepted
            && boundedRetention && reusedCommitted && mapFailureTransactional
            && mapFailurePreservedSlot && allocationFailureTransactional
            && allocationFailurePreservedSlot
            && staleCommitRejected && diagnostics.AllocationCount == 4
            && diagnostics.ReuseCount == 1
            && diagnostics.CapacityRejectionCount == 1
            && diagnostics.CommitCount == 5;
        return Expect(layout && edgeValues && zeroSolidAngleRejected,
                "scene light payload packs exact V3 records, independent photometric coefficients, and finite cone/range edges")
            && Expect(invalidRejected,
                "identity, finite record, view, dimension, overflow, and CSR corruption preserve the prior payload")
            && Expect(publicationLifecycle,
                "four retained staging/GPU slots publish transactionally, reject capacity and map failures, and rewrite reusable storage");
    }

    bool TestPhotometricLightAuthoringPublicationAndDiagnostics()
    {
        using namespace Engine;

        LightComponent defaultLight;
        double migratedDirectional = 0.0;
        double migratedPoint = 0.0;
        double migratedBoundary = -1.0;
        LightPhotometricUnit migratedDirectionalUnit = LightPhotometricUnit::Lumens;
        LightPhotometricUnit migratedPointUnit = LightPhotometricUnit::Lux;
        LightPhotometricUnit migratedBoundaryUnit = LightPhotometricUnit::Lumens;
        const bool mappingValid = defaultLight.Type == LightType::Directional
            && defaultLight.PhotometricValue == kDefaultDirectionalIlluminanceLux
            && defaultLight.PhotometricUnit == LightPhotometricUnit::Lux
            && GetLightPhotometricUnit(LightType::Directional) == LightPhotometricUnit::Lux
            && GetLightPhotometricUnit(LightType::Point) == LightPhotometricUnit::Lumens
            && GetLightPhotometricUnit(LightType::Spot) == LightPhotometricUnit::Lumens
            && std::string_view(GetLightPhotometricControlLabel(LightType::Directional)) == "Illuminance (lux)"
            && std::string_view(GetLightPhotometricControlLabel(LightType::Point)) == "Luminous flux (lm)"
            && TryMigrateLegacyLightIntensity(LightType::Directional, 3.0,
                migratedDirectional, migratedDirectionalUnit)
            && TryMigrateLegacyLightIntensity(LightType::Point, 20.0,
                migratedPoint, migratedPointUnit)
            && TryMigrateLegacyLightIntensity(LightType::Directional, 100000.0,
                migratedBoundary, migratedBoundaryUnit)
            && migratedDirectional == 30000.0
            && migratedDirectionalUnit == LightPhotometricUnit::Lux
            && migratedPoint == 2000.0
            && migratedPointUnit == LightPhotometricUnit::Lumens
            && migratedBoundary == kMaximumDirectionalIlluminanceLux
            && migratedBoundaryUnit == LightPhotometricUnit::Lux;
        const double preservedBoundary = migratedBoundary;
        const LightPhotometricUnit preservedBoundaryUnit = migratedBoundaryUnit;
        const bool legacyAboveBoundaryRejected = !TryMigrateLegacyLightIntensity(
                LightType::Directional, 100000.0001, migratedBoundary, migratedBoundaryUnit)
            && migratedBoundary == preservedBoundary
            && migratedBoundaryUnit == preservedBoundaryUnit;

        RendererColorPipelineSettings exposure;
        exposure.ExposureMode = RendererExposureMode::ManualEV100;
        exposure.ManualExposureEV100 = 2.0;
        PhotometricLightReadout readout;
        LightComponent point;
        point.Type = LightType::Point;
        point.PhotometricUnit = LightPhotometricUnit::Lumens;
        point.PhotometricValue = 1600.1234567890123;
        const bool diagnosticValid = TryBuildPhotometricLightReadout(point, exposure, readout)
            && readout.Type == LightType::Point
            && readout.Value == point.PhotometricValue
            && readout.Unit == LightPhotometricUnit::Lumens
            && readout.EffectiveExposureEV100 == 2.0
            && readout.ExposureScale == 0.25;
        const PhotometricLightReadout preservedReadout = readout;
        LightComponent wrongUnit = point;
        wrongUnit.PhotometricUnit = LightPhotometricUnit::Lux;
        const bool invalidDiagnosticTransactional = !TryBuildPhotometricLightReadout(
                wrongUnit, exposure, readout)
            && readout.Type == preservedReadout.Type
            && readout.Value == preservedReadout.Value
            && readout.Unit == preservedReadout.Unit
            && !IsValidLightPhotometricValue(
                LightType::Point, LightPhotometricUnit::Lux, point.PhotometricValue)
            && !IsValidLightPhotometricValue(LightType::Point, LightPhotometricUnit::Lumens,
                std::numeric_limits<double>::infinity())
            && !IsValidLightPhotometricValue(LightType::Point, LightPhotometricUnit::Lumens,
                kMaximumLocalLuminousFluxLumens + 1.0)
            && !IsValidLightPhotometricValue(
                static_cast<LightType>(999), LightPhotometricUnit::Lumens, 1.0);

        Scene source("Photometric V5");
        const Entity directionalEntity = source.CreateEntity("Photometric Directional");
        LightComponent directional;
        directional.PhotometricValue = 45000.0;
        const bool directionalAdded = source.AddLightComponent(directionalEntity, directional) != nullptr;
        const Entity pointEntity = source.CreateEntity("Photometric Point");
        source.SetEntityWorldPosition(pointEntity, { 0.0, 0.0, 5.0 });
        const bool pointAdded = source.AddLightComponent(pointEntity, point) != nullptr;
        const std::filesystem::path roundTripPath = TestFilePath("scene-photometric-v5.spiral");
        const bool saved = source.SaveToFile(roundTripPath);
        std::ifstream savedFile(roundTripPath);
        const std::string savedContents(
            (std::istreambuf_iterator<char>(savedFile)), std::istreambuf_iterator<char>());
        savedFile.close();

        Scene loaded;
        const bool loadedSuccessfully = Scene::LoadFromFile(roundTripPath, loaded);
        const Entity loadedDirectional = loaded.FindEntityByName("Photometric Directional");
        const Entity loadedPoint = loaded.FindEntityByName("Photometric Point");
        const LightComponent* loadedDirectionalLight = loaded.TryGetLightComponent(loadedDirectional);
        const LightComponent* loadedPointLight = loaded.TryGetLightComponent(loadedPoint);
        CameraProjection projection;
        const CameraView view = BuildCameraView({}, {}, projection, 2.0f, {});
        const SceneRenderSnapshot snapshot = loaded.ExtractRenderSnapshot(500, view);
        ClusteredLightGridConfig gridConfig;
        gridConfig.TileSizePixels = 64;
        gridConfig.DepthSliceCount = 4;
        ClusteredLightGrid grid;
        std::string gridError;
        const bool gridBuilt = BuildClusteredLightGrid(
            snapshot, 0, 128, 64, gridConfig, grid, gridError);
        const bool roundTripPublicationValid = directionalAdded && pointAdded && saved
            && savedContents.find("SpiralScene 5") != std::string::npos
            && savedContents.find(" 45000 Lux ") != std::string::npos
            && savedContents.find(" Lumens ") != std::string::npos
            && loadedSuccessfully && loadedDirectionalLight && loadedPointLight
            && loadedDirectionalLight->PhotometricValue == 45000.0
            && loadedDirectionalLight->PhotometricUnit == LightPhotometricUnit::Lux
            && loadedPointLight->PhotometricValue == point.PhotometricValue
            && loadedPointLight->PhotometricUnit == LightPhotometricUnit::Lumens
            && snapshot.Lights.size() == 2
            && snapshot.Lights[0].PhotometricValue == 45000.0
            && snapshot.Lights[0].PhotometricUnit == LightPhotometricUnit::Lux
            && snapshot.Lights[1].PhotometricValue == point.PhotometricValue
            && snapshot.Lights[1].PhotometricUnit == LightPhotometricUnit::Lumens
            && gridBuilt && gridError.empty() && grid.Lights.size() == 2
            && grid.Lights[0].PhotometricValue == 45000.0
            && grid.Lights[0].PhotometricUnit == LightPhotometricUnit::Lux
            && grid.Lights[1].PhotometricValue == point.PhotometricValue
            && grid.Lights[1].PhotometricUnit == LightPhotometricUnit::Lumens;

        bool migratedEveryLegacyVersion = true;
        std::vector<std::filesystem::path> cleanupPaths { roundTripPath };
        for (int version : { 1, 2, 3, 4 })
        {
            const std::filesystem::path path = TestFilePath(
                "scene-photometric-legacy-v" + std::to_string(version) + ".spiral");
            cleanupPaths.push_back(path);
            {
                std::ofstream file(path);
                file << "SpiralScene " << version << "\nName \"Legacy Photometric\"\n\n";
                if (version >= 4)
                {
                    file << "[WorldGrid]\nVersion 1\nSectorExtent 4096\n"
                         << "OriginHysteresis 256\nOriginMode ExactCamera\n\n";
                }
                file << "[Entities]\nNextEntityId 3\nMainCameraEntity 0\n"
                     << "Entity 1 \"Legacy Directional\"\n";
                if (version >= 4)
                    file << "Transform 1 0 0 0 0 0 0 0 0 0 1 1 1\n";
                else
                    file << "Transform 1 0 0 0 0 0 0 1 1 1\n";
                file << "Light 1 Directional 1 1 1 3 10 25 45 true\n"
                     << "Entity 2 \"Legacy Point\"\n";
                if (version >= 4)
                    file << "Transform 2 0 0 0 0 0 5 0 0 0 1 1 1\n";
                else
                    file << "Transform 2 0 0 5 0 0 0 1 1 1\n";
                file << "Light 2 Point 1 1 1 20 10 25 45 true\n";
            }
            Scene migratedScene;
            const bool migratedSuccessfully = Scene::LoadFromFile(path, migratedScene);
            const LightComponent* migratedDirectionalLight = migratedScene.TryGetLightComponent(
                migratedScene.FindEntityByName("Legacy Directional"));
            const LightComponent* migratedPointLight = migratedScene.TryGetLightComponent(
                migratedScene.FindEntityByName("Legacy Point"));
            migratedEveryLegacyVersion = migratedEveryLegacyVersion
                && migratedSuccessfully && migratedDirectionalLight && migratedPointLight
                && migratedDirectionalLight->PhotometricValue == 30000.0
                && migratedDirectionalLight->PhotometricUnit == LightPhotometricUnit::Lux
                && migratedPointLight->PhotometricValue == 2000.0
                && migratedPointLight->PhotometricUnit == LightPhotometricUnit::Lumens;
        }

        Scene destination("Preserved Destination");
        const Entity preservedEntity = destination.CreateEntity("Preserved");
        LightComponent preservedLight;
        preservedLight.PhotometricValue = 12000.0;
        destination.AddLightComponent(preservedEntity, preservedLight);
        const auto writeInvalidScene = [&](std::string_view suffix, std::string_view valueAndUnit,
            std::string_view lightRecordSuffix = {}, std::string_view extraRecords = {})
        {
            const std::filesystem::path path = TestFilePath(
                "scene-photometric-invalid-" + std::string(suffix) + ".spiral");
            cleanupPaths.push_back(path);
            std::ofstream file(path);
            file << "SpiralScene 5\nName \"Invalid Photometric\"\n\n"
                 << "[WorldGrid]\nVersion 1\nSectorExtent 4096\n"
                 << "OriginHysteresis 256\nOriginMode ExactCamera\n\n"
                 << "[Entities]\nNextEntityId 2\nMainCameraEntity 0\n"
                 << "Entity 1 \"Invalid Light\"\n"
                 << "Transform 1 0 0 0 0 0 0 0 0 0 1 1 1\n"
                 << "Light 1 Directional 1 1 1 " << valueAndUnit
                 << " 10 25 45 true" << lightRecordSuffix << '\n'
                 << extraRecords;
            file.close();
            return !Scene::LoadFromFile(path, destination);
        };
        const bool rejectedWrongUnit = writeInvalidScene("unit", "1000 Lumens");
        const bool rejectedNonfinite = writeInvalidScene("nonfinite", "nan Lux");
        const bool rejectedNegative = writeInvalidScene("negative", "-1 Lux");
        const bool rejectedOutOfRange = writeInvalidScene("range", "1000000001 Lux");
        const bool rejectedTrailingToken = writeInvalidScene("trailing", "1000 Lux", " unexpected");
        const bool rejectedDuplicate = writeInvalidScene("duplicate", "1000 Lux", {},
            "Light 1 Directional 1 1 1 2000 Lux 10 25 45 true\n");
        const LightComponent* retainedLight = destination.TryGetLightComponent(preservedEntity);
        const bool destinationPreserved = destination.GetName() == "Preserved Destination"
            && destination.FindEntityByName("Preserved") == preservedEntity
            && retainedLight && retainedLight->PhotometricValue == 12000.0
            && retainedLight->PhotometricUnit == LightPhotometricUnit::Lux;
        LightComponent invalidReplacement = preservedLight;
        invalidReplacement.PhotometricUnit = LightPhotometricUnit::Lumens;
        const bool componentReplacementRejected = !destination.AddLightComponent(
                preservedEntity, invalidReplacement)
            && destination.TryGetLightComponent(preservedEntity)
            && destination.TryGetLightComponent(preservedEntity)->PhotometricValue == 12000.0;
        LightComponent replacement = point;
        replacement.Color = { 0.25f, 0.5f, 0.75f };
        replacement.PhotometricValue = 2400.0;
        replacement.Range = 42.0f;
        replacement.InnerConeDegrees = 12.0f;
        replacement.OuterConeDegrees = 38.0f;
        replacement.CastsShadows = false;
        const bool typedReplacementAccepted =
            destination.SetLightComponent(preservedEntity, replacement);
        const LightComponent* replaced = destination.TryGetLightComponent(preservedEntity);
        LightComponent invalidTypedReplacement = replacement;
        invalidTypedReplacement.PhotometricUnit = LightPhotometricUnit::Lux;
        const bool replacementPublished = replaced
            && replaced->Type == replacement.Type
            && replaced->Color.X == replacement.Color.X
            && replaced->Color.Y == replacement.Color.Y
            && replaced->Color.Z == replacement.Color.Z
            && replaced->PhotometricValue == replacement.PhotometricValue
            && replaced->PhotometricUnit == replacement.PhotometricUnit
            && replaced->Range == replacement.Range
            && replaced->InnerConeDegrees == replacement.InnerConeDegrees
            && replaced->OuterConeDegrees == replacement.OuterConeDegrees
            && replaced->CastsShadows == replacement.CastsShadows;
        const Entity noLight = destination.CreateEntity("No light component");
        const bool typedReplacementTransactional = replacementPublished
            && !destination.SetLightComponent(preservedEntity, invalidTypedReplacement)
            && !destination.SetLightComponent(noLight, replacement)
            && destination.TryGetLightComponent(preservedEntity)
            && destination.TryGetLightComponent(preservedEntity)->PhotometricUnit
                == replacement.PhotometricUnit
            && destination.TryGetLightComponent(preservedEntity)->PhotometricValue
                == replacement.PhotometricValue;

        std::error_code cleanupError;
        for (const std::filesystem::path& path : cleanupPaths)
            std::filesystem::remove(path, cleanupError);

        return Expect(mappingValid && legacyAboveBoundaryRejected,
                "light defaults, type-dependent units, labels, legacy scales, and migration bounds are deterministic")
            && Expect(diagnosticValid && invalidDiagnosticTransactional,
                "photometric readout publishes value, unit, effective EV100, and exposure scale transactionally")
            && Expect(roundTripPublicationValid,
                "scene version 5 round trips self-describing units through snapshot and clustered-grid records")
            && Expect(migratedEveryLegacyVersion,
                "scene versions 1-4 migrate legacy directional and local-light values with stable per-type ratios")
            && Expect(rejectedWrongUnit && rejectedNonfinite && rejectedNegative
                    && rejectedOutOfRange && rejectedTrailingToken && rejectedDuplicate
                    && destinationPreserved && componentReplacementRejected,
                "invalid photometric records and component attachments preserve the prior destination state")
            && Expect(typedReplacementAccepted && typedReplacementTransactional,
                "typed light replacement accepts one complete valid value and rejects invalid or absent-component targets transactionally");
    }

    bool TestSceneRenderSnapshotExtractionAndRetainedEpochs()
    {
        Engine::Scene scene("Render Snapshot");
        const Engine::Entity mainCamera = scene.GetMainCameraEntity();
        scene.SetEntityWorldPosition(mainCamera, { 1000.25, -22.5, 9.75 });

        const Engine::Entity secondaryCamera = scene.CreateEntity("Secondary Camera");
        Engine::CameraComponent secondaryCameraComponent;
        secondaryCameraComponent.Primary = true;
        secondaryCameraComponent.Projection.VerticalFovDegrees = 72.0f;
        scene.AddCameraComponent(secondaryCamera, secondaryCameraComponent);

        const Engine::Entity invalidVisibleMesh = scene.CreateEntity("Invalid Visible Mesh");
        Engine::MeshRendererComponent invalidMeshComponent;
        invalidMeshComponent.CastsShadows = false;
        scene.AddMeshRendererComponent(invalidVisibleMesh, invalidMeshComponent);

        const Engine::Entity hiddenMesh = scene.CreateEntity("Hidden Mesh");
        Engine::MeshRendererComponent hiddenMeshComponent;
        hiddenMeshComponent.MeshAsset = 11;
        hiddenMeshComponent.MaterialAsset = 12;
        hiddenMeshComponent.Visible = false;
        scene.AddMeshRendererComponent(hiddenMesh, hiddenMeshComponent);

        const Engine::Entity visibleMesh = scene.CreateEntity("Visible Mesh");
        Engine::TransformComponent* visibleTransform = scene.TryGetTransform(visibleMesh);
        scene.SetEntityWorldPosition(visibleMesh, { 1234567890123.5, 4.0, -8.0 });
        visibleTransform->RotationDegrees = { 10.0f, 20.0f, 30.0f };
        visibleTransform->Scale = { 2.0f, 3.0f, 4.0f };
        Engine::MeshRendererComponent visibleMeshComponent;
        visibleMeshComponent.MeshAsset = 42;
        visibleMeshComponent.MaterialAsset = 84;
        scene.AddMeshRendererComponent(visibleMesh, visibleMeshComponent);

        const Engine::Entity lightEntity = scene.CreateEntity("Light");
        Engine::LightComponent lightComponent;
        lightComponent.Type = Engine::LightType::Spot;
        lightComponent.PhotometricUnit = Engine::LightPhotometricUnit::Lumens;
        lightComponent.Color = { 0.2f, 0.4f, 0.8f };
        lightComponent.PhotometricValue = 750.0;
        lightComponent.Range = 125.0f;
        lightComponent.InnerConeDegrees = 15.0f;
        lightComponent.OuterConeDegrees = 35.0f;
        lightComponent.CastsShadows = false;
        scene.AddLightComponent(lightEntity, lightComponent);

        Engine::EditorCamera renderCamera;
        renderCamera.SetPosition({ 1000.25, -22.5, 9.75 });
        const std::shared_ptr<const Engine::SceneRenderSnapshot> first =
            std::make_shared<const Engine::SceneRenderSnapshot>(
                scene.ExtractRenderSnapshot(41, renderCamera.GetCameraView()));

        scene.SetEntityWorldPosition(visibleMesh, { -1.0, 4.0, -8.0 });
        scene.DestroyEntity(lightEntity);
        const std::shared_ptr<const Engine::SceneRenderSnapshot> second =
            std::make_shared<const Engine::SceneRenderSnapshot>(
                scene.ExtractRenderSnapshot(42, renderCamera.GetCameraView()));

        const bool cameraAuthorityValid = first
            && first->MainCameraEntity == mainCamera.Id
            && first->Views.size() == 1
            && first->Views[0].Camera.WorldPosition.X == 1000.25
            && first->Cameras.size() == 2
            && first->Cameras[0].SourceEntity == mainCamera.Id
            && first->Cameras[0].Main
            && first->Cameras[0].Transform.Position.Sector.X == 0
            && first->Cameras[0].Transform.Position.Local.X == 1000.25
            && first->Cameras[1].SourceEntity == secondaryCamera.Id
            && !first->Cameras[1].Main
            && first->Cameras[1].Projection.VerticalFovDegrees == 72.0f;
        const bool meshExtractionValid = first
            && first->Meshes.size() == 2
            && first->Meshes[0].SourceEntity == invalidVisibleMesh.Id
            && first->Meshes[0].MeshAsset == Engine::kInvalidAssetHandle
            && !first->Meshes[0].CastsShadows
            && first->Meshes[1].SourceEntity == visibleMesh.Id
            && first->Meshes[1].MeshAsset == 42
            && first->Meshes[1].MaterialAsset == 84
            && first->Meshes[1].Transform.Position.Sector.X == 301408176
            && first->Meshes[1].Transform.Position.Local.X == 1227.5
            && first->Meshes[1].Transform.RotationDegrees.Y == 20.0f
            && first->Meshes[1].Transform.Scale.Z == 4.0f;
        const bool lightExtractionValid = first
            && first->Lights.size() == 1
            && first->Lights[0].SourceEntity == lightEntity.Id
            && first->Lights[0].Type == Engine::LightType::Spot
            && first->Lights[0].Color.Z == 0.8f
            && first->Lights[0].PhotometricValue == 750.0
            && first->Lights[0].PhotometricUnit == Engine::LightPhotometricUnit::Lumens
            && first->Lights[0].Range == 125.0f
            && first->Lights[0].InnerConeDegrees == 15.0f
            && first->Lights[0].OuterConeDegrees == 35.0f
            && !first->Lights[0].CastsShadows;
        const bool publicationValid = second
            && second != first
            && first->FrameIndex == 41
            && second->FrameIndex == 42
            && first->Meshes[1].Transform.Position.Sector.X == 301408176
            && first->Meshes[1].Transform.Position.Local.X == 1227.5
            && second->Meshes[1].Transform.Position.Sector.X == 0
            && second->Meshes[1].Transform.Position.Local.X == -1.0
            && first->Lights.size() == 1
            && second->Lights.empty();
        return Expect(cameraAuthorityValid, "the snapshot copies deterministic camera records and authoritative main-camera identity")
            && Expect(meshExtractionValid, "visible meshes retain stable entity and asset handles while hidden meshes are omitted")
            && Expect(lightExtractionValid, "the snapshot copies backend-neutral light state")
            && Expect(publicationValid, "extracting a new frame retains an immutable older snapshot epoch");
    }

    bool TestSceneRejectsTruncatedComponent()
    {
        const std::filesystem::path path = TestFilePath("scene-truncated.spiral");
        {
            std::ofstream file(path);
            file << "SpiralScene 1\n[Entities]\nNextEntityId 2\nMainCameraEntity 1\n"
                 << "Entity 1 \"Camera\"\nTransform 1 0 0\n";
        }

        Engine::Scene loaded;
        const bool rejected = !Engine::Scene::LoadFromFile(path, loaded);
        std::error_code error;
        std::filesystem::remove(path, error);
        return Expect(rejected, "a truncated Transform record is rejected");
    }

    bool TestSceneLoadsVersionOneCamera()
    {
        const std::filesystem::path path = TestFilePath("scene-version-one.spiral");
        {
            std::ofstream file(path);
            file << "SpiralScene 1\nName \"Legacy\"\n\n[MainCamera]\nPrimary true\nVerticalFovDegrees 60\nNearClip 0.1\nFarClip 100\n\n"
                 << "[MainCamera.Transform]\nPosition 0 0 -3.35\nRotationDegrees 0 0 0\nScale 1 1 1\n\n"
                 << "[Entities]\nNextEntityId 2\nMainCameraEntity 1\nEntity 1 \"Main Camera\"\n"
                 << "Transform 1 0 0 -3.35 0 0 0 1 1 1\nCamera 1 true 60 0.1 100\n";
        }

        Engine::Scene loaded;
        const bool result = Engine::Scene::LoadFromFile(path, loaded);
        std::error_code error;
        std::filesystem::remove(path, error);
        const Engine::Math::Vec3& background = loaded.GetMainCamera().BackgroundColor;
        return Expect(result, "a version-one scene still loads")
            && Expect(background.X == 0.08f && background.Y == 0.09f && background.Z == 0.10f,
                "a version-one camera receives the default background color");
    }

    bool TestSceneRejectsDuplicateEntities()
    {
        const std::filesystem::path path = TestFilePath("scene-duplicate.spiral");
        {
            std::ofstream file(path);
            file << "SpiralScene 1\n[Entities]\nNextEntityId 2\nMainCameraEntity 1\n"
                 << "Entity 1 \"First\"\nEntity 1 \"Second\"\n";
        }

        Engine::Scene loaded;
        const bool rejected = !Engine::Scene::LoadFromFile(path, loaded);
        std::error_code error;
        std::filesystem::remove(path, error);
        return Expect(rejected, "duplicate entity IDs are rejected");
    }

    Engine::RHI::AdapterCandidate MakeCapabilityCandidate(std::string name, Engine::RHI::AdapterType type, std::int64_t score)
    {
        using namespace Engine::RHI;

        AdapterCandidate candidate;
        candidate.CandidateBackend = Backend::NVRHIVulkan;
        candidate.Identity.Name = std::move(name);
        candidate.Identity.Type = type;
        candidate.Queues.Graphics = true;
        candidate.Queues.Present = true;
        candidate.ApiMajor = 1;
        candidate.ApiMinor = 3;
        candidate.MaximumTextureDimension2D = 8192;
        candidate.TimelineSynchronization = true;
        candidate.PerformanceScore = score;
        candidate.Formats.push_back({
            Format::R8G8B8A8Unorm,
            FormatUsage::Sampled | FormatUsage::ColorAttachment | FormatUsage::CopySource,
            1
        });
        candidate.Formats.push_back({ Format::D32Float, FormatUsage::DepthStencil, 1 });
        return candidate;
    }

    Engine::RHI::CapabilityProfile MakeBootstrapCapabilityProfile()
    {
        using namespace Engine::RHI;

        CapabilityProfile profile;
        profile.Name = "Test Bootstrap Presentation V1";
        profile.MinimumApiMajor = 1;
        profile.MinimumApiMinor = 3;
        profile.MinimumTextureDimension2D = 4096;
        profile.RequirePresent = true;
        profile.RequireCompute = true;
        profile.RequireCopy = true;
        profile.RequireTimelineSynchronization = true;
        profile.RequiredFormats.push_back({ Format::R8G8B8A8Unorm, FormatUsage::ColorAttachment | FormatUsage::CopySource });
        profile.RequiredFormats.push_back({ Format::D32Float, FormatUsage::DepthStencil });
        return profile;
    }

    bool TestCapabilityStateKeepsLifecycleStagesDistinct()
    {
        using namespace Engine::RHI;

        const CapabilityState advertisedOnly = MakeCapabilityState(true, false, false, false, "reported by adapter");
        const CapabilityState implementedWithoutHardware = MakeCapabilityState(false, true, true, true, "portable fallback exists");
        const CapabilityState exercised = MakeCapabilityState(true, true, true, true, "runtime smoke");
        return Expect(advertisedOnly.IsValid() && !advertisedOnly.IsUsable(), "advertised support is not treated as enabled or implemented")
            && Expect(implementedWithoutHardware.IsValid() && !implementedWithoutHardware.Enabled && !implementedWithoutHardware.Exercised,
                "unadvertised hardware support cannot become enabled or exercised")
            && Expect(exercised.IsValid() && exercised.IsUsable() && exercised.Exercised,
                "an exercised feature records all prerequisite lifecycle stages");
    }

    bool TestCapabilitySelectionRetainsFallbacksAndRejections()
    {
        using namespace Engine::RHI;

        CapabilityProfile profile = MakeBootstrapCapabilityProfile();
        std::vector<AdapterCandidate> candidates;
        candidates.push_back(MakeCapabilityCandidate("Preferred But Incomplete", AdapterType::Discrete, 100));
        candidates.back().Queues.Present = false;
        candidates.push_back(MakeCapabilityCandidate("Integrated Complete", AdapterType::Integrated, 50));

        const AdapterSelectionResult result = EvaluateAdapterCandidates(profile, candidates, "Preferred But Incomplete");
        return Expect(result.HasSelection() && result.SelectedIndex == 1, "an invalid preferred adapter falls back to a qualified candidate")
            && Expect(!result.Evaluations[0].Accepted && !result.Evaluations[0].RejectionReasons.empty(),
                "the preferred adapter rejection reason is retained")
            && Expect(result.Evaluations[1].Fallbacks.size() == 2,
                "missing compute and copy queues select explicit graphics-queue fallbacks");
    }

    bool TestCapabilitySelectionValidatesFormatUsageAndStableRanking()
    {
        using namespace Engine::RHI;

        CapabilityProfile profile = MakeBootstrapCapabilityProfile();
        profile.RequireCompute = false;
        profile.RequireCopy = false;

        std::vector<AdapterCandidate> candidates;
        candidates.push_back(MakeCapabilityCandidate("Zulu", AdapterType::Discrete, 100));
        candidates.push_back(MakeCapabilityCandidate("Alpha", AdapterType::Discrete, 100));
        candidates.push_back(MakeCapabilityCandidate("Missing Color Usage", AdapterType::Discrete, 1000));
        candidates.back().Formats[0].Usages = FormatUsage::Sampled;

        const AdapterSelectionResult result = EvaluateAdapterCandidates(profile, candidates);
        return Expect(result.HasSelection() && result.SelectedIndex == 1, "equal candidates use a stable identity tie-break")
            && Expect(!result.Evaluations[2].Accepted && !result.Evaluations[2].RejectionReasons.empty(),
                "format presence without the required usage is rejected");
    }

    bool TestCapabilitySelectionRejectsApiLimitsAndSynchronization()
    {
        using namespace Engine::RHI;

        CapabilityProfile profile = MakeBootstrapCapabilityProfile();
        profile.RequireCompute = false;
        profile.RequireCopy = false;
        AdapterCandidate candidate = MakeCapabilityCandidate("Old Limited Device", AdapterType::Integrated, 10);
        candidate.ApiMinor = 2;
        candidate.MaximumTextureDimension2D = 2048;
        candidate.TimelineSynchronization = false;

        const AdapterSelectionResult result = EvaluateAdapterCandidates(profile, { candidate });
        return Expect(!result.HasSelection(), "a candidate that misses API, limit, and synchronization requirements is rejected")
            && Expect(result.Evaluations.size() == 1 && result.Evaluations[0].RejectionReasons.size() == 3,
                "each independent bootstrap requirement retains a rejection reason");
    }

    bool TestCapabilitySelectionHonorsStrictPreference()
    {
        using namespace Engine::RHI;

        CapabilityProfile profile = MakeBootstrapCapabilityProfile();
        profile.RequireCompute = false;
        profile.RequireCopy = false;
        std::vector<AdapterCandidate> candidates;
        candidates.push_back(MakeCapabilityCandidate("Requested Adapter", AdapterType::Integrated, 10));
        candidates.back().Identity.StableId = "adapter-id-requested";
        candidates.push_back(MakeCapabilityCandidate("Faster Adapter", AdapterType::Discrete, 1000));
        candidates.back().Identity.StableId = "adapter-id-faster";

        const AdapterSelectionResult selected = EvaluateAdapterCandidates(profile, candidates, "adapter-id-requested", true);
        const AdapterSelectionResult missing = EvaluateAdapterCandidates(profile, candidates, "Missing Adapter", true);
        return Expect(selected.HasSelection() && selected.SelectedIndex == 0,
                   "strict preference selects the requested qualified adapter even when another adapter ranks higher")
            && Expect(!selected.Evaluations[1].Accepted && selected.Evaluations[1].RejectionReasons.size() == 1,
                "strict preference records why otherwise-qualified adapters are not eligible")
            && Expect(!missing.HasSelection(), "strict preference fails when the requested adapter is unavailable");
    }

    bool TestCapabilityDiagnosticsHelpersAreDeterministicAndBoundsSafe()
    {
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.AdapterCandidates.push_back(MakeCapabilityCandidate("Selected Adapter", AdapterType::Discrete, 100));
        capabilities.AdapterCandidates[0].Identity.StableId = "adapter-selected";
        capabilities.AdapterSelection.SelectedIndex = 0;
        capabilities.AdapterSelection.Evaluations.push_back({ 0, true, 100, {}, {} });

        const std::string usages = FormatUsagesToString(
            FormatUsage::Sampled | FormatUsage::ColorAttachment | FormatUsage::CopySource);
        const bool validSelection = capabilities.GetSelectedAdapter()
            && capabilities.GetSelectedAdapter()->Identity.StableId == "adapter-selected"
            && capabilities.GetSelectedAdapterEvaluation()
            && capabilities.GetSelectedAdapterEvaluation()->Accepted;

        capabilities.AdapterSelection.SelectedIndex = 3;
        capabilities.AdapterSelection.Evaluations.push_back({ 3, true, 100, {}, {} });
        return Expect(validSelection, "diagnostics helpers resolve a valid selected candidate and evaluation")
            && Expect(usages == "sampled, color attachment, copy source",
                "format usage diagnostics use a deterministic readable order")
            && Expect(FormatUsagesToString(FormatUsage::None) == "none", "empty format usages are explicit")
            && Expect(!capabilities.GetSelectedAdapter() && !capabilities.GetSelectedAdapterEvaluation(),
                "malformed selected indices do not escape the capability report bounds");
    }

    bool TestEditorCapabilityReasonDiagnosticsPreserveFallbacksAndRejections()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.Fallbacks.emplace_back("preferred adapter was unavailable; selected fallback adapter");
        capabilities.AdapterCandidates.push_back(MakeCapabilityCandidate("Selected Adapter", AdapterType::Integrated, 10));
        capabilities.AdapterCandidates.push_back(MakeCapabilityCandidate("Rejected Adapter", AdapterType::Discrete, 100));
        capabilities.AdapterSelection.SelectedIndex = 0;
        capabilities.AdapterSelection.Evaluations.push_back({ 0, true, 10, {}, { "compute work aliases the graphics queue" } });
        capabilities.AdapterSelection.Evaluations.push_back({ 1, false, 100, { "presentation support is unavailable" }, {} });

        const RendererCapabilityReasonDiagnostics diagnostics = BuildRendererCapabilityReasonDiagnostics(capabilities);
        return Expect(diagnostics.SelectedFallbacks.size() == 1
                && diagnostics.SelectedFallbacks[0] == "preferred adapter was unavailable; selected fallback adapter",
                "editor diagnostics preserve the selected-device fallback reason")
            && Expect(diagnostics.AdapterCandidates.size() == 2
                && diagnostics.AdapterCandidates[0].Selected
                && diagnostics.AdapterCandidates[0].Fallbacks.size() == 1
                && diagnostics.AdapterCandidates[0].Fallbacks[0] == "compute work aliases the graphics queue",
                "editor diagnostics preserve the selected candidate and its queue fallback")
            && Expect(!diagnostics.AdapterCandidates[1].Accepted
                && diagnostics.AdapterCandidates[1].RejectionReasons.size() == 1
                && diagnostics.AdapterCandidates[1].RejectionReasons[0] == "presentation support is unavailable",
                "editor diagnostics preserve rejected-candidate reasons");
    }

    bool TestFrameTimingCapabilityGroupSelectsUsableGpuTimestamps()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.GetFeature(DeviceFeature::Timestamps) = MakeCapabilityState(
            true, true, true, true, "timestamp query path is exercised");

        CapabilityGroupState group = BuildFrameTimingCapabilityGroup(capabilities, true);
        return Expect(group.Group == CapabilityGroupId::Phase3FrameTimingV1,
                   "frame timing uses a stable versioned capability group")
            && Expect(group.PreferredPath == CapabilityPath::GpuTimestamps
                    && group.SelectedPath == CapabilityPath::GpuTimestamps,
                "usable GPU timestamps select the preferred timing path")
            && Expect(group.Implemented && !group.Exercised && group.Fallbacks.empty(),
                "consumer exercise remains distinct from feature exercise")
            && Expect(group.IsValid() && group.IsUsable(), "the selected GPU timing group is valid and usable");
    }

    bool TestFrameTimingCapabilityGroupSelectsPortableCpuFallback()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.GetFeature(DeviceFeature::Timestamps) = MakeCapabilityState(
            true, false, false, false, "advertised but the query path is not implemented");

        CapabilityGroupState group = BuildFrameTimingCapabilityGroup(capabilities, false);
        const bool selectedFallback = group.PreferredPath == CapabilityPath::GpuTimestamps
            && group.SelectedPath == CapabilityPath::CpuSteadyClock
            && group.Implemented && !group.Exercised;
        const bool retainedReasons = group.Fallbacks.size() == 1
            && group.UnsupportedReasons.size() == 1
            && group.UnsupportedReasons[0] == "advertised but the query path is not implemented";

        group.Exercised = true;
        group.Qualification = QualificationLevel::Presentation;
        capabilities.CapabilityGroups.push_back(group);
        const CapabilityGroupState* published = capabilities.GetCapabilityGroup(CapabilityGroupId::Phase3FrameTimingV1);
        return Expect(selectedFallback, "unusable GPU timestamps select the portable CPU timing path")
            && Expect(retainedReasons, "the fallback retains the unavailable GPU path reason")
            && Expect(published && published->IsValid() && published->Exercised,
                "the exercised group is published through bounds-safe device diagnostics")
            && Expect(!capabilities.GetCapabilityGroup(CapabilityGroupId::Count),
                "unknown capability groups do not escape the report bounds");
    }

    bool TestFrameTimingCapabilityGroupRejectsInvalidTimestampLifecycle()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        CapabilityState& timestamps = capabilities.GetFeature(DeviceFeature::Timestamps);
        timestamps.Advertised = false;
        timestamps.Enabled = true;
        timestamps.Implemented = true;
        timestamps.Exercised = true;
        timestamps.Detail = "invalid synthetic lifecycle";

        const CapabilityGroupState group = BuildFrameTimingCapabilityGroup(capabilities, false);
        return Expect(!timestamps.IsValid(), "the synthetic timestamp lifecycle is invalid")
            && Expect(group.SelectedPath == CapabilityPath::CpuSteadyClock,
                "an invalid timestamp lifecycle cannot select GPU timing")
            && Expect(group.UnsupportedReasons.size() == 1
                    && group.UnsupportedReasons[0] == "invalid synthetic lifecycle",
                "invalid optional-path diagnostics survive fallback selection");
    }

    bool TestTransientCapabilityGroupSelectsPlacedAliasingOnlyWhenBothRhiFeaturesAreUsable()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.GetFeature(DeviceFeature::PlacedResources) = MakeCapabilityState(
            true, true, true, true, "placed resources are translated and exercised");
        capabilities.GetFeature(DeviceFeature::AliasingBarriers) = MakeCapabilityState(
            true, true, true, true, "aliasing barriers are translated and exercised");

        const CapabilityGroupState group = RenderGraph::BuildTransientResourceCapabilityGroup(capabilities);
        return Expect(group.Group == CapabilityGroupId::Phase3TransientResourcesV1,
                   "transient resources use a stable versioned capability group")
            && Expect(group.PreferredPath == CapabilityPath::PlacedAliasedTransient
                    && group.SelectedPath == CapabilityPath::PlacedAliasedTransient,
                "only usable placement plus alias barriers select the aliased path")
            && Expect(group.Implemented && !group.Exercised && group.Fallbacks.empty()
                    && group.IsValid() && group.IsUsable(),
                "the selected aliased policy remains separately exercised from feature evidence");
    }

    bool TestTransientCapabilityGroupSelectsGpuRetiredNonAliasedFallback()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        DeviceCapabilities capabilities;
        capabilities.GetFeature(DeviceFeature::PlacedResources) = MakeCapabilityState(
            true, true, true, true, "placed resources are translated and exercised");
        capabilities.GetFeature(DeviceFeature::AliasingBarriers) = MakeCapabilityState(
            false, false, false, false, "alias barriers are not translated by the active RHI device");

        CapabilityGroupState group = RenderGraph::BuildTransientResourceCapabilityGroup(capabilities);
        const bool fallback = group.PreferredPath == CapabilityPath::PlacedAliasedTransient
            && group.SelectedPath == CapabilityPath::NonAliasedGpuRetiredPool
            && group.Implemented && !group.Exercised
            && group.Fallbacks.size() == 1 && group.UnsupportedReasons.size() == 2
            && group.Fallbacks[0].find("GPU-retired reuse") != std::string::npos;

        group.Exercised = true;
        group.Qualification = QualificationLevel::Presentation;
        capabilities.CapabilityGroups.push_back(group);
        const CapabilityGroupState* published = capabilities.GetCapabilityGroup(
            CapabilityGroupId::Phase3TransientResourcesV1);
        return Expect(fallback, "missing alias barriers select the committed or pooled non-aliased GPU-retired fallback")
            && Expect(published && published->IsValid() && published->Exercised,
                "the selected fallback policy is publishable with its independent runtime exercise");
    }

    bool TestPortableShaderContract()
    {
        using namespace Engine;
        PortableShaderRequest request;
        request.SourceName = "fixture.slang"; request.Source = "float4 main() : SV_Target { return 1; }"; request.EntryPoint = "main";
        request.Stage = RHI::ShaderStage::Pixel; request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
        request.CompilerIdentity = "Slang"; request.CompilerVersion = "2026.13.1";
        request.CompilerPackageHash = "slang-archive-sha256";
        request.DownstreamCompilerPackageHash = "dxc-archive-sha256";
        request.Defines = { "B=2", "A=1" }; request.Options = { "-O3" };
        request.Dependencies = { { "b.slang", "2", "b" }, { "a.slang", "1", "a" } };
        request.ExpectedLayout = {
            { "View", 'b', 0, 0, RHI::ShaderStage::Pixel, "ConstantBuffer", "constant-buffer", 1, 64, 0, 0 }
        };
        const std::string key = PortableShaderContract::CacheKey(request);
        PortableShaderRequest reordered = request; std::reverse(reordered.Defines.begin(), reordered.Defines.end()); std::reverse(reordered.Dependencies.begin(), reordered.Dependencies.end());
        std::string error;
        const std::vector<PortableShaderBinding> reflection = request.ExpectedLayout;
        const bool accepted = PortableShaderContract::Validate(request, reflection, {}, error);
        reordered.Source += " "; const bool sourceInvalidates = key != PortableShaderContract::CacheKey(reordered);
        reordered = request; reordered.Dependencies[0].ContentHash = "changed"; const bool dependencyInvalidates = key != PortableShaderContract::CacheKey(reordered);
        reordered = request; reordered.LayoutVersion++; const bool versionInvalidates = key != PortableShaderContract::CacheKey(reordered);
        const auto invalidates = [&](const std::function<void(PortableShaderRequest&)>& mutate)
        {
            PortableShaderRequest changed = request;
            mutate(changed);
            return key != PortableShaderContract::CacheKey(changed);
        };
        const bool independentInputs = invalidates([](auto& r) { r.Stage = RHI::ShaderStage::Vertex; })
            && invalidates([](auto& r) { r.Targets = { PortableShaderTarget::Dxil }; })
            && invalidates([](auto& r) { r.Defines[0] = "B=3"; })
            && invalidates([](auto& r) { r.CompilerIdentity = "DXC"; })
            && invalidates([](auto& r) { r.CompilerVersion = "2026.13.2"; })
            && invalidates([](auto& r) { r.CompilerPackageHash = "changed-package-hash"; })
            && invalidates([](auto& r) { r.DownstreamCompilerPackageHash = "changed-downstream-package-hash"; })
            && invalidates([](auto& r) { r.Options.push_back("-Od"); })
            && invalidates([](auto& r) { r.ReflectionVersion++; })
            && invalidates([](auto& r) { r.Conventions.Version++; })
            && invalidates([](auto& r) { r.ExpectedLayout[0].Register++; })
            && invalidates([](auto& r) { r.ExpectedLayout[0].ByteSize++; });
        auto mismatch = reflection; mismatch[0].Register = 1;
        const bool layoutRejected = !PortableShaderContract::Validate(request, mismatch, {}, error);
        const auto rejectsBindingMutation = [&](const std::function<void(PortableShaderBinding&)>& mutate)
        {
            auto changed = reflection;
            mutate(changed[0]);
            return !PortableShaderContract::Validate(request, changed, {}, error);
        };
        const bool richLayoutRejected = rejectsBindingMutation([](auto& binding) { binding.Name = "Other"; })
            && rejectsBindingMutation([](auto& binding) { binding.ResourceKind = "Texture2D"; })
            && rejectsBindingMutation([](auto& binding) { binding.TypeShape = "float32x4"; })
            && rejectsBindingMutation([](auto& binding) { binding.Count = 2; })
            && rejectsBindingMutation([](auto& binding) { binding.ByteSize = 80; });
        const std::filesystem::path path = TestFilePath("portable-shader.shaderpkg");
        PortableShaderPackage written; written.Key = key; written.Dxil = { 1, 2 }; written.Spirv = { 3, 4 }; written.Reflection = reflection;
        PortableShaderPackage loaded;
        const bool roundTrip = PortableShaderContract::StoreAtomic(path, written)
            && PortableShaderContract::Load(path, request, loaded) && loaded == written;

        PortableShaderPackage missingRequestedArtifact = written;
        missingRequestedArtifact.Dxil.clear();
        PortableShaderRequest spirvOnlyRequest = request;
        spirvOnlyRequest.Targets = { PortableShaderTarget::Spirv };
        PortableShaderPackage spirvOnlyPackage = missingRequestedArtifact;
        spirvOnlyPackage.Key = PortableShaderContract::CacheKey(spirvOnlyRequest);
        std::string packageError;
        const bool artifactCompleteness = !PortableShaderContract::ValidatePackage(request, missingRequestedArtifact, packageError)
            && packageError.find("missing requested DXIL artifact") != std::string::npos
            && PortableShaderContract::ValidatePackage(spirvOnlyRequest, spirvOnlyPackage, packageError);
        const std::filesystem::path incompletePath = TestFilePath("portable-shader-incomplete.shaderpkg");
        const bool incompleteCacheRejected = PortableShaderContract::StoreAtomic(incompletePath, missingRequestedArtifact)
            && !PortableShaderContract::Load(incompletePath, request, loaded);

        PortableShaderPackage sentinel;
        sentinel.Version = 77;
        sentinel.Key = "sentinel-key";
        sentinel.Dxil = { 91 };
        sentinel.Spirv = { 92 };
        sentinel.Reflection = { { "Sentinel", 'u', 9, 8, RHI::ShaderStage::Compute, "RWTexture3D", "uint32", 7, 6, 5, 4 } };
        sentinel.VertexInputs = { { "SentinelInput", "SENTINEL", 3, 2, "float64x2", 16, 1, 2 } };
        sentinel.Conventions.Coordinates = "SentinelCoordinates";
        sentinel.Diagnostics = { { "sentinel", "entry", "target", "backend", "message" } };
        PortableShaderPackage output = sentinel;
        PortableShaderRequest wrongKeyRequest = request;
        wrongKeyRequest.Source += " changed";
        const bool badKeyRejected = !PortableShaderContract::Load(path, wrongKeyRequest, output) && output == sentinel;

        std::ifstream validStream(path, std::ios::binary);
        const std::vector<char> validBytes(
            (std::istreambuf_iterator<char>(validStream)),
            std::istreambuf_iterator<char>());
        std::vector<char> wrongVersionBytes = validBytes;
        wrongVersionBytes[5] = 99;
        { std::ofstream corrupt(path, std::ios::binary | std::ios::trunc); corrupt.write(wrongVersionBytes.data(), static_cast<std::streamsize>(wrongVersionBytes.size())); }
        const bool versionRejected = !PortableShaderContract::Load(path, request, output) && output == sentinel;
        { std::ofstream corrupt(path, std::ios::binary | std::ios::trunc); corrupt.write(validBytes.data(), static_cast<std::streamsize>(validBytes.size() - 3)); }
        const bool lateTruncationRejected = !PortableShaderContract::Load(path, request, output) && output == sentinel;

        const bool stableSha = PortableShaderContract::Sha256("abc")
            == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        const bool deterministicKey = key.size() == 64
            && key == PortableShaderContract::CacheKey(request)
            && key == PortableShaderContract::CacheKey(PortableShaderRequest(request));
        return Expect(stableSha && deterministicKey, "portable shader cache key is deterministic SHA-256")
            && Expect(accepted && sourceInvalidates && dependencyInvalidates && versionInvalidates && independentInputs, "portable shader key covers independently mutable compiler inputs")
            && Expect(layoutRejected && richLayoutRejected, "portable shader semantic layout collisions are rejected")
            && Expect(artifactCompleteness && incompleteCacheRejected,
                "portable shader cache accepts only every requested artifact while allowing unrequested artifacts to be empty")
            && Expect(roundTrip && badKeyRejected && versionRejected && lateTruncationRejected,
                "portable shader cache parse failures preserve every caller field");
    }

    bool TestSlangShaderCompilerProducesPortableValidatedPackages()
    {
        using namespace Engine;
        const std::filesystem::path cacheDirectory = TestFilePath("slang-shader-cache");
        std::error_code error;
        std::filesystem::remove_all(cacheDirectory, error);

        PortableShaderRequest request;
        request.SourceName = "portable-fixture.slang";
        request.Source = R"(
#include "portable-shared.inc"
#ifndef COLOR_SCALE
#define COLOR_SCALE 1
#endif
cbuffer View : register(b0, space0)
{
    float4x4 ViewProjection;
};
Texture2D Albedo : register(t1, space0);
SamplerState LinearSampler : register(s2, space0);
Texture2D Layers[2] : register(t3, space0);
Texture2D ReadOnlyTextures[2] : register(t0, space1);
SamplerState ReadOnlySamplers[2] : register(s0, space1);

float4 main(float4 position : SV_Position) : SV_Target
{
    return Albedo.Sample(LinearSampler, position.xy) + Layers[1].Sample(LinearSampler, position.xy)
        + ReadOnlyTextures[1].Sample(ReadOnlySamplers[1], position.xy)
        + ViewProjection[0] + IncludedColor * COLOR_SCALE;
}
)";
        request.EntryPoint = "main";
        request.Stage = RHI::ShaderStage::Pixel;
        #ifdef _WIN32
        request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
        #else
        request.Targets = { PortableShaderTarget::Spirv };
        #endif
        request.CompilerIdentity = "Slang";
        request.CompilerVersion = "2026.13.1";
        request.CompilerPackageHash = "fa1c9bcab2cdcd3626f7a1e250dd35d606c1b84745b64627f1dd63fca3746a70";
        #ifdef _WIN32
        request.DownstreamCompilerPackageHash = "a1e89031421cf3c1fca6627766ab3020ca4f962ac7e2caa7fab2b33a8436151e";
        #endif
        request.Defines = { "COLOR_SCALE=1" };
        request.Options = { "-O0" };
        PortableShaderDependency dependency;
        dependency.Path = "portable-shared.inc";
        dependency.Content = "static const float4 IncludedColor = float4(0.1, 0.2, 0.3, 0.4);\n";
        dependency.ContentHash = PortableShaderContract::Sha256(dependency.Content);
        request.Dependencies = { dependency };
        request.ExpectedLayout = {
            { "View", 'b', 0, 0, RHI::ShaderStage::Pixel, "ConstantBuffer", "struct{ViewProjection:float32x4x4:row-major@0}", 1, 64, 0, 0 },
            { "Albedo", 't', 1, 0, RHI::ShaderStage::Pixel, "Texture2D", "float32x4", 1, 0, 1, 4 },
            { "LinearSampler", 's', 2, 0, RHI::ShaderStage::Pixel, "SamplerState", "sampler", 1, 0, 0, 0 },
            { "Layers", 't', 3, 0, RHI::ShaderStage::Pixel, "Texture2D", "float32x4", 2, 0, 1, 4 },
            { "ReadOnlySamplers", 's', 0, 1, RHI::ShaderStage::Pixel, "SamplerState", "sampler", 2, 0, 0, 0 },
            { "ReadOnlyTextures", 't', 0, 1, RHI::ShaderStage::Pixel, "Texture2D", "float32x4", 2, 0, 1, 4 }
        };

        SlangShaderCompiler compiler(cacheDirectory);
        const PortableShaderPackage first = compiler.Compile(request);
        const PortableShaderPackage second = compiler.Compile(request);
        const auto printShaderDiagnostics = [](const PortableShaderPackage& package)
        {
            for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                std::cerr << "  Shader diagnostic: " << diagnostic.Target << ": " << diagnostic.Message << '\n';
        };
        if (!first.Succeeded()) printShaderDiagnostics(first);
        const bool compiled = first.Succeeded()
            #ifdef _WIN32
            && !first.Dxil.empty()
            #else
            && first.Dxil.empty()
            #endif
            && !first.Spirv.empty()
            && first.Reflection == request.ExpectedLayout && first.VertexInputs.empty()
            && first.Conventions == request.Conventions;
        const bool deterministic = second.Succeeded() && first.Dxil == second.Dxil
            && first.Spirv == second.Spirv && first.Reflection == second.Reflection
            && std::filesystem::exists(cacheDirectory / (first.Key + ".shaderpkg"));

        PortableShaderRequest changedDefine = request;
        changedDefine.Defines = { "COLOR_SCALE=2" };
        const PortableShaderPackage defineOutput = compiler.Compile(changedDefine);
        PortableShaderRequest changedInclude = request;
        changedInclude.Dependencies[0].Content = "static const float4 IncludedColor = float4(0.8, 0.7, 0.6, 0.5);\n";
        changedInclude.Dependencies[0].ContentHash = PortableShaderContract::Sha256(changedInclude.Dependencies[0].Content);
        const PortableShaderPackage includeOutput = compiler.Compile(changedInclude);
        PortableShaderRequest changedOptions = request;
        changedOptions.Options = { "-O3" };
        const PortableShaderPackage optionOutput = compiler.Compile(changedOptions);
        const bool appliedInputs = defineOutput.Succeeded() && includeOutput.Succeeded() && optionOutput.Succeeded()
            && (defineOutput.Dxil != first.Dxil || defineOutput.Spirv != first.Spirv)
            && (includeOutput.Dxil != first.Dxil || includeOutput.Spirv != first.Spirv)
            && (optionOutput.Dxil != first.Dxil || optionOutput.Spirv != first.Spirv);

        PortableShaderRequest unsupportedOption = request;
        unsupportedOption.Options = { "--not-an-admitted-option" };
        const PortableShaderPackage optionFailure = compiler.Compile(unsupportedOption);
        PortableShaderRequest undeclaredInclude = request;
        undeclaredInclude.Dependencies.clear();
        const PortableShaderPackage dependencyFailure = compiler.Compile(undeclaredInclude);
        PortableShaderRequest staleDependencyHash = request;
        staleDependencyHash.Dependencies[0].Content += "// changed";
        const PortableShaderPackage staleHashFailure = compiler.Compile(staleDependencyHash);
        PortableShaderRequest unusedDependency = request;
        PortableShaderDependency unused;
        unused.Path = "unused.inc";
        unused.Content = "static const float Unused = 1.0;\n";
        unused.ContentHash = PortableShaderContract::Sha256(unused.Content);
        unusedDependency.Dependencies.push_back(unused);
        const PortableShaderPackage unusedDependencyFailure = compiler.Compile(unusedDependency);

        PortableShaderRequest vertexRequest;
        vertexRequest.SourceName = "portable-vertex-fixture.slang";
        vertexRequest.Source = R"(
cbuffer View : register(b0, space0) { row_major float4x4 ViewProjection; };
struct VertexInput { float3 Position : POSITION; float2 TexCoord : TEXCOORD1; };
float4 main(VertexInput input) : SV_Position
{
    return mul(float4(input.Position + float3(input.TexCoord, 0.0), 1.0), ViewProjection);
}
)";
        vertexRequest.EntryPoint = "main";
        vertexRequest.Stage = RHI::ShaderStage::Vertex;
        vertexRequest.Targets = request.Targets;
        vertexRequest.CompilerIdentity = request.CompilerIdentity;
        vertexRequest.CompilerVersion = request.CompilerVersion;
        vertexRequest.CompilerPackageHash = request.CompilerPackageHash;
        vertexRequest.DownstreamCompilerPackageHash = request.DownstreamCompilerPackageHash;
        vertexRequest.ExpectedLayout = {
            { "View", 'b', 0, 0, RHI::ShaderStage::Vertex, "ConstantBuffer", "struct{ViewProjection:float32x4x4:row-major@0}", 1, 64, 0, 0 }
        };
        vertexRequest.ExpectedVertexInputs = {
            { "Position", "POSITION", 0, 0, "float32x3", 12, 1, 3 },
            { "TexCoord", "TEXCOORD", 1, 1, "float32x2", 8, 1, 2 }
        };
        const PortableShaderPackage vertexOutput = compiler.Compile(vertexRequest);
        if (!vertexOutput.Succeeded()) printShaderDiagnostics(vertexOutput);
        const bool vertexInterface = vertexOutput.Succeeded()
            && vertexOutput.VertexInputs == vertexRequest.ExpectedVertexInputs;

        PortableShaderRequest invalidSource = request;
        invalidSource.Source = "this is not valid Slang";
        const PortableShaderPackage sourceFailure = compiler.Compile(invalidSource);
        PortableShaderRequest invalidEntry = request;
        invalidEntry.EntryPoint = "missingEntry";
        const PortableShaderPackage entryFailure = compiler.Compile(invalidEntry);
        PortableShaderRequest mismatchedLayout = request;
        mismatchedLayout.ExpectedLayout[1].Register = 3;
        const PortableShaderPackage layoutFailure = compiler.Compile(mismatchedLayout);
        PortableShaderRequest mismatchedConvention = request;
        mismatchedConvention.Conventions.VulkanYFlip = false;
        const PortableShaderPackage conventionFailure = compiler.Compile(mismatchedConvention);
#ifndef _WIN32
        PortableShaderRequest unavailableDxil = request;
        unavailableDxil.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
        const PortableShaderPackage dxilFailure = compiler.Compile(unavailableDxil);
        const bool hostTargetContract = !dxilFailure.Succeeded() && !dxilFailure.Diagnostics.empty()
            && dxilFailure.Diagnostics.front().Message.find("DXIL target is unavailable on this host") != std::string::npos;
#else
        PortableShaderRequest incompletePackage = request;
        incompletePackage.Targets = { PortableShaderTarget::Dxil };
        const PortableShaderPackage incompleteFailure = compiler.Compile(incompletePackage);
        const bool hostTargetContract = !incompleteFailure.Succeeded() && !incompleteFailure.Diagnostics.empty()
            && incompleteFailure.Diagnostics.front().Message.find("requires the admitted paired DXIL+SPIR-V package") != std::string::npos;
#endif

        std::filesystem::remove_all(cacheDirectory, error);
        return Expect(compiled, "Slang produces the admitted host target package and linked-program reflection")
            & Expect(deterministic, "repeated Slang compilation returns deterministic cached bytes and reflection")
            & Expect(appliedInputs, "Slang defines, controlled includes, and optimization options change generated artifacts")
            & Expect(!optionFailure.Succeeded(), "unsupported compiler options return structured failures")
            & Expect(!dependencyFailure.Succeeded(), "undeclared include closure returns structured failure")
            & Expect(!staleHashFailure.Succeeded(), "stale dependency hashes return structured failure")
            & Expect(!unusedDependencyFailure.Succeeded(), "unused declared dependencies are rejected from the resolved closure")
            & Expect(vertexInterface, "Slang normalizes the vertex entry-point interface across DXIL and SPIR-V")
            & Expect(!sourceFailure.Succeeded() && !sourceFailure.Diagnostics.empty(), "invalid Slang source returns structured diagnostics")
            & Expect(!entryFailure.Succeeded() && !entryFailure.Diagnostics.empty(), "unknown Slang entry point returns structured diagnostics")
            & Expect(!layoutFailure.Succeeded() && !layoutFailure.Diagnostics.empty(), "real reflected layout rejects an expected-layout mismatch")
            & Expect(!conventionFailure.Succeeded() && !conventionFailure.Diagnostics.empty(),
                "a convention mismatch fails before artifact publication")
            & Expect(hostTargetContract, "unsupported host shader targets fail with explicit diagnostics");
    }

    Engine::PortableShaderPackage MakeSyntheticShaderPackage(const Engine::PortableShaderRequest& request, Engine::u8 seed)
    {
        Engine::PortableShaderPackage package;
        package.Key = Engine::PortableShaderContract::CacheKey(request);
        package.Dxil = { seed, static_cast<Engine::u8>(seed + 1) };
        package.Spirv = { static_cast<Engine::u8>(seed + 2), static_cast<Engine::u8>(seed + 3) };
        package.Reflection = request.ExpectedLayout;
        return package;
    }

    bool TestAsyncShaderPackagePublicationIsNonblockingDeduplicatedAndAtomic()
    {
        using namespace Engine;
        JobSystem& jobs = JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(1);

        std::mutex gateMutex;
        std::condition_variable gate;
        bool entered = false;
        bool release = false;
        std::atomic<int> compileCalls = 0;
        AsyncShaderPackageService service([&](const PortableShaderRequest& request)
        {
            ++compileCalls;
            std::unique_lock lock(gateMutex);
            entered = true;
            gate.notify_all();
            gate.wait(lock, [&]() { return release; });
            return MakeSyntheticShaderPackage(request, 11);
        });

        PortableShaderRequest request;
        request.SourceName = "async-fixture.slang";
        request.Source = "float4 main() : SV_Target { return 1; }";
        request.EntryPoint = "main";
        request.Stage = RHI::ShaderStage::Pixel;
        request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
        request.CompilerIdentity = "ControlledCompiler";

        // Waiting for the compile would hang here, since only this thread opens the gate later.
        ShaderPackageRequestHandle first;
        const double requestCpuMs = SpiralTests::CpuMillisecondsOf([&] { first = service.Request(request); });
        const ShaderPackageRequestHandle duplicate = service.Request(request);
        {
            std::unique_lock lock(gateMutex);
            gate.wait_for(lock, SpiralTests::kHangGuard, [&]() { return entered; });
        }
        const ShaderPackageRequestResult pending = service.Poll(first);
        {
            std::scoped_lock lock(gateMutex);
            release = true;
        }
        gate.notify_all();
        jobs.WaitIdle();

        const ShaderPackageRequestResult published = service.Poll(first);
        const ShaderPackageRequestHandle cacheRequest = service.Request(request);
        const ShaderPackageRequestResult cacheHit = service.Poll(cacheRequest);
        const bool nonblocking = requestCpuMs < 100.0;
        const bool deduplicated = first.Id == duplicate.Id && compileCalls == 1;
        const bool atomic = pending.Status == ShaderPackageRequestStatus::Pending && !pending.Package
            && published.Status == ShaderPackageRequestStatus::Success && published.Package
            && published.Package->Succeeded();
        const bool cacheReused = cacheHit.Status == ShaderPackageRequestStatus::CacheHit
            && cacheHit.Package == published.Package;

        AsyncShaderPackageService integrityService([](const PortableShaderRequest& value)
        {
            PortableShaderPackage package = MakeSyntheticShaderPackage(value, 19);
            package.Dxil.clear();
            return package;
        }, ShaderPackageExecutionMode::DeterministicInline);
        const ShaderPackageRequestResult incompletePublication = integrityService.Poll(integrityService.Request(request));
        PortableShaderRequest spirvOnlyRequest = request;
        spirvOnlyRequest.Targets = { PortableShaderTarget::Spirv };
        const ShaderPackageRequestResult spirvOnlyPublication = integrityService.Poll(integrityService.Request(spirvOnlyRequest));
        const bool publicationCompleteness = incompletePublication.Status == ShaderPackageRequestStatus::Failure
            && incompletePublication.Diagnostic.Message.find("missing requested DXIL artifact") != std::string::npos
            && spirvOnlyPublication.Succeeded() && spirvOnlyPublication.Package
            && spirvOnlyPublication.Package->Dxil.empty() && !spirvOnlyPublication.Package->Spirv.empty();

        service.Shutdown();
        integrityService.Shutdown();
        jobs.Shutdown();
        return Expect(nonblocking, "asynchronous shader Request returns before controlled compiler completion")
            && Expect(deduplicated, "identical in-flight shader keys share one compiler job")
            && Expect(atomic, "poll exposes no partial package before one immutable successful publication")
            && Expect(cacheReused, "completed shader packages publish a structured service cache hit")
            && Expect(publicationCompleteness,
                "async publication rejects missing requested artifacts and accepts SPIR-V-only packages");
    }

    bool TestAsyncShaderFailureRetentionInlineEquivalenceAndShutdownSafety()
    {
        using namespace Engine;
        PortableShaderRequest request;
        request.SourceName = "retention-fixture.slang";
        request.Source = "float4 main() : SV_Target { return 1; }";
        request.EntryPoint = "main";
        request.Stage = RHI::ShaderStage::Pixel;
        request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };

        const auto deterministicCompiler = [](const PortableShaderRequest& value)
        {
            return MakeSyntheticShaderPackage(value, 29);
        };
        AsyncShaderPackageService inlineService(deterministicCompiler, ShaderPackageExecutionMode::DeterministicInline);
        const ShaderPackageRequestResult inlineResult = inlineService.Poll(inlineService.Request(request));
        const PortableShaderPackage direct = deterministicCompiler(request);
        const bool inlineEquivalent = inlineResult.Succeeded()
            && inlineResult.Package->Dxil == direct.Dxil && inlineResult.Package->Spirv == direct.Spirv;

        std::shared_ptr<const PortableShaderPackage> active = inlineResult.Package;
        PortableShaderRequest failingRequest = request;
        failingRequest.Source += " invalid";
        AsyncShaderPackageService failingService([](const PortableShaderRequest& value)
        {
            PortableShaderPackage failed;
            failed.Key = PortableShaderContract::CacheKey(value);
            failed.Diagnostics.push_back({ value.SourceName, value.EntryPoint, "DXIL,SPIR-V", "ControlledCompiler", "injected compile failure" });
            return failed;
        }, ShaderPackageExecutionMode::DeterministicInline);
        const ShaderPackageRequestResult failed = failingService.Poll(failingService.Request(failingRequest));
        if (failed.Succeeded())
            active = failed.Package;
        const bool retained = failed.Status == ShaderPackageRequestStatus::Failure
            && active == inlineResult.Package && active && active->Succeeded();

        JobSystem& jobs = JobSystem::Get();
        jobs.Shutdown();
        jobs.Initialize(1);
        std::mutex gateMutex;
        std::condition_variable gate;
        bool entered = false;
        bool release = false;
        AsyncShaderPackageService cancellingService([&](const PortableShaderRequest& value)
        {
            std::unique_lock lock(gateMutex);
            entered = true;
            gate.notify_all();
            gate.wait(lock, [&]() { return release; });
            return MakeSyntheticShaderPackage(value, 41);
        });
        const ShaderPackageRequestHandle cancellationHandle = cancellingService.Request(request);
        {
            std::unique_lock lock(gateMutex);
            gate.wait_for(lock, SpiralTests::kHangGuard, [&]() { return entered; });
        }
        cancellingService.Shutdown();
        const ShaderPackageRequestResult cancelledBeforeCompletion = cancellingService.Poll(cancellationHandle);
        {
            std::scoped_lock lock(gateMutex);
            release = true;
        }
        gate.notify_all();
        jobs.WaitIdle();
        const ShaderPackageRequestResult cancelledAfterCompletion = cancellingService.Poll(cancellationHandle);
        jobs.Shutdown();
        const bool shutdownSafe = cancelledBeforeCompletion.Status == ShaderPackageRequestStatus::Cancelled
            && cancelledAfterCompletion.Status == ShaderPackageRequestStatus::Cancelled
            && !cancelledAfterCompletion.Package;

        int throwingCompileCalls = 0;
        AsyncShaderPackageService throwingService([&](const PortableShaderRequest& value)
        {
            if (++throwingCompileCalls == 1)
                throw std::runtime_error("injected compiler exception");
            return MakeSyntheticShaderPackage(value, 53);
        }, ShaderPackageExecutionMode::DeterministicInline);
        const ShaderPackageRequestHandle throwingHandle = throwingService.Request(request);
        const ShaderPackageRequestResult throwingFailure = throwingService.Poll(throwingHandle);
        const ShaderPackageRequestHandle retryHandle = throwingService.Request(request);
        const ShaderPackageRequestResult retrySuccess = throwingService.Poll(retryHandle);
        const bool exceptionRetry = throwingFailure.Status == ShaderPackageRequestStatus::Failure
            && throwingFailure.Diagnostic.Message.find("injected compiler exception") != std::string::npos
            && retryHandle.Id != throwingHandle.Id && retrySuccess.Succeeded()
            && throwingCompileCalls == 2;

        return Expect(inlineEquivalent, "deterministic inline mode uses equivalent compile and publication semantics")
            && Expect(retained, "a failed refresh cannot replace the consumer's last valid package")
            && Expect(shutdownSafe, "shutdown cancels publication and ignores late worker completion safely")
            && Expect(exceptionRetry, "compiler exceptions publish terminal failure, clear in-flight state, and permit retry");
    }

    bool TestD3D12ViewportShaderReloadTickets()
    {
        Engine::D3D12ViewportShaderReloadCoordinator gate;
        const auto first = gate.Request(1);
        const auto unchanged = gate.Request(1);
        const auto newer = gate.Request(2);
        const bool staleRejected = first.IsValid() && newer.IsValid() && !unchanged.IsValid()
            && !gate.IsCurrent(first) && !gate.Publish(first, true) && gate.ActiveGeneration() == 0;
        const bool failureRetained = gate.IsCurrent(newer) && !gate.Publish(newer, false) && gate.ActiveGeneration() == 0;
        const auto recovery = gate.Request(3);
        const bool publishedOnce = recovery.IsValid() && gate.Publish(recovery, true) && gate.ActiveGeneration() == 1
            && !gate.Publish(recovery, true) && gate.ActiveGeneration() == 1;
        gate.Invalidate();
        const bool shutdownRejected = !gate.IsCurrent(newer) && !gate.Publish(newer, true) && gate.ActiveGeneration() == 1;
        const auto replacementEpoch = gate.Request(2);
        const bool replacementAccepted = replacementEpoch.IsValid() && gate.IsCurrent(replacementEpoch)
            && gate.Publish(replacementEpoch, true) && gate.ActiveGeneration() == 2;
        return Expect(staleRejected, "newer D3D12 viewport shader intent rejects an older ticket without publication")
            && Expect(failureRetained, "current D3D12 viewport shader failure preserves the active generation")
            && Expect(publishedOnce, "current D3D12 viewport shader ticket advances only through explicit publication")
            && Expect(shutdownRejected, "shutdown or device replacement invalidates outstanding D3D12 viewport shader tickets")
            && Expect(replacementAccepted, "a replacement device epoch accepts a fresh D3D12 viewport shader ticket");
    }

    Engine::RHI::TextureDescription MakeGraphTexture(std::string name, Engine::RHI::ResourceState initialState = Engine::RHI::ResourceState::Common)
    {
        Engine::RHI::TextureDescription description;
        description.DebugName = std::move(name);
        description.Extent = { 32, 32 };
        description.TextureFormat = Engine::RHI::Format::R8G8B8A8Unorm;
        description.InitialState = initialState;
        return description;
    }

    bool TestGeneratedRenderGraphHazardProperties()
    {
        constexpr std::string_view name = "Generated render-graph hazards match the reference state model";
        const Spiral::Tests::Property property = [](Spiral::Tests::ChoiceStream& choices, std::string& message)
        {
            using namespace Engine;
            using namespace Engine::RHI;
            const size_t passCount = choices.NextSize(2, 8);
            std::vector<bool> writes;
            writes.reserve(passCount);
            RenderGraph graph;
            const auto texture = graph.AddTexture(
                MakeGraphTexture("generated-hazards"), RenderGraph::ResourceLifetimeKind::Imported);
            for (size_t index = 0; index < passCount; ++index)
            {
                const bool write = choices.NextBool();
                writes.push_back(write);
                const auto pass = graph.AddPass("Generated " + std::to_string(index));
                if (write) graph.AddWrite(pass, texture, ResourceState::RenderTarget);
                else graph.AddRead(pass, texture, ResourceState::ShaderResource, ShaderStage::Pixel);
            }

            std::vector<std::pair<Engine::u32, Engine::u32>> expected;
            std::optional<Engine::u32> lastWriter;
            std::vector<Engine::u32> readers;
            for (size_t index = 0; index < writes.size(); ++index)
            {
                if (!writes[index])
                {
                    if (lastWriter) expected.emplace_back(*lastWriter, static_cast<Engine::u32>(index));
                    readers.push_back(static_cast<Engine::u32>(index));
                    continue;
                }
                if (lastWriter) expected.emplace_back(*lastWriter, static_cast<Engine::u32>(index));
                for (const Engine::u32 reader : readers)
                    expected.emplace_back(reader, static_cast<Engine::u32>(index));
                readers.clear();
                lastWriter = static_cast<Engine::u32>(index);
            }

            const RenderGraph::CompileResult compiled = graph.Compile();
            if (!compiled.Success || compiled.Passes.size() != passCount || compiled.Dependencies.size() != expected.size())
            {
                message = "compiled graph count diverged from the independent single-resource hazard model";
                return false;
            }
            for (size_t index = 0; index < expected.size(); ++index)
            {
                if (compiled.Dependencies[index].Producer.Index != expected[index].first
                    || compiled.Dependencies[index].Consumer.Index != expected[index].second
                    || compiled.Dependencies[index].Resource.Index != texture.Index)
                {
                    message = "RAW/WAR/WAW edge order diverged from the independent hazard model";
                    return false;
                }
            }
            return true;
        };
        return Expect(RunGeneratedProperty(name, property, 512),
            "generated stateful graph sequences preserve exact reference RAW/WAR/WAW dependencies");
    }

    bool TestRenderGraphOrdersHazardsAndLifetimesDeterministically()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        RenderGraph graph;
        const auto texture = graph.AddTexture(MakeGraphTexture("graph-order"));
        const auto writer = graph.AddPass("Writer");
        const auto reader = graph.AddPass("Reader");
        const auto independent = graph.AddPass("Independent");
        graph.AddWrite(writer, texture, ResourceState::RenderTarget);
        graph.AddRead(reader, texture);
        graph.AddDependency(independent, writer);

        const RenderGraph::CompileResult result = graph.Compile();
        const bool ordered = result.Success && result.Passes.size() == 3
            && result.Passes[0].Pass.Index == independent.Index
            && result.Passes[1].Pass.Index == writer.Index
            && result.Passes[2].Pass.Index == reader.Index;
        const bool hazards = result.Dependencies.size() == 2
            && result.Dependencies[0].Producer.Index == independent.Index
            && result.Dependencies[0].Consumer.Index == writer.Index
            && result.Dependencies[1].Producer.Index == writer.Index
            && result.Dependencies[1].Consumer.Index == reader.Index
            && result.Dependencies[1].Resource.Index == texture.Index;
        const bool lifetime = result.ResourceLifetimes.size() == 1
            && result.ResourceLifetimes[0].Used
            && result.ResourceLifetimes[0].FirstPass == 1
            && result.ResourceLifetimes[0].LastPass == 2;

        RenderGraph stableGraph;
        stableGraph.AddPass("First");
        stableGraph.AddPass("Second");
        stableGraph.AddPass("Third");
        const RenderGraph::CompileResult stable = stableGraph.Compile();
        const bool stableIndependentOrder = stable.Success && stable.Passes.size() == 3
            && stable.Passes[0].Pass.Index == 0 && stable.Passes[1].Pass.Index == 1 && stable.Passes[2].Pass.Index == 2;

        return Expect(ordered, "explicit ordering and RAW hazards produce deterministic topological pass order")
            && Expect(hazards, "the compiler records explicit and resource-hazard dependency edges")
            && Expect(lifetime, "resource lifetime intervals use compiled order rather than registration order")
            && Expect(stableIndependentOrder, "independent passes retain stable registration order");
    }

    bool TestRenderGraphTracksRawWarWawBarriersAndQueueTransitions()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        RenderGraph graph;
        const auto texture = graph.AddTexture(MakeGraphTexture("graph-hazards"));
        const auto upload = graph.AddPass("Upload", QueueType::Copy);
        const auto sample = graph.AddPass("Sample", QueueType::Graphics);
        const auto overwrite = graph.AddPass("Overwrite", QueueType::Graphics);
        graph.AddWrite(upload, texture, ResourceState::CopyDest);
        graph.AddRead(sample, texture, ResourceState::ShaderResource, ShaderStage::Pixel);
        graph.AddWrite(overwrite, texture, ResourceState::RenderTarget);

        const RenderGraph::CompileResult result = graph.Compile();
        const bool hazards = result.Success && result.Dependencies.size() == 3
            && result.Dependencies[0].Producer.Index == upload.Index && result.Dependencies[0].Consumer.Index == sample.Index
            && result.Dependencies[1].Producer.Index == upload.Index && result.Dependencies[1].Consumer.Index == overwrite.Index
            && result.Dependencies[2].Producer.Index == sample.Index && result.Dependencies[2].Consumer.Index == overwrite.Index;
        const bool barriers = result.Barriers.size() == 3
            && result.Barriers[0].Pass.Index == upload.Index && result.Barriers[0].Before == ResourceState::Common && result.Barriers[0].After == ResourceState::CopyDest
            && result.Barriers[1].Pass.Index == sample.Index && result.Barriers[1].Before == ResourceState::CopyDest && result.Barriers[1].After == ResourceState::ShaderResource
            && result.Barriers[2].Pass.Index == overwrite.Index && result.Barriers[2].Before == ResourceState::ShaderResource && result.Barriers[2].After == ResourceState::RenderTarget;
        const bool queueTransition = result.QueueTransitions.size() == 1
            && result.QueueTransitions[0].Producer.Index == upload.Index && result.QueueTransitions[0].Consumer.Index == sample.Index
            && result.QueueTransitions[0].SourceQueue == QueueType::Copy && result.QueueTransitions[0].DestinationQueue == QueueType::Graphics
            && result.QueueTransitions[0].Before == ResourceState::CopyDest && result.QueueTransitions[0].After == ResourceState::ShaderResource;

        RenderGraph readWriteGraph;
        const auto imported = readWriteGraph.AddTexture(MakeGraphTexture("imported"), RenderGraph::ResourceLifetimeKind::Imported);
        const auto readWrite = readWriteGraph.AddPass("ReadWrite");
        readWriteGraph.AddReadWrite(readWrite, imported, ResourceState::UnorderedAccess, ShaderStage::Compute);
        const RenderGraph::CompileResult readWriteResult = readWriteGraph.Compile();
        const bool readWriteDeclaration = readWriteResult.Success && readWriteResult.Barriers.size() == 1
            && readWriteResult.Barriers[0].After == ResourceState::UnorderedAccess;

        return Expect(hazards, "RAW, WAW, and WAR hazards become ordered dependency records")
            && Expect(barriers, "state barriers are derived deterministically from ordered uses")
            && Expect(queueTransition, "cross-queue ordered uses produce an ownership and synchronization record")
            && Expect(readWriteDeclaration, "read-write declarations preserve explicit unordered-access and stage intent");
    }

    bool TestRenderGraphRejectsInvalidDeclarationsAndCycles()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        RenderGraph readBeforeWrite;
        const auto transient = readBeforeWrite.AddTexture(MakeGraphTexture("transient"));
        const auto reader = readBeforeWrite.AddPass("Reader");
        readBeforeWrite.AddRead(reader, transient);
        const RenderGraph::CompileResult unresolved = readBeforeWrite.Compile();

        RenderGraph invalidUse;
        const auto pass = invalidUse.AddPass("Invalid");
        invalidUse.AddRead(pass, { 77 });
        const RenderGraph::CompileResult invalidHandle = invalidUse.Compile();

        RenderGraph duplicateUse;
        const auto duplicateTexture = duplicateUse.AddTexture(MakeGraphTexture("duplicate"), RenderGraph::ResourceLifetimeKind::Imported);
        const auto duplicatePass = duplicateUse.AddPass("Duplicate");
        duplicateUse.AddRead(duplicatePass, duplicateTexture);
        duplicateUse.AddWrite(duplicatePass, duplicateTexture, ResourceState::RenderTarget);
        const RenderGraph::CompileResult duplicate = duplicateUse.Compile();

        RenderGraph cycleGraph;
        const auto first = cycleGraph.AddPass("First");
        const auto second = cycleGraph.AddPass("Second");
        cycleGraph.AddDependency(first, second);
        cycleGraph.AddDependency(second, first);
        const RenderGraph::CompileResult cycle = cycleGraph.Compile();

        return Expect(!unresolved.Success && unresolved.Error.find("before any write") != std::string::npos, "transient reads without a producer are rejected")
            && Expect(!invalidHandle.Success && invalidHandle.Error.find("invalid resource") != std::string::npos, "invalid resource handles are rejected")
            && Expect(!duplicate.Success && duplicate.Error.find("same resource") != std::string::npos, "ambiguous duplicate declarations are rejected")
            && Expect(!cycle.Success && cycle.Error.find("cycle") != std::string::npos, "explicit dependency cycles are rejected");
    }

    bool TestRhiBufferTransitionContract()
    {
        using namespace Engine::RHI;
        const BufferUsage copyBuffer = static_cast<BufferUsage>(
            static_cast<Engine::u32>(BufferUsage::CopySource) | static_cast<Engine::u32>(BufferUsage::CopyDest));
        const BufferUsage readOnlyBuffer = static_cast<BufferUsage>(
            static_cast<Engine::u32>(BufferUsage::Vertex) | static_cast<Engine::u32>(BufferUsage::Constant));

        return Expect(IsBufferStateCompatible(copyBuffer, BufferCpuAccess::None, ResourceState::CopyDest), "copy destination buffers accept CopyDest")
            && Expect(IsBufferStateCompatible(copyBuffer, BufferCpuAccess::None, ResourceState::CopySource), "copy source buffers accept CopySource")
            && Expect(!IsBufferStateCompatible(copyBuffer, BufferCpuAccess::None, ResourceState::ShaderResource), "copy-only buffers reject read-only shader state")
            && Expect(IsBufferStateCompatible(readOnlyBuffer, BufferCpuAccess::None, ResourceState::ShaderResource), "vertex and constant buffers accept portable read-only state")
            && Expect(!IsBufferStateCompatible(readOnlyBuffer, BufferCpuAccess::None, ResourceState::UnorderedAccess), "read-only buffers reject UAV state")
            && Expect(!IsBufferStateCompatible(BufferUsage::Storage, BufferCpuAccess::Write, ResourceState::UnorderedAccess), "CPU-visible buffers reject transitions")
            && Expect(!IsBufferStateCompatible(BufferUsage::Storage, BufferCpuAccess::None, ResourceState::RenderTarget), "buffer-incompatible texture state is rejected")
            && Expect(!IsBufferStateCompatible(BufferUsage::Storage, BufferCpuAccess::None, ResourceState::Unknown), "unknown state is rejected");
    }

    bool TestRhiCompletionTokenContract()
    {
        using namespace Engine::RHI;
        const CompletionToken invalid {};
        const CompletionToken missingDevice { 0, 1 };
        const CompletionToken missingSubmission { 1, 0 };
        const CompletionToken issued { 7, 11 };
        return Expect(!invalid.IsValid(), "zero completion token is invalid")
            && Expect(!missingDevice.IsValid(), "completion token requires a device identity")
            && Expect(!missingSubmission.IsValid(), "completion token requires an issued submission identity")
            && Expect(issued.IsValid(), "completion token preserves opaque nonzero device and submission identities");
    }

    bool TestVulkanCompletionGarbageCollectionTransition()
    {
        using namespace Engine::RHI;

        return Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Invalid, CompletionStatus::Invalid),
                   "invalid Vulkan completion observations do not request native garbage collection")
            && Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Incomplete, CompletionStatus::Incomplete),
                "incomplete Vulkan completion observations do not request native garbage collection")
            && Expect(ShouldCollectVulkanNativeGarbage(CompletionStatus::Incomplete, CompletionStatus::Complete),
                "the first completed Vulkan submission requests native garbage collection")
            && Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Complete, CompletionStatus::Complete),
                "a cached completed Vulkan submission does not request native garbage collection twice")
            && Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Complete, CompletionStatus::Failed),
                "a terminal Vulkan submission cannot request native garbage collection on a different cached terminal status")
            && Expect(ShouldCollectVulkanNativeGarbage(CompletionStatus::Incomplete, CompletionStatus::Failed),
                "the first failed Vulkan completion after timestamp finalization requests native garbage collection")
            && Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Failed, CompletionStatus::Failed),
                "a cached failed Vulkan submission does not request native garbage collection twice")
            && Expect(!ShouldCollectVulkanNativeGarbage(CompletionStatus::Invalid, CompletionStatus::Complete),
                "an invalid Vulkan completion record cannot request native garbage collection")
            && Expect(ShouldCollectVulkanNativeGarbage(CompletionStatus::Incomplete, CompletionStatus::Complete),
                "each independently terminal Vulkan submission receives one collection request");
    }

    bool TestVulkanCompletionHistoryCompactionContract()
    {
        using namespace Engine::RHI;

        // Fast deterministic contract (no native backend): an independent status
        // table forces later terminal observations around an incomplete prefix hole.
        // The oracle is the explicit eight-result sequence below, not the history's
        // storage representation. This targets accidental out-of-order erasure,
        // loss of Failed identity, and growth by one successful node per submission.
        constexpr Engine::u64 deviceId = 71;
        std::unordered_map<Engine::u64, CompletionStatus> live;
        for (Engine::u64 submissionId = 1; submissionId <= 8; ++submissionId)
            live.emplace(submissionId, CompletionStatus::Incomplete);
        VulkanCompletionHistory history;
        const bool liveIdentityPreserved = history.IsIssued({ deviceId, 8 }, deviceId, live.contains(8));
        const auto compact = [&]()
        {
            return history.CompactTerminalPrefix(
                [&live](Engine::u64 submissionId)
                {
                    const auto found = live.find(submissionId);
                    return found == live.end() ? CompletionStatus::Invalid : found->second;
                },
                [&live](Engine::u64 submissionId) { live.erase(submissionId); });
        };

        live[4] = CompletionStatus::Complete;
        live[3] = CompletionStatus::Failed;
        live[2] = CompletionStatus::Complete;
        const bool outOfOrderBlocked = compact() == 0
            && history.Snapshot(8, live.size(), 5).Compacted == 0 && live.size() == 8;

        live[1] = CompletionStatus::Complete;
        const bool firstPrefixCompacted = compact() == 4 && live.size() == 4;
        constexpr CompletionStatus expectedPrefix[] = {
            CompletionStatus::Complete, CompletionStatus::Complete,
            CompletionStatus::Failed, CompletionStatus::Complete
        };
        bool exactFirstPrefix = true;
        for (Engine::u64 submissionId = 1; submissionId <= 4; ++submissionId)
            exactFirstPrefix = exactFirstPrefix
                && history.QueryCompacted(submissionId) == expectedPrefix[submissionId - 1];

        live[8] = CompletionStatus::Failed;
        live[6] = CompletionStatus::Complete;
        const bool secondHoleBlocked = compact() == 0 && live.size() == 4;
        live[5] = CompletionStatus::Failed;
        const bool secondPrefixCompacted = compact() == 2 && live.size() == 2;
        live[7] = CompletionStatus::Complete;
        const bool finalPrefixCompacted = compact() == 2 && live.empty();
        const VulkanCompletionHistorySnapshot final = history.Snapshot(8, live.size(), 0);

        const bool issuedIdentityPreserved = liveIdentityPreserved
            && history.IsIssued({ deviceId, 1 }, deviceId, false)
            && history.IsIssued({ deviceId, 8 }, deviceId, false)
            && !history.IsIssued({ deviceId, 9 }, deviceId, false)
            && !history.IsIssued({ deviceId + 1, 1 }, deviceId, false);
        const bool exactFinalResults = history.QueryCompacted(5) == CompletionStatus::Failed
            && history.QueryCompacted(6) == CompletionStatus::Complete
            && history.QueryCompacted(7) == CompletionStatus::Complete
            && history.QueryCompacted(8) == CompletionStatus::Failed;

        return Expect(outOfOrderBlocked && secondHoleBlocked,
                   "Vulkan completion history does not compact across an incomplete prefix hole")
            && Expect(firstPrefixCompacted && secondPrefixCompacted && finalPrefixCompacted,
                "Vulkan completion history compacts each newly contiguous terminal prefix")
            && Expect(exactFirstPrefix && exactFinalResults && issuedIdentityPreserved,
                "compacted Vulkan tokens preserve exact device-lifetime Complete and Failed results")
            && Expect(final.Issued == 8 && final.Compacted == 8 && final.Live == 0
                    && final.Failed == 3 && final.Incomplete == 0,
                "successful Vulkan terminal history is scalar while failure holes remain explicit and live history is bounded");
    }

    class QueryLifecycleTestCommandList final : public Engine::RHI::CommandList
    {
    public:
        explicit QueryLifecycleTestCommandList(Engine::u64 ownerDeviceId) : m_OwnerDeviceId(ownerDeviceId) {}

        Engine::RHI::QueueType GetQueueType() const override { return Engine::RHI::QueueType::Graphics; }
        bool Begin() override { if (m_Recording) return false; m_Recording = true; m_Closed = false; m_Failed = false; m_Pool = nullptr; m_RecordingQuery.reset(); return true; }
        bool End() override { if (!m_Recording || m_Failed) return false; m_Recording = false; m_Closed = true; return true; }
        void BeginDebugMarker(std::string_view) override {}
        void EndDebugMarker() override {}
        bool BindViewportOutputs(Engine::RHI::Texture&, Engine::RHI::Texture*) override { return false; }
        bool ClearViewportOutputs(const Engine::RHI::ViewportClear&) override { return false; }
        bool TransitionTexture(Engine::RHI::Texture&, Engine::RHI::ResourceState) override { return false; }
        bool TransitionBuffer(Engine::RHI::Buffer&, Engine::RHI::ResourceState) override { return false; }
        void SetGraphicsPipeline(Engine::RHI::Pipeline&) override {}
        void SetGraphicsConstantBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetViewport(const Engine::RHI::Viewport&) override {}
        void SetScissorRect(const Engine::RHI::ScissorRect&) override {}
        void SetVertexBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetIndexBuffer(Engine::RHI::Buffer&, Engine::RHI::IndexFormat) override {}
        bool CopyBuffer(Engine::RHI::Buffer&, Engine::u64, Engine::RHI::Buffer&, Engine::u64, Engine::u64) override { return false; }
        void DrawIndexed(Engine::u32, Engine::u32, Engine::u32, int, Engine::u32) override {}

        bool ResetQueryPool(Engine::RHI::QueryPool& queryPool, Engine::u32 firstQuery, Engine::u32 queryCount) override
        {
            return Record(queryPool, [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Reset(firstQuery, queryCount); });
        }
        bool WriteTimestamp(Engine::RHI::QueryPool& queryPool, Engine::u32 queryIndex) override
        {
            return Record(queryPool, [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Write(queryIndex); });
        }
        bool ResolveQueryPool(Engine::RHI::QueryPool& queryPool, Engine::u32 firstQuery, Engine::u32 queryCount) override
        {
            return Record(queryPool, [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Resolve(firstQuery, queryCount); });
        }

        bool Publish(const Engine::RHI::CompletionToken& token)
        {
            if (!m_Closed || !m_Pool || !m_RecordingQuery || !m_Pool->Publish(*m_RecordingQuery, token)) return false;
            m_Closed = false;
            m_RecordingQuery.reset();
            return true;
        }

    private:
        template <typename Operation>
        bool Record(Engine::RHI::QueryPool& queryPool, Operation&& operation)
        {
            auto* pool = dynamic_cast<Engine::RHI::TimestampQueryPool*>(&queryPool);
            if (!m_Recording || m_Failed || !pool || pool->GetOwnerDeviceId() != m_OwnerDeviceId
                || (m_Pool && m_Pool != pool))
            {
                m_Failed = true;
                return false;
            }
            if (!m_Pool)
            {
                m_Pool = pool;
                m_RecordingQuery.emplace(pool->BeginRecording());
            }
            if (!operation(*m_RecordingQuery))
            {
                m_Failed = true;
                return false;
            }
            return true;
        }

        Engine::u64 m_OwnerDeviceId = 0;
        bool m_Recording = false;
        bool m_Closed = false;
        bool m_Failed = false;
        Engine::RHI::TimestampQueryPool* m_Pool = nullptr;
        std::optional<Engine::RHI::TimestampQueryRecording> m_RecordingQuery;
    };

    class QueryLifecycleTestDevice final : public Engine::RHI::Device
    {
    public:
        explicit QueryLifecycleTestDevice(Engine::u64 ownerDeviceId) : m_OwnerDeviceId(ownerDeviceId) {}

        const Engine::RHI::DeviceDescription& GetDescription() const override { return m_Description; }
        const Engine::RHI::DeviceCapabilities& GetCapabilities() const override { return m_Capabilities; }
        Engine::Scope<Engine::RHI::Buffer> CreateBuffer(const Engine::RHI::BufferDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Texture> CreateTexture(const Engine::RHI::TextureDescription&) override { return nullptr; }
        bool OwnsResource(const Engine::RHI::Buffer*) const override { return false; }
        bool OwnsResource(const Engine::RHI::Texture*) const override { return false; }
        bool QueryResourceState(const Engine::RHI::Buffer*, Engine::RHI::ResourceState&) const override { return false; }
        bool QueryResourceState(const Engine::RHI::Texture*, Engine::RHI::ResourceState&) const override { return false; }
        Engine::Scope<Engine::RHI::Shader> CreateShader(const Engine::RHI::ShaderDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Pipeline> CreatePipeline(const Engine::RHI::PipelineDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::QueryPool> CreateQueryPool(const Engine::RHI::QueryPoolDescription& description) override
        {
            return Engine::RHI::TimestampQueryPool::Create(m_OwnerDeviceId, description);
        }
        bool OwnsQueryPool(const Engine::RHI::QueryPool* queryPool) const override
        {
            const auto* timestampPool = dynamic_cast<const Engine::RHI::TimestampQueryPool*>(queryPool);
            return timestampPool && timestampPool->GetOwnerDeviceId() == m_OwnerDeviceId;
        }
        Engine::Scope<Engine::RHI::CommandList> CreateCommandList(Engine::RHI::QueueType, std::string_view) override
        {
            return Engine::CreateScope<QueryLifecycleTestCommandList>(m_OwnerDeviceId);
        }
        bool UploadBuffer(Engine::RHI::Buffer&, const void*, Engine::u64, Engine::u64) override { return false; }
        bool ReadbackTexture(Engine::RHI::Texture&, Engine::RHI::TextureReadback&) override { return false; }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList& commandList) override
        {
            auto* list = dynamic_cast<QueryLifecycleTestCommandList*>(&commandList);
            if (!list || m_FailNextSubmission) { m_FailNextSubmission = false; return {}; }
            const Engine::RHI::CompletionToken token { m_OwnerDeviceId, m_NextSubmissionId };
            if (!list->Publish(token)) return {};
            ++m_NextSubmissionId;
            ++AcceptedSubmissionCount;
            return token;
        }
        Engine::RHI::CompletionStatus QueryCompletion(const Engine::RHI::CompletionToken& token) override
        {
            return token.DeviceId == m_OwnerDeviceId && token.SubmissionId < m_NextSubmissionId ? Engine::RHI::CompletionStatus::Incomplete : Engine::RHI::CompletionStatus::Invalid;
        }
        bool WaitForCompletion(const Engine::RHI::CompletionToken&, Engine::u32) override { ++WaitCount; return false; }
        bool SubmitAndWait(Engine::RHI::CommandList&) override { return false; }
        void WaitIdle() override { ++WaitCount; }

        bool Complete(Engine::RHI::TimestampQueryPool& pool, const Engine::RHI::CompletionToken& token,
            Engine::RHI::CompletionStatus status, const std::vector<Engine::u64>& values = {})
        {
            return pool.Complete(token, status, values);
        }

        void FailNextSubmission() { m_FailNextSubmission = true; }
        int AcceptedSubmissionCount = 0;
        int WaitCount = 0;

    private:
        Engine::u64 m_OwnerDeviceId = 0;
        Engine::u64 m_NextSubmissionId = 1;
        bool m_FailNextSubmission = false;
        Engine::RHI::DeviceDescription m_Description;
        Engine::RHI::DeviceCapabilities m_Capabilities;
    };

    bool TestTimestampQueryPoolLifecycleContract()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        QueryLifecycleTestDevice owner(9101);
        QueryLifecycleTestDevice foreign(9102);
        QueryPoolDescription description;
        description.DebugName = "timestamp-lifecycle";
        description.Type = QueryType::Timestamp;
        description.Count = 2;

        QueryPoolDescription zero = description;
        zero.Count = 0;
        QueryPoolDescription wrongType = description;
        wrongType.Type = QueryType::Occlusion;
        QueryPoolDescription oversized = description;
        oversized.Count = TimestampQueryPool::kMaximumQueryCount + 1;
        const bool creationValidation = !owner.CreateQueryPool(zero) && !owner.CreateQueryPool(wrongType)
            && !owner.CreateQueryPool(oversized);

        Scope<QueryPool> poolBase = owner.CreateQueryPool(description);
        auto* pool = dynamic_cast<TimestampQueryPool*>(poolBase.get());
        const bool initiallyUnavailable = pool && pool->ReadResult(0).Status == QueryResultStatus::Unavailable;
        const auto invalid = [&](std::string_view name, const std::function<bool(QueryLifecycleTestCommandList&)>& operation)
        {
            Scope<CommandList> base = owner.CreateCommandList(QueueType::Graphics, name);
            auto* list = dynamic_cast<QueryLifecycleTestCommandList*>(base.get());
            return list && list->Begin() && !operation(*list) && !list->End() && !owner.Submit(*list).IsValid();
        };
        const bool invalidOrder = pool && owner.OwnsQueryPool(pool) && !foreign.OwnsQueryPool(pool)
            && [&]
            {
                Scope<CommandList> base = foreign.CreateCommandList(QueueType::Graphics, "timestamp-foreign");
                auto* list = dynamic_cast<QueryLifecycleTestCommandList*>(base.get());
                return list && list->Begin() && !list->ResetQueryPool(*pool, 0, 1) && !list->End() && !foreign.Submit(*list).IsValid();
            }()
            && invalid("timestamp-range", [&](QueryLifecycleTestCommandList& list) { return list.ResetQueryPool(*pool, 2, 1); })
            && invalid("timestamp-duplicate-write", [&](QueryLifecycleTestCommandList& list)
                { return list.ResetQueryPool(*pool, 0, 2) && list.WriteTimestamp(*pool, 0) && list.WriteTimestamp(*pool, 0); })
            && invalid("timestamp-resolve-before-write", [&](QueryLifecycleTestCommandList& list)
                { return list.ResetQueryPool(*pool, 0, 2) && list.WriteTimestamp(*pool, 0) && list.ResolveQueryPool(*pool, 0, 2); })
            && invalid("timestamp-duplicate-resolve", [&](QueryLifecycleTestCommandList& list)
                { return list.ResetQueryPool(*pool, 0, 2) && list.WriteTimestamp(*pool, 0) && list.WriteTimestamp(*pool, 1)
                    && list.ResolveQueryPool(*pool, 0, 2) && list.ResolveQueryPool(*pool, 0, 2); })
            && pool->GetGeneration() == 0 && owner.AcceptedSubmissionCount == 0;

        TimestampQueryRecording poisoned = pool->BeginRecording();
        const bool failedRecordRollback = pool && !poisoned.Write(0) && !poisoned.IsValid()
            && !poisoned.Reset(0, 2) && !pool->Publish(poisoned, { 9101, 99 }) && pool->GetGeneration() == 0;

        Scope<CommandList> submitBase = owner.CreateCommandList(QueueType::Graphics, "timestamp-submit");
        auto* submit = dynamic_cast<QueryLifecycleTestCommandList*>(submitBase.get());
        const bool closedForSubmit = submit && submit->Begin() && submit->ResetQueryPool(*pool, 0, 2)
            && submit->WriteTimestamp(*pool, 0) && submit->WriteTimestamp(*pool, 1)
            && submit->ResolveQueryPool(*pool, 0, 2) && submit->End();
        owner.FailNextSubmission();
        const bool rejectedSubmission = closedForSubmit && !owner.Submit(*submit).IsValid() && pool->GetGeneration() == 0
            && owner.AcceptedSubmissionCount == 0;
        const CompletionToken first = rejectedSubmission ? owner.Submit(*submit) : CompletionToken {};
        const QueryResult pending = first.IsValid() ? pool->ReadResult(0, 1) : QueryResult {};
        const QueryResult stale = first.IsValid() ? pool->ReadResult(0, 0) : QueryResult {};

        Scope<CommandList> reuseBase = owner.CreateCommandList(QueueType::Graphics, "timestamp-pending-reuse");
        auto* reuse = dynamic_cast<QueryLifecycleTestCommandList*>(reuseBase.get());
        const bool reuseBlocked = first.IsValid() && reuse && reuse->Begin() && !reuse->ResetQueryPool(*pool, 0, 2)
            && !reuse->End() && !owner.Submit(*reuse).IsValid() && pool->GetGeneration() == 1;
        const bool completed = reuseBlocked && !owner.Complete(*pool, first, CompletionStatus::Incomplete)
            && !owner.Complete(*pool, first, CompletionStatus::Complete, { 1 })
            && owner.Complete(*pool, first, CompletionStatus::Complete, { 41, 42 });
        const QueryResult ready = completed ? pool->ReadResult(1, 1) : QueryResult {};

        TimestampQueryRecording duplicateToken = pool->BeginRecording();
        const bool duplicateTokenRejected = completed && duplicateToken.Reset(0, 2) && duplicateToken.Write(0)
            && duplicateToken.Write(1) && duplicateToken.Resolve(0, 2) && !pool->Publish(duplicateToken, first)
            && pool->GetGeneration() == 1;

        Scope<QueryPool> sharedTokenBase = owner.CreateQueryPool(description);
        auto* sharedTokenPool = dynamic_cast<TimestampQueryPool*>(sharedTokenBase.get());
        TimestampQueryRecording sharedToken = sharedTokenPool ? sharedTokenPool->BeginRecording() : pool->BeginRecording();
        const bool tokenMayCrossPools = sharedTokenPool && sharedToken.Reset(0, 2) && sharedToken.Write(0)
            && sharedToken.Write(1) && sharedToken.Resolve(0, 2) && sharedTokenPool->Publish(sharedToken, first)
            && sharedTokenPool->Complete(first, CompletionStatus::Complete, { 7, 8 });

        CompletionToken latest = first;
        bool boundedHistory = duplicateTokenRejected && tokenMayCrossPools;
        for (u64 iteration = 0; boundedHistory && iteration < TimestampQueryPool::kMaximumRetainedGenerations + 1; ++iteration)
        {
            Scope<CommandList> generationBase = owner.CreateCommandList(QueueType::Graphics, "timestamp-history");
            auto* generation = dynamic_cast<QueryLifecycleTestCommandList*>(generationBase.get());
            boundedHistory = generation && generation->Begin() && generation->ResetQueryPool(*pool, 0, 2)
                && generation->WriteTimestamp(*pool, 0) && generation->WriteTimestamp(*pool, 1)
                && generation->ResolveQueryPool(*pool, 0, 2) && generation->End();
            latest = boundedHistory ? owner.Submit(*generation) : CompletionToken {};
            boundedHistory = latest.IsValid() && owner.Complete(*pool, latest, CompletionStatus::Complete,
                { iteration + 100, iteration + 200 });
        }
        const bool historyRetained = boundedHistory && pool->GetRetainedGenerationCount() == TimestampQueryPool::kMaximumRetainedGenerations
            && pool->ReadResult(0, 1).Status == QueryResultStatus::Unavailable
            && pool->ReadResult(0, pool->GetGeneration()).Status == QueryResultStatus::Ready;

        Scope<QueryPool> disjointBase = owner.CreateQueryPool(description);
        auto* disjointPool = dynamic_cast<TimestampQueryPool*>(disjointBase.get());
        Scope<CommandList> disjointListBase = owner.CreateCommandList(QueueType::Graphics, "timestamp-disjoint");
        auto* disjointList = dynamic_cast<QueryLifecycleTestCommandList*>(disjointListBase.get());
        const bool disjoint = disjointPool && disjointList && disjointList->Begin() && disjointList->ResetQueryPool(*disjointPool, 0, 2)
            && disjointList->WriteTimestamp(*disjointPool, 0) && disjointList->WriteTimestamp(*disjointPool, 1)
            && disjointList->ResolveQueryPool(*disjointPool, 0, 2) && disjointList->End();
        const CompletionToken failed = disjoint ? owner.Submit(*disjointList) : CompletionToken {};
        const bool disjointPublished = failed.IsValid() && owner.Complete(*disjointPool, failed, CompletionStatus::Failed)
            && disjointPool->ReadResult(0, 1).Status == QueryResultStatus::Disjoint && owner.WaitCount == 0;

        return Expect(creationValidation && initiallyUnavailable, "timestamp query creation rejects invalid type and bounded-count descriptions")
            && Expect(invalidOrder && failedRecordRollback, "query commands reject cross-device, range, duplicate, unresolved, and poisoned-record ordering without publication")
            && Expect(rejectedSubmission && first.IsValid() && pending.Status == QueryResultStatus::Pending && stale.Status == QueryResultStatus::Unavailable,
                "failed submission rolls back recording while an accepted generation publishes only pending nonblocking results")
            && Expect(reuseBlocked && completed && duplicateTokenRejected && tokenMayCrossPools && ready.Status == QueryResultStatus::Ready && ready.Value == 42,
                "query reuse waits for completion without a CPU wait and token reuse is rejected only within one pool")
            && Expect(historyRetained && disjointPublished, "query history is bounded and failed completion publishes disjoint results truthfully");
    }

    struct FakeNativeQueryState
    {
        explicit FakeNativeQueryState(int& destructionCount) : DestructionCount(&destructionCount) {}
        ~FakeNativeQueryState() { ++*DestructionCount; }
        int* DestructionCount = nullptr;
    };

    bool TestTimestampQueryTransactionRetirementContract()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        constexpr u64 deviceId = 9201;
        QueryPoolDescription description { "timestamp-transaction", QueryType::Timestamp, 1 };
        TimestampQueryRetirementQueue retirements(deviceId);
        int callbackCount = 0;
        int destructionCount = 0;

        Scope<TimestampQueryPool> pool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState invalidState = std::make_shared<FakeNativeQueryState>(destructionCount);
        TimestampQueryRetirementQueue foreignRetirements(deviceId + 1);
        const bool crossDeviceRejected = pool && !TimestampQueryTransaction::Begin(*pool, foreignRetirements, invalidState).has_value();
        bool invalidCallbackWasCalled = false;
        {
            auto transaction = pool ? TimestampQueryTransaction::Begin(*pool, retirements, invalidState) : std::nullopt;
            invalidCallbackWasCalled = transaction && transaction->Reset(1, 1, [&] { ++callbackCount; return true; });
        }
        const bool validationBeforeCallback = crossDeviceRejected && pool && !invalidCallbackWasCalled && callbackCount == 0
            && pool->GetGeneration() == 0 && retirements.GetPendingRetirementCount() == 0;

        NativeQueryState rollbackState = std::make_shared<FakeNativeQueryState>(destructionCount);
        bool nativeFailurePublished = false;
        {
            auto transaction = pool ? TimestampQueryTransaction::Begin(*pool, retirements, rollbackState) : std::nullopt;
            nativeFailurePublished = transaction && transaction->Reset(0, 1, [] { return false; })
                && transaction->Write(0, [] { return true; }) && transaction->Resolve(0, 1, [] { return true; })
                && transaction->Publish({ deviceId, 1 });
        }
        const bool rollback = pool && !nativeFailurePublished && pool->GetGeneration() == 0 && retirements.GetPendingRetirementCount() == 0;

        NativeQueryState failedSubmissionState = std::make_shared<FakeNativeQueryState>(destructionCount);
        bool fullyRecordedBeforeFailedSubmission = false;
        {
            auto transaction = pool ? TimestampQueryTransaction::Begin(*pool, retirements, failedSubmissionState) : std::nullopt;
            fullyRecordedBeforeFailedSubmission = transaction && transaction->Reset(0, 1, [] { return true; })
                && transaction->Write(0, [] { return true; }) && transaction->Resolve(0, 1, [] { return true; });
        }
        const bool failedSubmissionRollback = fullyRecordedBeforeFailedSubmission && pool && pool->GetGeneration() == 0
            && !retirements.IsRetained(failedSubmissionState) && retirements.GetPendingRetirementCount() == 0
            && TimestampQueryTransaction::Begin(*pool, retirements, failedSubmissionState).has_value();

        NativeQueryState nativeState = std::make_shared<FakeNativeQueryState>(destructionCount);
        const CompletionToken accepted { deviceId, 7 };
        bool acceptedPublication = false;
        {
            auto transaction = pool ? TimestampQueryTransaction::Begin(*pool, retirements, nativeState) : std::nullopt;
            acceptedPublication = transaction && transaction->Reset(0, 1, [&] { ++callbackCount; return true; })
                && transaction->Write(0, [&] { ++callbackCount; return true; })
                && transaction->Resolve(0, 1, [&] { ++callbackCount; return true; })
                && transaction->PrepareForSubmit() && !transaction->Publish({}) && transaction->Publish(accepted);
        }
        const bool exactTokenPublication = acceptedPublication && pool && pool->GetGeneration() == 1
            && pool->ReadResult(0, 1).Status == QueryResultStatus::Pending && retirements.IsRetained(nativeState);
        const bool completionGatedReuse = exactTokenPublication
            && !TimestampQueryTransaction::Begin(*pool, retirements, nativeState).has_value()
            && !pool->Complete({ deviceId, 8 }, CompletionStatus::Complete, { 1 })
            && pool->Complete(accepted, CompletionStatus::Complete, { 99 })
            && !retirements.Retire({ deviceId, 8 }, CompletionStatus::Complete)
            && !retirements.Retire(accepted, CompletionStatus::Incomplete)
            && !TimestampQueryTransaction::Begin(*pool, retirements, nativeState).has_value()
            && retirements.Retire(accepted, CompletionStatus::Complete)
            && TimestampQueryTransaction::Begin(*pool, retirements, nativeState).has_value();

        Scope<TimestampQueryPool> destructionPool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState destructionState = std::make_shared<FakeNativeQueryState>(destructionCount);
        std::weak_ptr<void> weakDestructionState = destructionState;
        const CompletionToken destructionToken { deviceId, 9 };
        bool destructionPublished = false;
        {
            auto transaction = destructionPool ? TimestampQueryTransaction::Begin(*destructionPool, retirements, destructionState) : std::nullopt;
            destructionPublished = transaction && transaction->Reset(0, 1, [] { return true; })
                && transaction->Write(0, [] { return true; }) && transaction->Resolve(0, 1, [] { return true; })
                && transaction->PrepareForSubmit() && transaction->Publish(destructionToken);
        }
        destructionPool.reset();
        NativeQueryState destructionCompletionState = destructionState;
        destructionState.reset();
        const bool destructionRetained = destructionPublished && !weakDestructionState.expired()
            && retirements.GetPendingRetirementCount() == 1
            && retirements.Complete(destructionCompletionState, destructionToken, CompletionStatus::Failed)
            && retirements.Retire(destructionToken, CompletionStatus::Failed);
        destructionCompletionState.reset();
        const bool publicWrapperDestruction = destructionRetained && weakDestructionState.expired();
        nativeState.reset();
        invalidState.reset();
        rollbackState.reset();
        failedSubmissionState.reset();

        std::vector<Scope<TimestampQueryPool>> pools;
        std::vector<NativeQueryState> states;
        bool boundedRetirement = publicWrapperDestruction;
        for (u64 index = 0; boundedRetirement && index < TimestampQueryRetirementQueue::kMaximumPendingRetirements; ++index)
        {
            pools.push_back(TimestampQueryPool::Create(deviceId, description));
            states.push_back(std::make_shared<FakeNativeQueryState>(destructionCount));
            auto transaction = pools.back() ? TimestampQueryTransaction::Begin(*pools.back(), retirements, states.back()) : std::nullopt;
            const CompletionToken token { deviceId, 100 + index };
            boundedRetirement = transaction && transaction->Reset(0, 1, [] { return true; })
                && transaction->Write(0, [] { return true; }) && transaction->Resolve(0, 1, [] { return true; })
                && transaction->PrepareForSubmit() && transaction->Publish(token);
        }
        Scope<TimestampQueryPool> overflowPool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState overflowState = std::make_shared<FakeNativeQueryState>(destructionCount);
        const bool boundedCapacity = boundedRetirement && retirements.GetPendingRetirementCount() == TimestampQueryRetirementQueue::kMaximumPendingRetirements
            && overflowPool && !TimestampQueryTransaction::Begin(*overflowPool, retirements, overflowState).has_value();
        for (u64 index = 0; boundedRetirement && index < TimestampQueryRetirementQueue::kMaximumPendingRetirements; ++index)
        {
            const CompletionToken token { deviceId, 100 + index };
            boundedRetirement = retirements.Complete(states[index], token, CompletionStatus::Complete, { 300 + index })
                && retirements.Retire(token, CompletionStatus::Complete);
        }
        states.clear();
        const bool boundedRelease = boundedCapacity && boundedRetirement && retirements.GetPendingRetirementCount() == 0;

        Scope<TimestampQueryPool> preSubmitPool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState preSubmitState = std::make_shared<FakeNativeQueryState>(destructionCount);
        std::weak_ptr<void> weakPreSubmitState = preSubmitState;
        auto preSubmitTransaction = preSubmitPool ? TimestampQueryTransaction::Begin(*preSubmitPool, retirements, preSubmitState) : std::nullopt;
        const bool recordedBeforeWrapperDestruction = preSubmitTransaction && preSubmitTransaction->Reset(0, 1, [] { return true; })
            && preSubmitTransaction->Write(0, [] { return true; }) && preSubmitTransaction->Resolve(0, 1, [] { return true; });
        preSubmitPool.reset();
        const CompletionToken preSubmitToken { deviceId, 200 };
        const bool preSubmitPublishedAfterWrapperDestruction = recordedBeforeWrapperDestruction && preSubmitTransaction
            && preSubmitTransaction->PrepareForSubmit() && !preSubmitTransaction->Write(0, [] { return true; })
            && !preSubmitTransaction->Publish({}) && !preSubmitTransaction->Publish({ deviceId + 1, 200 })
            && preSubmitTransaction->Publish(preSubmitToken) && !weakPreSubmitState.expired();
        NativeQueryState preSubmitCompletionState = preSubmitState;
        preSubmitState.reset();
        const bool preSubmitOwnershipAndFreeze = preSubmitPublishedAfterWrapperDestruction
            && retirements.Complete(preSubmitCompletionState, preSubmitToken, CompletionStatus::Complete, { 123 })
            && retirements.Retire(preSubmitToken, CompletionStatus::Complete);
        preSubmitCompletionState.reset();
        const bool preSubmitReleased = preSubmitOwnershipAndFreeze && weakPreSubmitState.expired();
        preSubmitTransaction.reset();

        Scope<TimestampQueryPool> incompletePool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState incompleteState = std::make_shared<FakeNativeQueryState>(destructionCount);
        bool simulatedNativeSubmitCalled = false;
        {
            auto incomplete = incompletePool ? TimestampQueryTransaction::Begin(*incompletePool, retirements, incompleteState) : std::nullopt;
            const bool incompleteRecorded = incomplete && incomplete->Reset(0, 1, [] { return true; });
            const bool incompletePrepared = incompleteRecorded && incomplete->PrepareForSubmit();
            if (incompletePrepared) simulatedNativeSubmitCalled = true;
        }
        const bool incompleteBeforeSubmit = !simulatedNativeSubmitCalled && retirements.GetPendingRetirementCount() == 0;

        Scope<TimestampQueryPool> firstDuplicatePool = TimestampQueryPool::Create(deviceId, description);
        Scope<TimestampQueryPool> secondDuplicatePool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState firstDuplicateState = std::make_shared<FakeNativeQueryState>(destructionCount);
        NativeQueryState secondDuplicateState = std::make_shared<FakeNativeQueryState>(destructionCount);
        const CompletionToken duplicateToken { deviceId, 201 };
        bool firstDuplicatePublished = false;
        bool crossPoolTokenAccepted = false;
        {
            auto firstDuplicate = firstDuplicatePool ? TimestampQueryTransaction::Begin(*firstDuplicatePool, retirements, firstDuplicateState) : std::nullopt;
            firstDuplicatePublished = firstDuplicate && firstDuplicate->Reset(0, 1, [] { return true; })
                && firstDuplicate->Write(0, [] { return true; }) && firstDuplicate->Resolve(0, 1, [] { return true; })
                && firstDuplicate->PrepareForSubmit() && firstDuplicate->Publish(duplicateToken);
            auto secondDuplicate = secondDuplicatePool ? TimestampQueryTransaction::Begin(*secondDuplicatePool, retirements, secondDuplicateState) : std::nullopt;
            crossPoolTokenAccepted = secondDuplicate && secondDuplicate->Reset(0, 1, [] { return true; })
                && secondDuplicate->Write(0, [] { return true; }) && secondDuplicate->Resolve(0, 1, [] { return true; })
                && secondDuplicate->PrepareForSubmit() && secondDuplicate->Publish(duplicateToken);
        }
        const bool crossPoolCompleted = firstDuplicatePublished && crossPoolTokenAccepted
            && retirements.GetPendingRetirementCount() == 2
            && retirements.Complete(firstDuplicateState, duplicateToken, CompletionStatus::Complete, { 211 })
            && retirements.Complete(secondDuplicateState, duplicateToken, CompletionStatus::Complete, { 212 })
            && retirements.Retire(duplicateToken, CompletionStatus::Complete)
            && firstDuplicatePool->ReadResult(0, 1).Value == 211 && secondDuplicatePool->ReadResult(0, 1).Value == 212;
        bool samePoolDuplicateRejected = false;
        {
            NativeQueryState samePoolState = std::make_shared<FakeNativeQueryState>(destructionCount);
            auto samePoolDuplicate = TimestampQueryTransaction::Begin(*firstDuplicatePool, retirements, samePoolState);
            samePoolDuplicateRejected = samePoolDuplicate && samePoolDuplicate->Reset(0, 1, [] { return true; })
                && samePoolDuplicate->Write(0, [] { return true; }) && samePoolDuplicate->Resolve(0, 1, [] { return true; })
                && samePoolDuplicate->PrepareForSubmit() && !samePoolDuplicate->Publish(duplicateToken);
        }
        const bool duplicateTokenBoundary = crossPoolCompleted && samePoolDuplicateRejected
            && retirements.GetPendingRetirementCount() == 0;

        return Expect(validationBeforeCallback && rollback && failedSubmissionRollback,
                "query transactions validate before native callbacks and roll back failed recording or submission")
            && Expect(exactTokenPublication && completionGatedReuse, "query transactions publish only accepted exact tokens and gate native reuse on retirement")
            && Expect(publicWrapperDestruction && boundedRelease, "query retirement retains native state past public destruction and bounds pending records")
            && Expect(preSubmitReleased && incompleteBeforeSubmit && duplicateTokenBoundary,
                "query preflight retains logical state, freezes recording, and isolates token publication failures");
    }

    bool TestTimestampQueryRetirementQueueConcurrentReservations()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        constexpr u64 deviceId = 9202;
        constexpr size_t count = TimestampQueryRetirementQueue::kMaximumPendingRetirements;
        TimestampQueryRetirementQueue retirements(deviceId);
        QueryPoolDescription description { "concurrent-timestamp-reservation", QueryType::Timestamp, 2 };
        std::vector<Scope<TimestampQueryPool>> pools;
        std::vector<NativeQueryState> states;
        std::vector<std::unique_ptr<TimestampQueryTransaction>> transactions(count);
        pools.reserve(count);
        states.reserve(count);
        for (size_t index = 0; index < count; ++index)
        {
            pools.push_back(TimestampQueryPool::Create(deviceId, description));
            states.push_back(std::make_shared<u64>(index));
        }

        std::atomic<size_t> ready = 0;
        std::atomic<bool> start = false;
        std::vector<std::thread> workers;
        workers.reserve(count);
        for (size_t index = 0; index < count; ++index)
            workers.emplace_back([&, index]
            {
                ++ready;
                while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
                auto transaction = pools[index]
                    ? TimestampQueryTransaction::Begin(*pools[index], retirements, states[index]) : std::nullopt;
                if (transaction)
                    transactions[index] = std::make_unique<TimestampQueryTransaction>(std::move(*transaction));
            });
        while (ready.load(std::memory_order_acquire) != count) std::this_thread::yield();
        start.store(true, std::memory_order_release);
        for (std::thread& worker : workers) worker.join();

        const bool allReserved = std::all_of(transactions.begin(), transactions.end(), [](const auto& transaction) { return transaction != nullptr; })
            && std::all_of(states.begin(), states.end(), [&](const NativeQueryState& state) { return retirements.IsRetained(state); });
        Scope<TimestampQueryPool> overflowPool = TimestampQueryPool::Create(deviceId, description);
        NativeQueryState overflowState = std::make_shared<u64>(count);
        const bool overflowRejected = overflowPool
            && !TimestampQueryTransaction::Begin(*overflowPool, retirements, overflowState).has_value();
        transactions.clear();
        const bool released = std::none_of(states.begin(), states.end(), [&](const NativeQueryState& state) { return retirements.IsRetained(state); });

        return Expect(allReserved && overflowRejected && released,
            "concurrent per-pass timestamp reservations preserve the exact shared bound without racing device retirement state");
    }

    class RenderGraphTestTexture final : public Engine::RHI::Texture
    {
    public:
        RenderGraphTestTexture(Engine::u64 ownerId, Engine::RHI::TextureDescription description,
            Engine::RHI::ResourceState committedState)
            : m_OwnerId(ownerId), m_Description(std::move(description)), m_State(committedState) {}

        const Engine::RHI::TextureDescription& GetDescription() const override { return m_Description; }
        Engine::u64 GetOwnerId() const { return m_OwnerId; }
        Engine::RHI::ResourceState GetState() const { return m_State; }
        void SetState(Engine::RHI::ResourceState state) { m_State = state; }
        Engine::RHI::QueueType GetQueueOwner() const { return m_QueueOwner; }
        void SetQueueOwner(Engine::RHI::QueueType owner) { m_QueueOwner = owner; }

    private:
        Engine::u64 m_OwnerId = 0;
        Engine::RHI::TextureDescription m_Description;
        Engine::RHI::ResourceState m_State = Engine::RHI::ResourceState::Unknown;
        Engine::RHI::QueueType m_QueueOwner = Engine::RHI::QueueType::Graphics;
    };

    class RenderGraphTestBuffer final : public Engine::RHI::Buffer
    {
    public:
        RenderGraphTestBuffer(Engine::u64 ownerId, Engine::RHI::BufferDescription description,
            Engine::RHI::ResourceState committedState)
            : m_OwnerId(ownerId), m_Description(std::move(description)), m_State(committedState) {}

        const Engine::RHI::BufferDescription& GetDescription() const override { return m_Description; }
        void* Map() override { return nullptr; }
        void Unmap() override {}
        Engine::u64 GetOwnerId() const { return m_OwnerId; }
        Engine::RHI::ResourceState GetState() const { return m_State; }
        void SetState(Engine::RHI::ResourceState state) { m_State = state; }
        Engine::RHI::QueueType GetQueueOwner() const { return m_QueueOwner; }
        void SetQueueOwner(Engine::RHI::QueueType owner) { m_QueueOwner = owner; }

    private:
        Engine::u64 m_OwnerId = 0;
        Engine::RHI::BufferDescription m_Description;
        Engine::RHI::ResourceState m_State = Engine::RHI::ResourceState::Unknown;
        Engine::RHI::QueueType m_QueueOwner = Engine::RHI::QueueType::Graphics;
    };

    class RenderGraphTestQueryPool final : public Engine::RHI::QueryPool
    {
    public:
        RenderGraphTestQueryPool(Engine::u64 ownerId, const Engine::RHI::QueryPoolDescription& description)
            : m_OwnerId(ownerId), m_Description(description), m_Logical(Engine::RHI::TimestampQueryPool::Create(ownerId, description)) {}
        const Engine::RHI::QueryPoolDescription& GetDescription() const override { return m_Description; }
        Engine::RHI::QueryResult ReadResult(Engine::u32 index) const override { return m_Logical ? m_Logical->ReadResult(index) : Engine::RHI::QueryResult {}; }
        Engine::RHI::QueryResult ReadResult(Engine::u32 index, Engine::u64 generation) const override { return m_Logical ? m_Logical->ReadResult(index, generation) : Engine::RHI::QueryResult {}; }
        double GetTimestampPeriodNanoseconds() const override { return 1.0; }
        Engine::u64 GetOwnerId() const { return m_OwnerId; }
        Engine::RHI::TimestampQueryPool* Logical() const { return m_Logical.get(); }
    private:
        Engine::u64 m_OwnerId = 0;
        Engine::RHI::QueryPoolDescription m_Description;
        Engine::Scope<Engine::RHI::TimestampQueryPool> m_Logical;
    };

    class RenderGraphTestCommandList final : public Engine::RHI::CommandList
    {
    public:
        RenderGraphTestCommandList(Engine::u64 ownerId, Engine::u32 id, Engine::RHI::QueueType queue, int& beginCount, std::vector<Engine::u32>& begunIds,
            std::vector<std::string>& events, std::mutex& instrumentationMutex)
            : m_OwnerId(ownerId), m_Id(id), m_Queue(queue), m_BeginCount(beginCount), m_BegunIds(begunIds), m_Events(events), m_InstrumentationMutex(instrumentationMutex) {}

        Engine::RHI::QueueType GetQueueType() const override { return m_Queue; }
        bool Begin() override
        {
            if (m_Recording) return false;
            m_Recording = true;
            m_Closed = false;
            m_DebugMarkerNames.clear();
            m_TextureTransitions.clear();
            m_BufferTransitions.clear();
            m_BufferOwnershipOperations.clear();
            m_TextureOwnershipOperations.clear();
            m_QueryPool = nullptr;
            m_QueryRecording.reset();
            {
                std::scoped_lock lock(m_InstrumentationMutex);
                ++m_BeginCount;
                m_BegunIds.push_back(m_Id);
            }
            return true;
        }
        bool End() override
        {
            if (!m_Recording || !m_DebugMarkerNames.empty()) return false;
            m_Recording = false;
            m_Closed = true;
            return true;
        }
        void BeginDebugMarker(std::string_view name) override
        {
            if (!m_Recording) return;
            m_DebugMarkerNames.emplace_back(name);
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("marker-begin:" + m_DebugMarkerNames.back());
        }
        void EndDebugMarker() override
        {
            if (!m_Recording || m_DebugMarkerNames.empty()) return;
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("marker-end:" + m_DebugMarkerNames.back());
            m_DebugMarkerNames.pop_back();
        }
        bool BindViewportOutputs(Engine::RHI::Texture&, Engine::RHI::Texture*) override { return m_Recording; }
        bool ClearViewportOutputs(const Engine::RHI::ViewportClear&) override { return m_Recording; }
        bool TransitionTexture(Engine::RHI::Texture& texture, Engine::RHI::ResourceState state) override
        {
            auto* resource = dynamic_cast<RenderGraphTestTexture*>(&texture);
            if (!m_Recording || !resource || state == Engine::RHI::ResourceState::Unknown) return false;
            m_TextureTransitions.push_back({ resource, state });
            {
                std::scoped_lock lock(m_InstrumentationMutex);
                m_Events.push_back("texture:" + resource->GetDescription().DebugName + ":" + Engine::RenderGraph::ToString(state));
            }
            return true;
        }
        bool TransitionTexture(Engine::RHI::Texture& texture, Engine::RHI::ResourceState expectedBefore, Engine::RHI::ResourceState state) override
        {
            auto* resource = dynamic_cast<RenderGraphTestTexture*>(&texture);
            if (!m_Recording || !resource || expectedBefore == Engine::RHI::ResourceState::Unknown || state == Engine::RHI::ResourceState::Unknown) return false;
            m_TextureTransitions.push_back({ resource, state, expectedBefore });
            {
                std::scoped_lock lock(m_InstrumentationMutex);
                m_Events.push_back("texture:" + resource->GetDescription().DebugName + ":" + Engine::RenderGraph::ToString(state));
            }
            return true;
        }
        bool TransitionBuffer(Engine::RHI::Buffer& buffer, Engine::RHI::ResourceState state) override
        {
            auto* resource = dynamic_cast<RenderGraphTestBuffer*>(&buffer);
            if (!m_Recording || !resource || state == Engine::RHI::ResourceState::Unknown) return false;
            m_BufferTransitions.push_back({ resource, state });
            {
                std::scoped_lock lock(m_InstrumentationMutex);
                m_Events.push_back("buffer:" + resource->GetDescription().DebugName + ":" + Engine::RenderGraph::ToString(state));
            }
            return true;
        }
        bool TransitionBuffer(Engine::RHI::Buffer& buffer, Engine::RHI::ResourceState expectedBefore, Engine::RHI::ResourceState state) override
        {
            auto* resource = dynamic_cast<RenderGraphTestBuffer*>(&buffer);
            if (!m_Recording || !resource || expectedBefore == Engine::RHI::ResourceState::Unknown || state == Engine::RHI::ResourceState::Unknown) return false;
            m_BufferTransitions.push_back({ resource, state, expectedBefore });
            {
                std::scoped_lock lock(m_InstrumentationMutex);
                m_Events.push_back("buffer:" + resource->GetDescription().DebugName + ":" + Engine::RenderGraph::ToString(state));
            }
            return true;
        }
        bool ReleaseBufferOwnership(const Engine::RHI::BufferOwnershipRelease& release) override
        {
            if (!m_Recording || !release.Resource || std::any_of(m_BufferOwnershipOperations.begin(), m_BufferOwnershipOperations.end(),
                [&](const auto& operation) { return operation.Resource == release.Resource; })) return false;
            m_BufferOwnershipOperations.push_back({ BufferOwnershipOperationKind::Release, release, {} });
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("buffer-release:" + release.Resource->GetDescription().DebugName);
            return true;
        }
        bool AcquireBufferOwnership(const Engine::RHI::BufferOwnershipAcquire& acquire) override
        {
            if (!m_Recording || !acquire.Resource || std::any_of(m_BufferOwnershipOperations.begin(), m_BufferOwnershipOperations.end(),
                [&](const auto& operation) { return operation.Resource == acquire.Resource; })) return false;
            m_BufferOwnershipOperations.push_back({ BufferOwnershipOperationKind::Acquire, {}, acquire });
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("buffer-acquire:" + acquire.Resource->GetDescription().DebugName);
            return true;
        }
        bool ReleaseTextureOwnership(const Engine::RHI::TextureOwnershipRelease& release) override
        {
            if (!m_Recording || !release.Resource || std::any_of(m_TextureOwnershipOperations.begin(), m_TextureOwnershipOperations.end(),
                [&](const auto& operation) { return operation.Resource == release.Resource; })) return false;
            m_TextureOwnershipOperations.push_back({ TextureOwnershipOperationKind::Release, release, {} });
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("texture-release:" + release.Resource->GetDescription().DebugName);
            return true;
        }
        bool AcquireTextureOwnership(const Engine::RHI::TextureOwnershipAcquire& acquire) override
        {
            if (!m_Recording || !acquire.Resource || std::any_of(m_TextureOwnershipOperations.begin(), m_TextureOwnershipOperations.end(),
                [&](const auto& operation) { return operation.Resource == acquire.Resource; })) return false;
            m_TextureOwnershipOperations.push_back({ TextureOwnershipOperationKind::Acquire, {}, acquire });
            std::scoped_lock lock(m_InstrumentationMutex);
            m_Events.push_back("texture-acquire:" + acquire.Resource->GetDescription().DebugName);
            return true;
        }
        void SetGraphicsPipeline(Engine::RHI::Pipeline&) override {}
        void SetGraphicsConstantBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetViewport(const Engine::RHI::Viewport&) override {}
        void SetScissorRect(const Engine::RHI::ScissorRect&) override {}
        void SetVertexBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetIndexBuffer(Engine::RHI::Buffer&, Engine::RHI::IndexFormat) override {}
        bool CopyBuffer(Engine::RHI::Buffer&, Engine::u64, Engine::RHI::Buffer&, Engine::u64, Engine::u64) override { return m_Recording; }
        void DrawIndexed(Engine::u32, Engine::u32, Engine::u32, int, Engine::u32) override {}
        bool ResetQueryPool(Engine::RHI::QueryPool& pool, Engine::u32 first, Engine::u32 count) override
        { return RecordQuery(pool, "query:reset", [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Reset(first, count); }); }
        bool WriteTimestamp(Engine::RHI::QueryPool& pool, Engine::u32 index) override
        { return RecordQuery(pool, "query:write:" + std::to_string(index), [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Write(index); }); }
        bool ResolveQueryPool(Engine::RHI::QueryPool& pool, Engine::u32 first, Engine::u32 count) override
        { return RecordQuery(pool, "query:resolve", [&](Engine::RHI::TimestampQueryRecording& recording) { return recording.Resolve(first, count); }); }

        Engine::u32 GetId() const { return m_Id; }
        bool Commit()
        {
            if (!m_Closed) return false;
            for (const TextureTransition& transition : m_TextureTransitions)
                if (transition.Expected != Engine::RHI::ResourceState::Unknown && transition.Resource->GetState() != transition.Expected) return false;
            for (const BufferTransition& transition : m_BufferTransitions)
                if (transition.Expected != Engine::RHI::ResourceState::Unknown && transition.Resource->GetState() != transition.Expected) return false;
            for (const TextureTransition& transition : m_TextureTransitions) transition.Resource->SetState(transition.State);
            for (const BufferTransition& transition : m_BufferTransitions) transition.Resource->SetState(transition.State);
            return true;
        }
        bool PublishTimestamp(const Engine::RHI::CompletionToken& token, RenderGraphTestQueryPool*& pool)
        {
            pool = m_QueryPool;
            if (!m_QueryPool) { m_Closed = false; return true; }
            if (!m_Closed || !m_QueryRecording || !m_QueryPool->Logical()
                || !m_QueryPool->Logical()->Publish(*m_QueryRecording, token)) return false;
            m_Closed = false;
            m_QueryRecording.reset();
            return true;
        }
        enum class BufferOwnershipOperationKind { Release, Acquire };
        struct BufferOwnershipOperation
        {
            BufferOwnershipOperationKind Kind;
            Engine::RHI::BufferOwnershipRelease Release;
            Engine::RHI::BufferOwnershipAcquire Acquire;
            Engine::RHI::Buffer* Resource = nullptr;
            BufferOwnershipOperation(BufferOwnershipOperationKind kind, Engine::RHI::BufferOwnershipRelease release,
                Engine::RHI::BufferOwnershipAcquire acquire)
                : Kind(kind), Release(release), Acquire(acquire), Resource(kind == BufferOwnershipOperationKind::Release ? release.Resource : acquire.Resource) {}
        };
        enum class TextureOwnershipOperationKind { Release, Acquire };
        struct TextureOwnershipOperation
        {
            TextureOwnershipOperationKind Kind;
            Engine::RHI::TextureOwnershipRelease Release;
            Engine::RHI::TextureOwnershipAcquire Acquire;
            Engine::RHI::Texture* Resource = nullptr;
            TextureOwnershipOperation(TextureOwnershipOperationKind kind, Engine::RHI::TextureOwnershipRelease release,
                Engine::RHI::TextureOwnershipAcquire acquire)
                : Kind(kind), Release(release), Acquire(acquire), Resource(kind == TextureOwnershipOperationKind::Release ? release.Resource : acquire.Resource) {}
        };
        const std::vector<BufferOwnershipOperation>& BufferOwnershipOperations() const { return m_BufferOwnershipOperations; }
        const std::vector<TextureOwnershipOperation>& TextureOwnershipOperations() const { return m_TextureOwnershipOperations; }

    private:
        template <typename Operation>
        bool RecordQuery(Engine::RHI::QueryPool& pool, std::string event, Operation&& operation)
        {
            auto* timestamp = dynamic_cast<RenderGraphTestQueryPool*>(&pool);
            if (!m_Recording || !timestamp || timestamp->GetOwnerId() != m_OwnerId || (m_QueryPool && m_QueryPool != timestamp)) return false;
            if (!m_QueryPool) { m_QueryPool = timestamp; m_QueryRecording.emplace(timestamp->Logical()->BeginRecording()); }
            if (!m_QueryRecording || !operation(*m_QueryRecording)) return false;
            std::scoped_lock lock(m_InstrumentationMutex); m_Events.emplace_back(std::move(event)); return true;
        }
        struct TextureTransition { RenderGraphTestTexture* Resource = nullptr; Engine::RHI::ResourceState State = Engine::RHI::ResourceState::Unknown; Engine::RHI::ResourceState Expected = Engine::RHI::ResourceState::Unknown; };
        struct BufferTransition { RenderGraphTestBuffer* Resource = nullptr; Engine::RHI::ResourceState State = Engine::RHI::ResourceState::Unknown; Engine::RHI::ResourceState Expected = Engine::RHI::ResourceState::Unknown; };
        Engine::u64 m_OwnerId = 0;
        Engine::u32 m_Id = 0;
        Engine::RHI::QueueType m_Queue = Engine::RHI::QueueType::Graphics;
        int& m_BeginCount;
        std::vector<Engine::u32>& m_BegunIds;
        std::vector<std::string>& m_Events;
        std::mutex& m_InstrumentationMutex;
        bool m_Recording = false;
        bool m_Closed = false;
        std::vector<std::string> m_DebugMarkerNames;
        std::vector<TextureTransition> m_TextureTransitions;
        std::vector<BufferTransition> m_BufferTransitions;
        std::vector<BufferOwnershipOperation> m_BufferOwnershipOperations;
        std::vector<TextureOwnershipOperation> m_TextureOwnershipOperations;
        RenderGraphTestQueryPool* m_QueryPool = nullptr;
        std::optional<Engine::RHI::TimestampQueryRecording> m_QueryRecording;
    };

    class RenderGraphTestDevice final : public Engine::RHI::Device
    {
    public:
        explicit RenderGraphTestDevice(Engine::u64 ownerId = 7001, bool computeIndependent = false, bool copyIndependent = false)
            : m_OwnerId(ownerId), m_ComputeIndependent(computeIndependent), m_CopyIndependent(copyIndependent)
        {
            m_Completions.push_back(Engine::RHI::CompletionStatus::Invalid);
        }

        const Engine::RHI::DeviceDescription& GetDescription() const override { return m_Description; }
        const Engine::RHI::DeviceCapabilities& GetCapabilities() const override { return m_Capabilities; }
        Engine::RHI::QueueResolution ResolveQueue(Engine::RHI::QueueType requested) const override
        {
            const Engine::RHI::QueueType effective = requested == Engine::RHI::QueueType::Compute && !m_ComputeIndependent
                ? Engine::RHI::QueueType::Graphics
                : requested == Engine::RHI::QueueType::Copy && !m_CopyIndependent ? Engine::RHI::QueueType::Graphics : requested;
            return { requested, effective, requested == Engine::RHI::QueueType::Graphics || requested == effective };
        }
        Engine::Scope<Engine::RHI::Buffer> CreateBuffer(const Engine::RHI::BufferDescription& description) override
        {
            return Engine::CreateScope<RenderGraphTestBuffer>(m_OwnerId, description, description.InitialState);
        }
        Engine::Scope<Engine::RHI::Texture> CreateTexture(const Engine::RHI::TextureDescription& description) override
        {
            return Engine::CreateScope<RenderGraphTestTexture>(m_OwnerId, description, description.InitialState);
        }
        bool OwnsResource(const Engine::RHI::Buffer* resource) const override
        {
            const auto* buffer = dynamic_cast<const RenderGraphTestBuffer*>(resource);
            return buffer && buffer->GetOwnerId() == m_OwnerId;
        }
        bool OwnsResource(const Engine::RHI::Texture* resource) const override
        {
            const auto* texture = dynamic_cast<const RenderGraphTestTexture*>(resource);
            return texture && texture->GetOwnerId() == m_OwnerId;
        }
        bool QueryResourceState(const Engine::RHI::Buffer* resource, Engine::RHI::ResourceState& state) const override
        {
            const auto* buffer = dynamic_cast<const RenderGraphTestBuffer*>(resource);
            if (!OwnsResource(resource) || buffer->GetState() == Engine::RHI::ResourceState::Unknown) return false;
            state = buffer->GetState();
            return true;
        }
        bool QueryResourceState(const Engine::RHI::Texture* resource, Engine::RHI::ResourceState& state) const override
        {
            const auto* texture = dynamic_cast<const RenderGraphTestTexture*>(resource);
            if (!OwnsResource(resource) || texture->GetState() == Engine::RHI::ResourceState::Unknown) return false;
            state = texture->GetState();
            return true;
        }
        bool QueryBufferQueueOwner(const Engine::RHI::Buffer* resource, Engine::RHI::QueueType& owner) const override
        { const auto* buffer = dynamic_cast<const RenderGraphTestBuffer*>(resource); if (!OwnsResource(resource) || !buffer) return false; owner = buffer->GetQueueOwner(); return true; }
        bool QueryTextureQueueOwner(const Engine::RHI::Texture* resource, Engine::RHI::QueueType& owner) const override
        { const auto* texture = dynamic_cast<const RenderGraphTestTexture*>(resource); if (!OwnsResource(resource) || !texture) return false; owner = texture->GetQueueOwner(); return true; }
        Engine::Scope<Engine::RHI::Shader> CreateShader(const Engine::RHI::ShaderDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Pipeline> CreatePipeline(const Engine::RHI::PipelineDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::QueryPool> CreateQueryPool(const Engine::RHI::QueryPoolDescription& description) override
        { return Engine::CreateScope<RenderGraphTestQueryPool>(m_OwnerId, description); }
        bool OwnsQueryPool(const Engine::RHI::QueryPool* pool) const override
        { const auto* timestamp = dynamic_cast<const RenderGraphTestQueryPool*>(pool); return timestamp && timestamp->GetOwnerId() == m_OwnerId; }
        Engine::Scope<Engine::RHI::CommandList> CreateCommandList(Engine::RHI::QueueType queue, std::string_view name) override
        {
            const Engine::u32 id = ++CreatedCommandListCount;
            CreatedCommandListNames.emplace_back(name);
            return Engine::CreateScope<RenderGraphTestCommandList>(m_OwnerId, id, queue, BeginCount, BegunCommandListIds, Events, m_InstrumentationMutex);
        }
        bool UploadBuffer(Engine::RHI::Buffer&, const void*, Engine::u64, Engine::u64) override { return false; }
        bool ReadbackTexture(Engine::RHI::Texture&, Engine::RHI::TextureReadback&) override { return false; }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList& commandList) override
        {
            return Submit(commandList, {});
        }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList& commandList,
            const std::vector<Engine::RHI::CompletionToken>& dependencies) override
        {
            auto* list = dynamic_cast<RenderGraphTestCommandList*>(&commandList);
            const Engine::u64 submissionId = m_Completions.size();
            const Engine::RHI::SubmissionDependencyError dependencyError = Engine::RHI::ValidateSubmissionDependencies(
                m_OwnerId, submissionId, dependencies,
                [this](const Engine::RHI::CompletionToken& dependency)
                {
                    return dependency.SubmissionId > 0 && dependency.SubmissionId < m_Completions.size();
                });
            if (!list || dependencyError != Engine::RHI::SubmissionDependencyError::None)
                return {};
            const auto hasDependency = [&](const Engine::RHI::CompletionToken& token) { return std::any_of(dependencies.begin(), dependencies.end(), [&](const auto& item) { return item.DeviceId == token.DeviceId && item.SubmissionId == token.SubmissionId; }); };
            const auto bufferOperationValid = [&](const RenderGraphTestCommandList::BufferOwnershipOperation& operation)
            {
                return operation.Resource && (operation.Kind == RenderGraphTestCommandList::BufferOwnershipOperationKind::Release
                    ? operation.Release.SourceQueue == list->GetQueueType()
                    : hasDependency(operation.Acquire.ReleaseToken) && operation.Acquire.DestinationQueue == list->GetQueueType());
            };
            const auto textureOperationValid = [&](const RenderGraphTestCommandList::TextureOwnershipOperation& operation)
            {
                return operation.Resource && (operation.Kind == RenderGraphTestCommandList::TextureOwnershipOperationKind::Release
                    ? operation.Release.SourceQueue == list->GetQueueType()
                    : hasDependency(operation.Acquire.ReleaseToken) && operation.Acquire.DestinationQueue == list->GetQueueType());
            };
            if (std::any_of(list->BufferOwnershipOperations().begin(), list->BufferOwnershipOperations().end(),
                [&](const auto& operation) { return !bufferOperationValid(operation); })
                || std::any_of(list->TextureOwnershipOperations().begin(), list->TextureOwnershipOperations().end(),
                    [&](const auto& operation) { return !textureOperationValid(operation); })) return {};
            for (const Engine::RHI::CompletionToken& dependency : dependencies)
            {
                DependencyOrder.push_back(dependency);
                if (ResolveQueue(list->GetQueueType()).Effective
                    == m_SubmissionQueues[static_cast<size_t>(dependency.SubmissionId)])
                    ++ElidedDependencyCount;
                else
                    ++GpuWaitDependencyCount;
            }
            if (!list->Commit()) return {};
            const Engine::RHI::CompletionToken token { m_OwnerId, submissionId };
            RenderGraphTestQueryPool* timestampPool = nullptr;
            if (!list->PublishTimestamp(token, timestampPool)) return {};
            m_Completions.push_back(Engine::RHI::CompletionStatus::Incomplete);
            m_SubmissionQueues.push_back(ResolveQueue(list->GetQueueType()).Effective);
            m_TimestampPools.push_back(timestampPool);
            for (const auto& operation : list->BufferOwnershipOperations())
            {
                PublishedBufferOwnershipOperations.push_back(operation.Resource);
                if (operation.Kind == RenderGraphTestCommandList::BufferOwnershipOperationKind::Acquire)
                    if (auto* buffer = dynamic_cast<RenderGraphTestBuffer*>(operation.Resource))
                    {
                        buffer->SetState(operation.Acquire.After);
                        buffer->SetQueueOwner(ResolveQueue(operation.Acquire.DestinationQueue).Effective);
                    }
            }
            for (const auto& operation : list->TextureOwnershipOperations())
            {
                PublishedTextureOwnershipOperations.push_back(operation.Resource);
                if (operation.Kind == RenderGraphTestCommandList::TextureOwnershipOperationKind::Acquire)
                    if (auto* texture = dynamic_cast<RenderGraphTestTexture*>(operation.Resource))
                    {
                        texture->SetState(operation.Acquire.After);
                        texture->SetQueueOwner(ResolveQueue(operation.Acquire.DestinationQueue).Effective);
                    }
            }
            ++SubmitCount;
            ++NativeSubmissionCount;
            SubmittedCommandListIds.push_back(list->GetId());
            return token;
        }
        Engine::RHI::CompletionStatus QueryCompletion(const Engine::RHI::CompletionToken& token) override
        {
            if (token.DeviceId != m_OwnerId || token.SubmissionId == 0 || token.SubmissionId >= m_Completions.size()) return Engine::RHI::CompletionStatus::Invalid;
            return m_Completions[static_cast<size_t>(token.SubmissionId)];
        }
        bool WaitForCompletion(const Engine::RHI::CompletionToken& token, Engine::u32) override
        {
            ++WaitCount;
            return QueryCompletion(token) == Engine::RHI::CompletionStatus::Complete;
        }
        bool SubmitAndWait(Engine::RHI::CommandList& commandList) override
        {
            const Engine::RHI::CompletionToken token = Submit(commandList);
            if (!token.IsValid()) return false;
            SetCompletion(token, Engine::RHI::CompletionStatus::Complete);
            return true;
        }
        void WaitIdle() override {}

        void SetCompletion(const Engine::RHI::CompletionToken& token, Engine::RHI::CompletionStatus status)
        {
            if (token.DeviceId == m_OwnerId && token.SubmissionId > 0 && token.SubmissionId < m_Completions.size())
            {
                m_Completions[static_cast<size_t>(token.SubmissionId)] = status;
                RenderGraphTestQueryPool* pool = m_TimestampPools[static_cast<size_t>(token.SubmissionId)];
                if (pool && pool->Logical())
                {
                    const Engine::u64 start = token.SubmissionId * 100;
                    pool->Logical()->Complete(token, status, status == Engine::RHI::CompletionStatus::Complete
                        ? std::vector<Engine::u64> { start, start + 10 } : std::vector<Engine::u64> {});
                }
            }
        }

        int BeginCount = 0;
        int SubmitCount = 0;
        int NativeSubmissionCount = 0;
        int ElidedDependencyCount = 0;
        int GpuWaitDependencyCount = 0;
        int WaitCount = 0;
        Engine::u32 CreatedCommandListCount = 0;
        std::vector<Engine::u32> BegunCommandListIds;
        std::vector<Engine::u32> SubmittedCommandListIds;
        std::vector<std::string> CreatedCommandListNames;
        std::vector<Engine::RHI::CompletionToken> DependencyOrder;
        std::vector<std::string> Events;
        std::vector<Engine::RHI::Buffer*> PublishedBufferOwnershipOperations;
        std::vector<Engine::RHI::Texture*> PublishedTextureOwnershipOperations;

    private:
        Engine::u64 m_OwnerId = 0;
        bool m_ComputeIndependent = false;
        bool m_CopyIndependent = false;
        Engine::RHI::DeviceDescription m_Description;
        Engine::RHI::DeviceCapabilities m_Capabilities;
        std::mutex m_InstrumentationMutex;
        std::vector<Engine::RHI::CompletionStatus> m_Completions;
        std::vector<Engine::RHI::QueueType> m_SubmissionQueues { Engine::RHI::QueueType::Graphics };
        std::vector<RenderGraphTestQueryPool*> m_TimestampPools { nullptr };
    };

    bool TestSubmittedRenderGraphFrameOwnerRetiresWithoutWaiting()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        struct Payload
        {
            explicit Payload(int& destructions) : Destructions(destructions) {}
            ~Payload() { ++Destructions; }
            int& Destructions;
        };
        struct Submission
        {
            Scope<RenderGraph> Graph;
            RenderGraph::CompileResult Compiled;
            RenderGraph::ExecuteResult Executed;
        };

        RenderGraphTestDevice device(8351);
        TextureDescription description;
        description.DebugName = "submitted-owner";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        RenderGraphTestTexture texture(8351, description, ResourceState::Common);
        const auto submit = [&](std::string_view suffix, bool failSecond = false)
        {
            Submission submission;
            submission.Graph = CreateScope<RenderGraph>();
            const auto resource = submission.Graph->AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            const auto first = submission.Graph->AddPass("First " + std::string(suffix));
            submission.Graph->AddRead(first, resource, ResourceState::Common, ShaderStage::Pixel);
            submission.Graph->SetPassCallback(first, [](RenderGraph::ExecutionContext&) { return true; });
            const auto second = submission.Graph->AddPass("Second " + std::string(suffix));
            submission.Graph->AddRead(second, resource, ResourceState::Common, ShaderStage::Pixel);
            submission.Graph->SetPassCallback(second, [failSecond](RenderGraph::ExecutionContext&) { return !failSecond; });
            submission.Compiled = submission.Graph->Compile();
            if (submission.Graph->BindTexture(resource, texture))
                submission.Executed = submission.Graph->Execute(device, submission.Compiled);
            return submission;
        };

        SubmittedRenderGraphFrameOwner owner;
        int payloadDestructions = 0;
        Ref<Payload> payload = CreateRef<Payload>(payloadDestructions);
        std::weak_ptr<Payload> weakPayload = payload;
        Ref<SceneSurfaceConstants> surfaceConstants = CreateRef<SceneSurfaceConstants>();
        surfaceConstants->MaterialState[0] = 7;
        std::weak_ptr<SceneSurfaceConstants> weakSurfaceConstants = surfaceConstants;
        Submission first = submit("A");
        const std::vector<CompletionToken> firstTokens = first.Executed.Completions;
        std::string error;
        const bool retained = owner.Retain(41, std::move(first.Graph), first.Compiled, first.Executed,
            { payload, surfaceConstants }, &error);
        payload.reset();
        surfaceConstants.reset();
        const auto pending = owner.Poll(device);
        const bool pendingRetained = retained && pending.Success && pending.Retired.empty() && pending.PendingCount == 1
            && !weakPayload.expired() && !weakSurfaceConstants.expired()
            && weakSurfaceConstants.lock()->MaterialState[0] == 7
            && payloadDestructions == 0 && device.WaitCount == 0;
        for (const CompletionToken& token : firstTokens)
            device.SetCompletion(token, CompletionStatus::Complete);
        const auto retired = owner.Poll(device);
        const bool exactRetirement = retired.Success && retired.PendingCount == 0 && retired.Retired.size() == 1
            && retired.Retired[0].FrameIndex == 41
            && retired.Retired[0].PassLabels == std::vector<std::string>({ "First A", "Second A" })
            && retired.Retired[0].Completions.size() == 2 && weakPayload.expired()
            && weakSurfaceConstants.expired() && payloadDestructions == 1
            && device.WaitCount == 0;

        Submission partial = submit("partial", true);
        const CompletionToken partialToken = partial.Executed.Completion;
        const bool partialAccepted = !partial.Executed.Success && partial.Executed.AcceptedPassCount == 1
            && owner.Retain(42, std::move(partial.Graph), partial.Compiled, partial.Executed, {}, &error);
        device.SetCompletion(partialToken, CompletionStatus::Failed);
        const auto failed = owner.Poll(device);
        const bool truthfulFailure = !failed.Success && failed.PendingCount == 1 && !failed.Error.empty()
            && owner.GetPendingCount() == 1 && device.WaitCount == 0;
        device.SetCompletion(partialToken, CompletionStatus::Complete);
        const auto recovered = owner.Poll(device);

        std::vector<Submission> bounded;
        bounded.reserve(SubmittedRenderGraphFrameOwner::Capacity);
        bool capacityAccepted = true;
        for (size_t index = 0; index < SubmittedRenderGraphFrameOwner::Capacity; ++index)
        {
            bounded.push_back(submit("bounded" + std::to_string(index)));
            capacityAccepted = capacityAccepted && owner.Retain(100 + index, std::move(bounded.back().Graph),
                bounded.back().Compiled, bounded.back().Executed, {}, &error);
        }
        const bool boundedFailure = capacityAccepted && !owner.HasCapacity()
            && owner.GetPendingCount() == SubmittedRenderGraphFrameOwner::Capacity
            && device.WaitCount == 0;
        for (const Submission& submission : bounded)
            for (const CompletionToken& token : submission.Executed.Completions)
                device.SetCompletion(token, CompletionStatus::Complete);
        const auto boundedRetired = owner.Poll(device);

        return Expect(pendingRetained && exactRetirement && partialAccepted && truthfulFailure
            && recovered.Success && recovered.PendingCount == 0 && boundedFailure
            && boundedRetired.Success && boundedRetired.PendingCount == 0,
            "submitted RenderGraph frames retain graphs, payloads, labels, and exact tokens without a CPU wait");
    }

    // Behavior: a rejected Retain leaves the graph (and its in-flight command
    // lists) with the caller, who can establish device-idle before releasing it.
    // Failure hypothesis: Retain took the graph by value and destroyed it on a
    // validation failure, before the caller's WaitIdle.
    bool TestSubmittedRenderGraphFrameOwnerRejectionKeepsGraphOwnership()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        RenderGraphTestDevice device(9201);
        TextureDescription description;
        description.DebugName = "retain-rejection";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        RenderGraphTestTexture texture(9201, description, ResourceState::Common);
        struct Submission
        {
            Scope<RenderGraph> Graph;
            RenderGraph::CompileResult Compiled;
            RenderGraph::ExecuteResult Executed;
        };
        const auto submit = [&](const std::string& label)
        {
            Submission submission;
            submission.Graph = CreateScope<RenderGraph>();
            const auto resource = submission.Graph->AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            const auto pass = submission.Graph->AddPass(label);
            submission.Graph->AddRead(pass, resource, ResourceState::Common, ShaderStage::Pixel);
            submission.Graph->SetPassCallback(pass, [](RenderGraph::ExecutionContext&) { return true; });
            submission.Compiled = submission.Graph->Compile();
            if (submission.Graph->BindTexture(resource, texture))
                submission.Executed = submission.Graph->Execute(device, submission.Compiled);
            return submission;
        };

        SubmittedRenderGraphFrameOwner owner;
        std::string error;
        bool filled = true;
        std::vector<Submission> accepted;
        for (size_t index = 0; index < SubmittedRenderGraphFrameOwner::Capacity; ++index)
        {
            accepted.push_back(submit("accepted" + std::to_string(index)));
            filled = filled && accepted.back().Executed.Success
                && owner.Retain(300 + index, std::move(accepted.back().Graph), accepted.back().Compiled, accepted.back().Executed, {}, &error);
        }
        Submission overflow = submit("overflow");
        const bool overflowRejected = filled && overflow.Executed.Success
            && !owner.Retain(400, std::move(overflow.Graph), overflow.Compiled, overflow.Executed, {}, &error)
            && !error.empty();
        // The caller still owns the graph that was refused; nothing was destroyed.
        const bool callerStillOwnsGraph = overflow.Graph != nullptr;
        // A duplicate frame ID is refused the same way once capacity exists again.
        for (const Submission& submission : accepted)
            for (const CompletionToken& token : submission.Executed.Completions)
                device.SetCompletion(token, CompletionStatus::Complete);
        const auto retired = owner.Poll(device);
        Submission duplicate = submit("duplicate");
        Submission original = submit("original");
        const bool seeded = retired.Success && owner.Retain(500, std::move(original.Graph), original.Compiled, original.Executed, {}, &error);
        const bool duplicateRejected = seeded && duplicate.Executed.Success
            && !owner.Retain(500, std::move(duplicate.Graph), duplicate.Compiled, duplicate.Executed, {}, &error)
            && duplicate.Graph != nullptr;
        device.WaitIdle();
        owner.ReleaseAfterDeviceIdle();
        return Expect(overflowRejected && callerStillOwnsGraph && duplicateRejected,
            "a rejected submitted-frame Retain leaves the in-flight graph owned by the caller until it establishes device-idle");
    }

    // Behavior: a worker recording that fails on a reused retired context is
    // destroyed, not returned to the pool half-recorded. Oracle: the third
    // Execute of the unchanged graph must succeed; the previous pool handed the
    // still-recording list back and its Begin() failed.
    bool TestRenderGraphDiscardsFailedWorkerRecordingOnReusedContext()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        TextureDescription description;
        description.DebugName = "discard-worker";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        RenderGraph graph;
        const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto pass = graph.AddPass("Flaky worker");
        graph.AddRead(pass, resource, ResourceState::Common, ShaderStage::Pixel);
        graph.SetPassWorkerRecordingEligible(pass);
        bool failCallback = false;
        graph.SetPassCallback(pass, [&](RenderGraph::ExecutionContext&) { return !failCallback; });
        RenderGraphTestDevice device(9202);
        RenderGraphTestTexture texture(9202, description, ResourceState::Common);
        RenderGraph::ExecuteOptions options;
        options.RecordingMode = FrameTaskExecutionMode::DeterministicSingleThread;
        const RenderGraph::CompileResult compiled = graph.Compile();
        const bool bound = graph.BindTexture(resource, texture);

        const RenderGraph::ExecuteResult first = bound ? graph.Execute(device, compiled, options) : RenderGraph::ExecuteResult {};
        for (const CompletionToken& token : first.Completions)
            device.SetCompletion(token, CompletionStatus::Complete);
        failCallback = true;
        const RenderGraph::ExecuteResult failed = graph.Execute(device, compiled, options);
        failCallback = false;
        const RenderGraph::ExecuteResult third = graph.Execute(device, compiled, options);
        return Expect(first.Success && !failed.Success && failed.AcceptedPassCount == 0,
                "the reused worker context fails its callback without submitting")
            && Expect(third.Success && third.AcceptedPassCount == 1 && !third.ReusedRetiredContext
                    && device.CreatedCommandListCount == 2,
                "a failed worker recording is destroyed instead of being reused half-recorded");
    }

    // Behavior: Execute rejects a CompileResult that does not describe the
    // graph, before any allocation or submission. Failure hypothesis: indices in
    // Dependencies or Passes, or lifetimes that predate a later AddResourceUse,
    // were dereferenced unchecked (out-of-bounds or null reads).
    bool TestRenderGraphExecuteRejectsForgedOrStaleCompileResults()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        TextureDescription description;
        description.DebugName = "forged-compile";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        const auto build = [&](RenderGraph& graph, RenderGraph::ResourceHandle& imported, RenderGraph::ResourceHandle& transient, RenderGraph::PassHandle& pass)
        {
            imported = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            TextureDescription transientDescription = description;
            transientDescription.DebugName = "forged-transient";
            transient = graph.AddTexture(transientDescription, RenderGraph::ResourceLifetimeKind::Transient);
            pass = graph.AddPass("Forged subject");
            graph.AddRead(pass, imported, ResourceState::Common, ShaderStage::Pixel);
            graph.SetPassCallback(pass, [](RenderGraph::ExecutionContext&) { return true; });
        };
        const auto rejected = [&](const char* label, auto&& mutate)
        {
            RenderGraph graph;
            RenderGraph::ResourceHandle imported, transient;
            RenderGraph::PassHandle pass;
            build(graph, imported, transient, pass);
            RenderGraph::CompileResult compiled = graph.Compile();
            RenderGraphTestDevice device(9203);
            RenderGraphTestTexture texture(9203, description, ResourceState::Common);
            if (!compiled.Success || !graph.BindTexture(imported, texture))
                return Expect(false, label);
            mutate(graph, compiled, transient, pass);
            const RenderGraph::ExecuteResult result = graph.Execute(device, compiled);
            return Expect(!result.Success && result.AcceptedPassCount == 0 && device.SubmitCount == 0 && !result.Error.empty(), label);
        };
        bool passed = true;
        passed &= rejected("an out-of-range dependency producer is rejected before submission",
            [](RenderGraph&, RenderGraph::CompileResult& compiled, RenderGraph::ResourceHandle, RenderGraph::PassHandle)
            { compiled.Dependencies.push_back({ { 99 }, { 0 }, {} }); });
        passed &= rejected("an out-of-range compiled pass index is rejected before any allocation",
            [](RenderGraph&, RenderGraph::CompileResult& compiled, RenderGraph::ResourceHandle, RenderGraph::PassHandle)
            { compiled.Passes[0].Pass = { 42 }; });
        passed &= rejected("a repeated compiled pass is rejected",
            [](RenderGraph&, RenderGraph::CompileResult& compiled, RenderGraph::ResourceHandle, RenderGraph::PassHandle)
            { compiled.Passes.push_back(compiled.Passes[0]); });
        passed &= rejected("a barrier naming an unused transient resource is rejected before it can reach a null binding",
            [](RenderGraph&, RenderGraph::CompileResult& compiled, RenderGraph::ResourceHandle transient, RenderGraph::PassHandle)
            {
                compiled.Barriers.push_back({ { 0 }, transient, ResourceState::Common, ResourceState::ShaderResource });
                compiled.Passes[0].BarrierCount = static_cast<u32>(compiled.Barriers.size());
            });
        passed &= rejected("a CompileResult taken before a later AddResourceUse is stale and is rejected",
            [](RenderGraph& graph, RenderGraph::CompileResult&, RenderGraph::ResourceHandle transient, RenderGraph::PassHandle pass)
            { graph.AddWrite(pass, transient, ResourceState::RenderTarget); });
        return passed;
    }

    // Behavior: a graph whose first user of a resource runs on an independent
    // Copy/Compute queue is refused before any submission, because Compile only
    // pairs ownership between two uses and initial ownership is Graphics.
    bool TestRenderGraphRejectsIndependentQueueFirstUseBeforeSubmission()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        TextureDescription description;
        description.DebugName = "copy-first";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        RenderGraph graph;
        const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto upload = graph.AddPass("Async upload", QueueType::Copy);
        const auto consume = graph.AddPass("Graphics consume", QueueType::Graphics);
        graph.AddWrite(upload, resource, ResourceState::CopyDest);
        graph.AddRead(consume, resource, ResourceState::ShaderResource, ShaderStage::Pixel);
        graph.SetPassCallback(upload, [](RenderGraph::ExecutionContext&) { return true; });
        graph.SetPassCallback(consume, [](RenderGraph::ExecutionContext&) { return true; });
        RenderGraphTestDevice independentDevice(9204, false, true);
        RenderGraphTestTexture texture(9204, description, ResourceState::Common);
        const RenderGraph::CompileResult compiled = graph.Compile();
        const RenderGraph::ExecuteResult refused = compiled.Success && graph.BindTexture(resource, texture)
            ? graph.Execute(independentDevice, compiled) : RenderGraph::ExecuteResult {};
        const bool refusedBeforeSubmission = !refused.Success && refused.AcceptedPassCount == 0
            && independentDevice.SubmitCount == 0 && independentDevice.CreatedCommandListCount == 0
            && refused.Error.find("first used") != std::string::npos;

        // With no independent copy queue the Copy pass resolves to Graphics, which is legal.
        RenderGraphTestDevice sharedDevice(9205);
        RenderGraphTestTexture sharedTexture(9205, description, ResourceState::Common);
        const RenderGraph::ExecuteResult fallback = graph.BindTexture(resource, sharedTexture)
            ? graph.Execute(sharedDevice, compiled) : RenderGraph::ExecuteResult {};
        return Expect(refusedBeforeSubmission,
                "a graph whose first resource user runs on an independent queue is refused before any submission")
            && Expect(fallback.Success && fallback.AcceptedPassCount == 2,
                "the same graph executes when the Copy pass resolves to the Graphics queue");
    }

    bool TestRenderGraphTimestampScopesRetireWithExactFrameIdentity()
    {
        using namespace Engine;
        using namespace Engine::RHI;

        struct Submission
        {
            Scope<RenderGraph> Graph;
            RenderGraph::CompileResult Compiled;
            RenderGraph::ExecuteResult Executed;
        };
        RenderGraphTestDevice device(8352);
        TextureDescription description;
        description.DebugName = "timestamp-scopes";
        description.Extent = { 4, 4 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = TextureUsage::ShaderResource;
        description.InitialState = ResourceState::Common;
        RenderGraphTestTexture texture(8352, description, ResourceState::Common);
        const auto submit = [&](bool workerEligible, bool failSecond = false)
        {
            device.Events.clear();
            Submission submission;
            submission.Graph = CreateScope<RenderGraph>();
            const auto resource = submission.Graph->AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            for (int index = 0; index < 3; ++index)
            {
                const std::string label = std::string("Timed ") + static_cast<char>('A' + index);
                const auto pass = submission.Graph->AddPass(label);
                submission.Graph->AddRead(pass, resource, ResourceState::Common, ShaderStage::Pixel);
                submission.Graph->SetPassCallback(pass, [&, index, label](RenderGraph::ExecutionContext&)
                {
                    device.Events.push_back("callback:" + label);
                    return !(failSecond && index == 1);
                });
                submission.Graph->SetPassWorkerRecordingEligible(pass, workerEligible);
            }
            submission.Compiled = submission.Graph->Compile();
            RenderGraph::ExecuteOptions options;
            options.RecordingMode = FrameTaskExecutionMode::DeterministicSingleThread;
            options.EnableTimestampScopes = true;
            if (submission.Graph->BindTexture(resource, texture))
                submission.Executed = submission.Graph->Execute(device, submission.Compiled, options);
            return submission;
        };

        const std::vector<std::string> expectedEvents {
            "query:reset", "query:write:0", "marker-begin:Timed A", "callback:Timed A", "marker-end:Timed A", "query:write:1", "query:resolve",
            "query:reset", "query:write:0", "marker-begin:Timed B", "callback:Timed B", "marker-end:Timed B", "query:write:1", "query:resolve",
            "query:reset", "query:write:0", "marker-begin:Timed C", "callback:Timed C", "marker-end:Timed C", "query:write:1", "query:resolve"
        };
        Submission caller = submit(false);
        const bool callerOrdering = caller.Executed.Success && device.Events == expectedEvents;
        for (const CompletionToken& token : caller.Executed.Completions) device.SetCompletion(token, CompletionStatus::Complete);

        Submission worker = submit(true);
        const bool workerOrdering = worker.Executed.Success && worker.Executed.WorkerRecordedPassCount == 3
            && device.Events == expectedEvents;
        SubmittedRenderGraphFrameOwner owner;
        const std::vector<CompletionToken> workerTokens = worker.Executed.Completions;
        std::string error;
        const bool retained = owner.Retain(73, std::move(worker.Graph), worker.Compiled, worker.Executed, {}, &error);
        const auto incomplete = owner.Poll(device);
        for (const CompletionToken& token : workerTokens) device.SetCompletion(token, CompletionStatus::Complete);
        const auto ready = owner.Poll(device);
        bool exactReady = retained && incomplete.Success && incomplete.PendingCount == 1 && incomplete.TimestampScopes.empty()
            && ready.Success && ready.PendingCount == 0 && ready.Retired.size() == 1
            && ready.Retired[0].FrameIndex == 73 && ready.Retired[0].TimestampScopes.size() == 3
            && ready.TimestampScopes.size() == 3 && device.WaitCount == 0;
        for (size_t index = 0; exactReady && index < ready.TimestampScopes.size(); ++index)
        {
            const RenderGraph::RawTimestampScope& scope = ready.TimestampScopes[index];
            exactReady = scope.FrameIndex == 73 && scope.PassLabel == std::string("Timed ") + static_cast<char>('A' + index)
                && scope.Token.DeviceId == workerTokens[index].DeviceId && scope.Token.SubmissionId == workerTokens[index].SubmissionId
                && scope.EffectiveQueue == QueueType::Graphics && scope.PeriodNanoseconds == 1.0
                && scope.Start.Status == QueryResultStatus::Ready && scope.End.Status == QueryResultStatus::Ready
                && scope.Start.Generation == 1 && scope.End.Generation == 1 && scope.End.Value - scope.Start.Value == 10;
        }

        Submission failed = submit(false, true);
        const bool acceptedPrefix = !failed.Executed.Success && failed.Executed.AcceptedPassCount == 1
            && failed.Executed.Completions.size() == 1
            && owner.Retain(74, std::move(failed.Graph), failed.Compiled, failed.Executed, {}, &error);
        device.SetCompletion(failed.Executed.Completion, CompletionStatus::Failed);
        const auto disjoint = owner.Poll(device);
        const bool truthfulDisjoint = acceptedPrefix && !disjoint.Success && disjoint.PendingCount == 1
            && disjoint.TimestampScopes.size() == 1
            && disjoint.TimestampScopes[0].Start.Status == QueryResultStatus::Disjoint
            && disjoint.TimestampScopes[0].End.Status == QueryResultStatus::Disjoint && device.WaitCount == 0;
        device.WaitIdle();
        owner.ReleaseAfterDeviceIdle();

        RenderGraphTestDevice splitQueueDevice(8353, false, true);
        RenderGraph splitQueueGraph;
        const auto splitResource = splitQueueGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto copyPass = splitQueueGraph.AddPass("Copy timed", QueueType::Copy);
        splitQueueGraph.AddRead(copyPass, splitResource, ResourceState::Common, ShaderStage::Pixel);
        splitQueueGraph.SetPassCallback(copyPass, [](RenderGraph::ExecutionContext&) { return true; });
        RenderGraphTestTexture splitTexture(8353, description, ResourceState::Common);
        RenderGraph::ExecuteOptions splitOptions; splitOptions.EnableTimestampScopes = true;
        const auto splitCompiled = splitQueueGraph.Compile();
        const auto splitResult = splitQueueGraph.BindTexture(splitResource, splitTexture)
            ? splitQueueGraph.Execute(splitQueueDevice, splitCompiled, splitOptions) : RenderGraph::ExecuteResult {};
        const bool crossQueueRejected = !splitResult.Success && splitResult.AcceptedPassCount == 0
            && splitQueueDevice.BeginCount == 0 && splitQueueDevice.WaitCount == 0;

        return Expect(callerOrdering && workerOrdering && exactReady && truthfulDisjoint && crossQueueRejected,
            "RenderGraph timestamp scopes preserve operation order, exact frame/pass/token generations, and no-wait terminal status");
    }

    bool TestRhiSubmissionDependencyValidation()
    {
        using namespace Engine::RHI;
        const Engine::u64 deviceId = 91;
        const Engine::u64 prospectiveSubmissionId = 10;
        const auto issued = [](const CompletionToken& token)
        {
            return token.SubmissionId == 1 || token.SubmissionId == 2 || token.SubmissionId == 4;
        };
        return Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 1 } }, issued)
                == SubmissionDependencyError::None, "one prior issued dependency is accepted")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 1 }, { deviceId, 4 } }, issued)
                == SubmissionDependencyError::None, "multiple prior dependencies retain input order and are accepted")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { {} }, issued)
                == SubmissionDependencyError::Zero, "zero dependency is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId + 1, 1 } }, issued)
                == SubmissionDependencyError::ForeignDevice, "foreign-device dependency is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 3 } }, issued)
                == SubmissionDependencyError::Unissued, "unissued prior identity is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 1 }, { deviceId, 1 } }, issued)
                == SubmissionDependencyError::Duplicate, "duplicate dependency is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 11 } }, issued)
                == SubmissionDependencyError::Forward, "forward dependency is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 10 } }, issued)
                == SubmissionDependencyError::ImpossibleSelf, "prospective self dependency is rejected")
            && Expect(ValidateSubmissionDependencies(deviceId, prospectiveSubmissionId, { { deviceId, 10 }, { deviceId, 1 } }, issued)
                != SubmissionDependencyError::None, "the prior-only token model rejects a cycle-forming edge");
    }

    bool TestRhiQueueTopologyDependencySubmissionContract()
    {
        using namespace Engine::RHI;
        constexpr Engine::u64 ownerId = 8101;
        RenderGraphTestDevice device(ownerId, true, false);
        const QueueResolution graphics = device.ResolveQueue(QueueType::Graphics);
        const QueueResolution compute = device.ResolveQueue(QueueType::Compute);
        const QueueResolution copy = device.ResolveQueue(QueueType::Copy);

        Engine::Scope<CommandList> copyList = device.CreateCommandList(QueueType::Copy, "dependency-copy");
        Engine::Scope<CommandList> graphicsList = device.CreateCommandList(QueueType::Graphics, "dependency-graphics");
        Engine::Scope<CommandList> computeList = device.CreateCommandList(QueueType::Compute, "dependency-compute");
        const bool closed = copyList && graphicsList && computeList && copyList->Begin() && copyList->End()
            && graphicsList->Begin() && graphicsList->End() && computeList->Begin() && computeList->End();
        const CompletionToken copyToken = closed ? device.Submit(*copyList) : CompletionToken {};
        const CompletionToken graphicsToken = copyToken.IsValid() ? device.Submit(*graphicsList, { copyToken }) : CompletionToken {};
        const CompletionToken computeToken = graphicsToken.IsValid() ? device.Submit(*computeList, { copyToken, graphicsToken }) : CompletionToken {};

        BufferDescription description;
        description.DebugName = "dependency-state-publication";
        description.SizeBytes = sizeof(Engine::u32);
        description.Usage = static_cast<BufferUsage>(static_cast<Engine::u32>(BufferUsage::CopySource) | static_cast<Engine::u32>(BufferUsage::CopyDest));
        description.InitialState = ResourceState::CopyDest;
        Engine::Scope<Buffer> buffer = device.CreateBuffer(description);
        Engine::Scope<CommandList> failureList = device.CreateCommandList(QueueType::Graphics, "dependency-validation-failure");
        const bool pending = buffer && failureList && failureList->Begin()
            && failureList->TransitionBuffer(*buffer, ResourceState::CopySource) && failureList->End();
        ResourceState observed = ResourceState::Unknown;
        const int submissionsBeforeFailure = device.NativeSubmissionCount;
        const bool invalidRejected = pending
            && !device.Submit(*failureList, { {} }).IsValid()
            && !device.Submit(*failureList, { { ownerId + 1, 1 } }).IsValid()
            && !device.Submit(*failureList, { { ownerId, 99 } }).IsValid()
            && !device.Submit(*failureList, { copyToken, copyToken }).IsValid()
            && !device.Submit(*failureList, { { ownerId, 4 } }).IsValid();
        const bool unpublished = invalidRejected && device.NativeSubmissionCount == submissionsBeforeFailure
            && device.QueryResourceState(buffer.get(), observed) && observed == ResourceState::CopyDest;
        const CompletionToken accepted = unpublished ? device.Submit(*failureList, { graphicsToken }) : CompletionToken {};
        const bool published = accepted.IsValid() && device.QueryResourceState(buffer.get(), observed) && observed == ResourceState::CopySource;

        device.SetCompletion(copyToken, CompletionStatus::Complete);
        const bool independentRetirement = device.QueryCompletion(copyToken) == CompletionStatus::Complete
            && device.QueryCompletion(graphicsToken) == CompletionStatus::Incomplete
            && device.QueryCompletion(computeToken) == CompletionStatus::Incomplete;
        device.SetCompletion(graphicsToken, CompletionStatus::Complete);
        const bool queryableAfterRetirement = device.QueryCompletion(copyToken) == CompletionStatus::Complete
            && device.QueryCompletion(graphicsToken) == CompletionStatus::Complete;

        return Expect(graphics.Requested == QueueType::Graphics && graphics.Effective == QueueType::Graphics && graphics.Independent,
                "graphics resolves to its enabled independent queue")
            && Expect(compute.Requested == QueueType::Compute && compute.Effective == QueueType::Compute && compute.Independent,
                "enabled compute resolves independently")
            && Expect(copy.Requested == QueueType::Copy && copy.Effective == QueueType::Graphics && !copy.Independent,
                "unavailable copy resolves to explicit graphics fallback")
            && Expect(copyToken.IsValid() && graphicsToken.IsValid() && computeToken.IsValid(), "one and multiple prior dependencies submit")
            && Expect(device.DependencyOrder.size() == 4 && device.DependencyOrder[1].SubmissionId == copyToken.SubmissionId
                && device.DependencyOrder[2].SubmissionId == graphicsToken.SubmissionId, "multiple dependencies preserve caller order")
            && Expect(device.ElidedDependencyCount == 2, "same-effective-queue dependencies are elided")
            && Expect(device.GpuWaitDependencyCount == 2, "distinct-effective-queue dependencies enqueue GPU waits in input order")
            && Expect(unpublished, "dependency failure issues no native submission and publishes no pending state")
            && Expect(published, "a later valid dependency publishes pending state exactly at accepted submission")
            && Expect(independentRetirement && queryableAfterRetirement, "producer and consumer tokens retire independently and remain queryable");
    }

    Engine::RHI::TextureDescription MakeExecutionTexture(std::string name,
        Engine::RHI::ResourceState initialState = Engine::RHI::ResourceState::CopyDest)
    {
        Engine::RHI::TextureDescription description;
        description.DebugName = std::move(name);
        description.Extent = { 8, 8 };
        description.TextureFormat = Engine::RHI::Format::R8G8B8A8Unorm;
        description.Usage = static_cast<Engine::RHI::TextureUsage>(
            static_cast<Engine::u32>(Engine::RHI::TextureUsage::RenderTarget)
            | static_cast<Engine::u32>(Engine::RHI::TextureUsage::CopySource)
            | static_cast<Engine::u32>(Engine::RHI::TextureUsage::CopyDest));
        description.InitialState = initialState;
        return description;
    }

    Engine::RHI::BufferDescription MakeExecutionBuffer(std::string name,
        Engine::RHI::ResourceState initialState = Engine::RHI::ResourceState::CopyDest)
    {
        Engine::RHI::BufferDescription description;
        description.DebugName = std::move(name);
        description.SizeBytes = 64;
        description.Usage = static_cast<Engine::RHI::BufferUsage>(
            static_cast<Engine::u32>(Engine::RHI::BufferUsage::CopySource)
            | static_cast<Engine::u32>(Engine::RHI::BufferUsage::CopyDest));
        description.InitialState = initialState;
        return description;
    }

    bool TestRenderGraphExecutorRejectsBindingsBeforeRecording()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        int callbacks = 0;
        RenderGraph graph;
        const TextureDescription description = MakeExecutionTexture("binding");
        const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto pass = graph.AddPass("Read");
        graph.AddRead(pass, resource, ResourceState::CopySource, ShaderStage::Pixel);
        graph.SetPassCallback(pass, [&callbacks](RenderGraph::ExecutionContext&) { ++callbacks; return true; });
        const RenderGraph::CompileResult compiled = graph.Compile();

        RenderGraphTestDevice foreignDevice(8001);
        RenderGraphTestTexture foreign(8002, description, ResourceState::CopyDest);
        const bool foreignBound = graph.BindTexture(resource, foreign);
        const RenderGraph::ExecuteResult foreignResult = graph.Execute(foreignDevice, compiled);

        RenderGraph mismatchGraph;
        const auto mismatchResource = mismatchGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto mismatchPass = mismatchGraph.AddPass("Read");
        mismatchGraph.AddRead(mismatchPass, mismatchResource, ResourceState::CopySource, ShaderStage::Pixel);
        mismatchGraph.SetPassCallback(mismatchPass, [&callbacks](RenderGraph::ExecutionContext&) { ++callbacks; return true; });
        RenderGraphTestDevice mismatchDevice(8003);
        RenderGraphTestTexture mismatch(8003, description, ResourceState::Common);
        const bool mismatchBound = mismatchGraph.BindTexture(mismatchResource, mismatch);
        const RenderGraph::ExecuteResult mismatchResult = mismatchGraph.Execute(mismatchDevice, mismatchGraph.Compile());

        RenderGraph invalidDescriptionGraph;
        const auto invalidResource = invalidDescriptionGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto invalidPass = invalidDescriptionGraph.AddPass("Read");
        invalidDescriptionGraph.AddRead(invalidPass, invalidResource, ResourceState::CopySource, ShaderStage::Pixel);
        invalidDescriptionGraph.SetPassCallback(invalidPass, [&callbacks](RenderGraph::ExecutionContext&) { ++callbacks; return true; });
        TextureDescription wrongDescription = description;
        wrongDescription.Extent.Width += 1;
        RenderGraphTestTexture wrongDescriptionTexture(8004, wrongDescription, ResourceState::CopyDest);
        RenderGraphTestDevice invalidDescriptionDevice(8004);
        const bool invalidDescriptionBound = invalidDescriptionGraph.BindTexture(invalidResource, wrongDescriptionTexture);
        const RenderGraph::ExecuteResult invalidDescriptionResult = invalidDescriptionGraph.Execute(invalidDescriptionDevice, invalidDescriptionGraph.Compile());

        return Expect(compiled.Success && foreignBound && !foreignResult.Success, "foreign resource binding is rejected by the exact device before execution")
            && Expect(mismatchBound && !mismatchResult.Success, "imported committed-state mismatch is rejected before execution")
            && Expect(!invalidDescriptionBound && !invalidDescriptionResult.Success, "description mismatch cannot become a physical graph binding")
            && Expect(callbacks == 0, "binding validation failures invoke no pass callback")
            && Expect(foreignDevice.BeginCount == 0 && mismatchDevice.BeginCount == 0 && invalidDescriptionDevice.BeginCount == 0,
                "binding validation failures begin no command recording")
            && Expect(foreignDevice.SubmitCount == 0 && mismatchDevice.SubmitCount == 0 && invalidDescriptionDevice.SubmitCount == 0,
                "binding validation failures submit no work");
    }

    bool TestRenderGraphExecutorStopsAfterCallbackFailure()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        const TextureDescription description = MakeExecutionTexture("failure", ResourceState::Common);
        const auto runFailure = [&](bool throws)
        {
            const u64 deviceId = throws ? 8102 : 8101;
            RenderGraph graph;
            const auto resource = graph.AddTexture(description,
                RenderGraph::ResourceLifetimeKind::Imported);
            const auto failing = graph.AddPass(throws ? "Throwing" : "Failing");
            const auto later = graph.AddPass("Later");
            graph.AddRead(failing, resource, ResourceState::Common, ShaderStage::Pixel);
            graph.AddRead(later, resource, ResourceState::Common, ShaderStage::Pixel);
            graph.AddDependency(failing, later);
            RenderGraphTestTexture texture(deviceId, description, ResourceState::Common);
            RenderGraphTestDevice device(deviceId);
            int failingCallbacks = 0;
            int laterCallbacks = 0;
            graph.SetPassCallback(failing,
                [&](RenderGraph::ExecutionContext&) -> bool
                {
                    ++failingCallbacks;
                    device.Events.push_back(throws
                        ? "callback:Throwing" : "callback:Failing");
                    if (throws)
                        throw std::runtime_error("expected RenderGraph callback failure");
                    return false;
                });
            graph.SetPassCallback(later,
                [&laterCallbacks](RenderGraph::ExecutionContext&)
                {
                    ++laterCallbacks;
                    return true;
                });
            const bool bound = graph.BindTexture(resource, texture);
            const RenderGraph::ExecuteResult result = graph.Execute(device, graph.Compile());
            const std::string label = throws ? "Throwing" : "Failing";
            const std::vector<std::string> expectedEvents {
                "marker-begin:" + label, "callback:" + label,
                "marker-end:" + label
            };
            return bound && !result.Success
                && result.Error.find(throws ? "threw an exception" : "callback failed")
                    != std::string::npos
                && failingCallbacks == 1 && laterCallbacks == 0
                && device.BeginCount == 1 && device.SubmitCount == 0
                && !result.Completion.IsValid()
                && device.CreatedCommandListNames == std::vector<std::string>({ label })
                && device.Events == expectedEvents;
        };

        RenderGraphTestDevice imbalanceDevice(8103);
        Scope<CommandList> imbalance = imbalanceDevice.CreateCommandList(
            QueueType::Graphics, "Marker imbalance");
        const bool imbalanceRejected = imbalance && imbalance->Begin()
            && (imbalance->BeginDebugMarker("Unbalanced"), true)
            && !imbalance->End();
        if (imbalance)
            imbalance->EndDebugMarker();
        const bool recovered = imbalance && imbalance->End();

        return Expect(runFailure(false),
                "false callback failure closes its exact marker and submits no suffix")
            && Expect(runFailure(true),
                "throwing callback failure closes its exact marker and submits no suffix")
            && Expect(imbalanceRejected && recovered,
                "the deterministic command-list fake rejects an unbalanced close and recovers only after marker balance");
    }

    bool TestRenderGraphExecutorOrdersBarriersAndRestrictsContext()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        RenderGraph graph;
        const TextureDescription colorDescription = MakeExecutionTexture("color");
        const BufferDescription bufferDescription = MakeExecutionBuffer("data");
        const TextureDescription hiddenDescription = MakeExecutionTexture("hidden");
        const auto color = graph.AddTexture(colorDescription, RenderGraph::ResourceLifetimeKind::Imported);
        const auto data = graph.AddBuffer(bufferDescription, RenderGraph::ResourceLifetimeKind::Imported);
        const auto hidden = graph.AddTexture(hiddenDescription, RenderGraph::ResourceLifetimeKind::Imported);
        const auto writer = graph.AddPass("Writer");
        const auto reader = graph.AddPass("Reader");
        graph.AddWrite(writer, color, ResourceState::RenderTarget);
        graph.AddWrite(writer, data, ResourceState::CopyDest);
        graph.AddRead(reader, color, ResourceState::CopySource, ShaderStage::Pixel);
        graph.AddRead(reader, data, ResourceState::CopySource, ShaderStage::Pixel);

        RenderGraphTestDevice device(8201);
        RenderGraphTestTexture colorTexture(8201, colorDescription, ResourceState::CopyDest);
        RenderGraphTestBuffer dataBuffer(8201, bufferDescription, ResourceState::CopyDest);
        RenderGraphTestTexture hiddenTexture(8201, hiddenDescription, ResourceState::CopyDest);
        bool restricted = false;
        bool acceptedPrefixVisible = false;
        graph.SetPassCallback(writer, [&](RenderGraph::ExecutionContext& context)
        {
            restricted = context.GetTexture(color) == &colorTexture && context.GetBuffer(data) == &dataBuffer
                && context.GetBuffer(color) == nullptr && context.GetTexture(data) == nullptr
                && context.GetTexture(hidden) == nullptr && context.GetBuffer(hidden) == nullptr;
            device.Events.push_back("callback:Writer");
            return restricted;
        });
        graph.SetPassCallback(reader, [&](RenderGraph::ExecutionContext&)
        {
            ResourceState textureState = ResourceState::Unknown;
            ResourceState bufferState = ResourceState::Unknown;
            acceptedPrefixVisible = device.QueryResourceState(&colorTexture, textureState) && textureState == ResourceState::RenderTarget
                && device.QueryResourceState(&dataBuffer, bufferState) && bufferState == ResourceState::CopyDest;
            device.Events.push_back("callback:Reader");
            return acceptedPrefixVisible;
        });
        const bool bound = graph.BindTexture(color, colorTexture) && graph.BindBuffer(data, dataBuffer) && graph.BindTexture(hidden, hiddenTexture);
        const RenderGraph::CompileResult compiled = graph.Compile();
        const RenderGraph::ExecuteResult result = graph.Execute(device, compiled);
        const std::vector<std::string> expectedEvents {
            "marker-begin:Writer", "texture:color:RenderTarget", "callback:Writer", "marker-end:Writer",
            "marker-begin:Reader", "texture:color:CopySource", "buffer:data:CopySource",
            "callback:Reader", "marker-end:Reader"
        };
        ResourceState finalTexture = ResourceState::Unknown;
        ResourceState finalBuffer = ResourceState::Unknown;
        const bool finalStates = device.QueryResourceState(&colorTexture, finalTexture) && finalTexture == ResourceState::CopySource
            && device.QueryResourceState(&dataBuffer, finalBuffer) && finalBuffer == ResourceState::CopySource;
        return Expect(bound && compiled.Success && compiled.Barriers.size() == 3 && result.Success, "compiled two-pass texture and buffer graph executes successfully")
            && Expect(restricted, "execution context rejects undeclared and wrong-kind resource access")
            && Expect(acceptedPrefixVisible, "each accepted pass publishes its prefix state before dependent recording")
            && Expect(device.Events == expectedEvents, "exact pass markers enclose barriers and callbacks in deterministic compiled order")
            && Expect(device.CreatedCommandListNames == std::vector<std::string>({ "Writer", "Reader" }),
                "each graph command list forwards its exact compiled pass name")
            && Expect(device.SubmitCount == 2 && result.Completions.size() == 2 && result.Completion.IsValid(), "successful execution submits each compiled pass deterministically")
            && Expect(finalStates, "successful submission publishes the compiled final texture and buffer states");
    }

    bool TestRenderGraphExecutorPoolExhaustionAndExactRetirement()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        RenderGraph graph;
        const TextureDescription description = MakeExecutionTexture("pool", ResourceState::Common);
        const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto pass = graph.AddPass("Use");
        graph.AddRead(pass, resource, ResourceState::Common, ShaderStage::Pixel);
        int callbacks = 0;
        graph.SetPassCallback(pass, [&callbacks](RenderGraph::ExecutionContext&) { ++callbacks; return true; });
        RenderGraphTestTexture texture(8301, description, ResourceState::Common);
        RenderGraphTestDevice device(8301);
        const bool bound = graph.BindTexture(resource, texture);
        const RenderGraph::CompileResult compiled = graph.Compile();
        const RenderGraph::ExecuteResult first = graph.Execute(device, compiled);
        const RenderGraph::ExecuteResult second = graph.Execute(device, compiled);
        const RenderGraph::ExecuteResult third = graph.Execute(device, compiled);
        const RenderGraph::ExecuteResult exhausted = graph.Execute(device, compiled);
        device.SetCompletion(second.Completion, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult reused = graph.Execute(device, compiled);

        RenderGraph completionFailureGraph;
        const auto completionResource = completionFailureGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto completionPass = completionFailureGraph.AddPass("Use");
        completionFailureGraph.AddRead(completionPass, completionResource, ResourceState::Common, ShaderStage::Pixel);
        int completionCallbacks = 0;
        completionFailureGraph.SetPassCallback(completionPass, [&completionCallbacks](RenderGraph::ExecutionContext&) { ++completionCallbacks; return true; });
        RenderGraphTestTexture completionTexture(8302, description, ResourceState::Common);
        RenderGraphTestDevice completionDevice(8302);
        completionFailureGraph.BindTexture(completionResource, completionTexture);
        const RenderGraph::CompileResult completionCompiled = completionFailureGraph.Compile();
        const RenderGraph::ExecuteResult completionFirst = completionFailureGraph.Execute(completionDevice, completionCompiled);
        completionDevice.SetCompletion(completionFirst.Completion, CompletionStatus::Failed);
        const RenderGraph::ExecuteResult completionFailed = completionFailureGraph.Execute(completionDevice, completionCompiled);

        RenderGraph perPassGraph;
        const auto perPassResource = perPassGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        int perPassCallbacks = 0;
        for (int index = 0; index < 4; ++index)
        {
            const auto perPass = perPassGraph.AddPass("PerPass" + std::to_string(index));
            perPassGraph.AddRead(perPass, perPassResource, ResourceState::Common, ShaderStage::Pixel);
            perPassGraph.SetPassCallback(perPass, [&perPassCallbacks](RenderGraph::ExecutionContext&) { ++perPassCallbacks; return true; });
        }
        RenderGraphTestTexture perPassTexture(8303, description, ResourceState::Common);
        RenderGraphTestDevice perPassDevice(8303);
        const bool perPassBound = perPassGraph.BindTexture(perPassResource, perPassTexture);
        const RenderGraph::CompileResult perPassCompiled = perPassGraph.Compile();
        const RenderGraph::ExecuteResult perPassFirst = perPassBound ? perPassGraph.Execute(perPassDevice, perPassCompiled) : RenderGraph::ExecuteResult {};
        const RenderGraph::ExecuteResult perPassSecond = perPassFirst.Success ? perPassGraph.Execute(perPassDevice, perPassCompiled) : RenderGraph::ExecuteResult {};
        const RenderGraph::ExecuteResult perPassThird = perPassSecond.Success ? perPassGraph.Execute(perPassDevice, perPassCompiled) : RenderGraph::ExecuteResult {};
        const RenderGraph::ExecuteResult perPassExhausted = perPassThird.Success ? perPassGraph.Execute(perPassDevice, perPassCompiled) : RenderGraph::ExecuteResult {};
        for (const CompletionToken& token : perPassSecond.Completions)
            perPassDevice.SetCompletion(token, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult perPassReused = !perPassExhausted.Success ? perPassGraph.Execute(perPassDevice, perPassCompiled) : RenderGraph::ExecuteResult {};
        const bool perPassContexts = perPassFirst.Success && perPassSecond.Success && perPassThird.Success
            && perPassFirst.Completions.size() == 4 && perPassSecond.Completions.size() == 4 && perPassThird.Completions.size() == 4
            && !perPassExhausted.Success && perPassExhausted.AcceptedPassCount == 0
            && perPassReused.Success && perPassReused.ReusedRetiredContext
            && perPassDevice.CreatedCommandListCount == 12 && perPassDevice.SubmitCount == 16 && perPassCallbacks == 16
            && perPassDevice.SubmittedCommandListIds.size() == 16
            && perPassDevice.SubmittedCommandListIds[0] != perPassDevice.SubmittedCommandListIds[1]
            && perPassDevice.SubmittedCommandListIds[1] != perPassDevice.SubmittedCommandListIds[2]
            && perPassDevice.SubmittedCommandListIds[2] != perPassDevice.SubmittedCommandListIds[3]
            && perPassDevice.SubmittedCommandListIds[4] != perPassDevice.SubmittedCommandListIds[5]
            && perPassDevice.SubmittedCommandListIds[5] != perPassDevice.SubmittedCommandListIds[6]
            && perPassDevice.SubmittedCommandListIds[6] != perPassDevice.SubmittedCommandListIds[7]
            && perPassDevice.SubmittedCommandListIds[12] == perPassDevice.SubmittedCommandListIds[4]
            && perPassDevice.SubmittedCommandListIds[13] == perPassDevice.SubmittedCommandListIds[5]
            && perPassDevice.SubmittedCommandListIds[14] == perPassDevice.SubmittedCommandListIds[6]
            && perPassDevice.SubmittedCommandListIds[15] == perPassDevice.SubmittedCommandListIds[7];

        return Expect(bound && first.Success && second.Success && third.Success, "three bounded recording contexts accept three in-flight submissions")
            && Expect(first.RecordingContextIndex == 0 && second.RecordingContextIndex == 1 && third.RecordingContextIndex == 2,
                "in-flight submissions occupy distinct bounded contexts")
            && Expect(!exhausted.Success && exhausted.Error.find("in flight") != std::string::npos, "fourth execution reports pool exhaustion")
            && Expect(device.CreatedCommandListCount == 3 && device.BeginCount == 4 && device.SubmitCount == 4 && callbacks == 4,
                "exhaustion records nothing and one later retired reuse records exactly once")
            && Expect(reused.Success && reused.ReusedRetiredContext && reused.RecordingContextIndex == second.RecordingContextIndex,
                "only the context guarded by the exact completed token is reused")
            && Expect(device.SubmittedCommandListIds.size() == 4 && device.SubmittedCommandListIds[3] == device.SubmittedCommandListIds[1],
                "retired reuse re-records the same command-list object")
            && Expect(completionFirst.Success && !completionFailed.Success && completionCallbacks == 1
                && completionDevice.BeginCount == 1 && completionDevice.SubmitCount == 1,
                "completion failure prevents later callbacks, recording, submission, and success")
            && Expect(perPassContexts,
                "four pass identities record while earlier tokens are incomplete, then only exact same-pass retired contexts reuse after the three-context bound");
    }

    bool TestRenderGraphTransientAllocationReuseAndExactRetirement()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        BufferDescription description = MakeExecutionBuffer("transient-pool");
        description.SizeBytes = 64;
        description.InitialState = ResourceState::CopyDest;
        RenderGraph graph;
        const auto first = graph.AddBuffer(description);
        const auto second = graph.AddBuffer(description);
        const auto firstPass = graph.AddPass("Transient First");
        const auto secondPass = graph.AddPass("Transient Second");
        graph.AddWrite(firstPass, first, ResourceState::CopyDest);
        graph.AddWrite(secondPass, second, ResourceState::CopyDest);
        Buffer* firstPhysical = nullptr;
        Buffer* secondPhysical = nullptr;
        graph.SetPassCallback(firstPass, [&](RenderGraph::ExecutionContext& context) { firstPhysical = context.GetBuffer(first); return firstPhysical != nullptr; });
        graph.SetPassCallback(secondPass, [&](RenderGraph::ExecutionContext& context) { secondPhysical = context.GetBuffer(second); return secondPhysical != nullptr; });
        RenderGraphTestDevice device(8501);
        const RenderGraph::CompileResult compiled = graph.Compile();
        const RenderGraph::ExecuteResult initial = graph.Execute(device, compiled);
        const bool lifetimeReuse = initial.Success && firstPhysical == secondPhysical
            && initial.TransientAllocationMode == CapabilityPath::NonAliasedGpuRetiredPool
            && initial.TransientResourceCount == 2 && initial.EstimatedTransientAllocatedBytes == 64 && initial.EstimatedTransientPooledBytes == 64;

        // Completing only the final token is insufficient: the pool records
        // every pass token that touched this physical allocation.
        device.SetCompletion(initial.Completion, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult incompleteReuse = graph.Execute(device, compiled);
        const bool blockedByExactToken = incompleteReuse.Success && incompleteReuse.EstimatedTransientAllocatedBytes == 64
            && incompleteReuse.ReusedRetiredTransientCount == 0 && incompleteReuse.EstimatedTransientPooledBytes == 128;
        for (const CompletionToken& token : initial.Completions)
            device.SetCompletion(token, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult retiredReuse = graph.Execute(device, compiled);
        const bool exactTokenRetired = retiredReuse.Success && retiredReuse.EstimatedTransientAllocatedBytes == 0
            && retiredReuse.ReusedRetiredTransientCount == 1 && retiredReuse.EstimatedTransientPooledBytes == 128;
        for (const CompletionToken& token : retiredReuse.Completions)
            device.SetCompletion(token, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult repeatedRetiredReuse = graph.Execute(device, compiled);
        const bool repeatedReuse = repeatedRetiredReuse.Success && repeatedRetiredReuse.EstimatedTransientAllocatedBytes == 0
            && repeatedRetiredReuse.ReusedRetiredTransientCount == 1 && repeatedRetiredReuse.EstimatedTransientPooledBytes == 128;
        return Expect(compiled.Success && lifetimeReuse, "transient lifetimes bind compatible sequential resources to one peak-cost physical allocation")
            && Expect(blockedByExactToken, "an incomplete exact transient completion token prevents physical resource reuse")
            && Expect(exactTokenRetired && repeatedReuse, "a transient physical resource becomes repeatedly reusable only after every exact token retires");
    }

    bool TestRenderGraphTransientAcceptedPrefixRetainsRetirement()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        const BufferDescription description = MakeExecutionBuffer("transient-accepted-prefix");
        RenderGraph graph;
        const auto resource = graph.AddBuffer(description);
        const auto accepted = graph.AddPass("Accepted transient pass");
        const auto failing = graph.AddPass("Failing suffix");
        graph.AddWrite(accepted, resource, ResourceState::CopyDest);
        graph.AddDependency(accepted, failing);
        std::vector<Buffer*> physicals;
        graph.SetPassCallback(accepted, [&](RenderGraph::ExecutionContext& context) { physicals.push_back(context.GetBuffer(resource)); return physicals.back() != nullptr; });
        graph.SetPassCallback(failing, [](RenderGraph::ExecutionContext&) { return false; });
        RenderGraphTestDevice device(8502);
        const RenderGraph::CompileResult compiled = graph.Compile();
        const RenderGraph::ExecuteResult firstFailure = graph.Execute(device, compiled);
        const RenderGraph::ExecuteResult blockedRetry = graph.Execute(device, compiled);
        const bool retainedPrefix = !firstFailure.Success && firstFailure.AcceptedPassCount == 1 && firstFailure.Completions.size() == 1
            && !blockedRetry.Success && blockedRetry.AcceptedPassCount == 1 && blockedRetry.EstimatedTransientAllocatedBytes == description.SizeBytes
            && blockedRetry.ReusedRetiredTransientCount == 0 && physicals.size() >= 2 && physicals[0] != physicals[1];
        device.SetCompletion(firstFailure.Completion, CompletionStatus::Complete);
        const RenderGraph::ExecuteResult retiredRetry = graph.Execute(device, compiled);
        const bool retiredReuse = !retiredRetry.Success && retiredRetry.AcceptedPassCount == 1
            && retiredRetry.EstimatedTransientAllocatedBytes == 0 && retiredRetry.ReusedRetiredTransientCount == 1
            && physicals.size() >= 3 && physicals[2] == physicals[0];
        return Expect(compiled.Success && retainedPrefix, "an accepted transient prefix retains its incomplete exact token after a later graph failure")
            && Expect(retiredReuse, "a failed accepted prefix transient allocation is reusable only after its exact token retires");
    }

    bool TestRenderGraphTransientLogicalTextureCost()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        TextureDescription rg32;
        rg32.DebugName = "logical-rg32";
        rg32.Extent = { 4, 4 };
        rg32.TextureFormat = Format::R32G32Float;
        rg32.Usage = TextureUsage::CopyDest;
        rg32.InitialState = ResourceState::CopyDest;
        rg32.MipLevels = 3;
        TextureDescription rgb32 = rg32;
        rgb32.DebugName = "logical-rgb32";
        rgb32.Extent = { 2, 1 };
        rgb32.TextureFormat = Format::R32G32B32Float;
        rgb32.MipLevels = 2;
        RenderGraph graph;
        const auto first = graph.AddTexture(rg32);
        const auto second = graph.AddTexture(rgb32);
        BufferDescription unusedDescription = MakeExecutionBuffer("unused-transient");
        graph.AddBuffer(unusedDescription);
        const auto firstPass = graph.AddPass("logical-rg32-pass");
        const auto secondPass = graph.AddPass("logical-rgb32-pass");
        graph.AddWrite(firstPass, first, ResourceState::CopyDest);
        graph.AddWrite(secondPass, second, ResourceState::CopyDest);
        graph.SetPassCallback(firstPass, [](RenderGraph::ExecutionContext& context) { return context.GetTexture({ 0 }) != nullptr; });
        graph.SetPassCallback(secondPass, [](RenderGraph::ExecutionContext& context) { return context.GetTexture({ 1 }) != nullptr; });
        RenderGraphTestDevice device(8503);
        const RenderGraph::ExecuteResult result = graph.Execute(device, graph.Compile());
        TextureDescription compressed = rg32;
        compressed.DebugName = "logical-bc7";
        compressed.Extent = { 7, 5 };
        compressed.TextureFormat = Format::BC7Unorm;
        compressed.MipLevels = 3;
        RenderGraph compressedGraph;
        const auto compressedTexture = compressedGraph.AddTexture(compressed);
        const auto compressedPass = compressedGraph.AddPass("logical-bc7-pass");
        compressedGraph.AddWrite(compressedPass, compressedTexture, ResourceState::CopyDest);
        compressedGraph.SetPassCallback(compressedPass, [compressedTexture](RenderGraph::ExecutionContext& context)
        {
            return context.GetTexture(compressedTexture) != nullptr;
        });
        RenderGraphTestDevice compressedDevice(8504);
        const RenderGraph::ExecuteResult compressedResult = compressedGraph.Execute(compressedDevice, compressedGraph.Compile());
        return Expect(result.Success && result.TransientResourceCount == 2 && result.EstimatedTransientAllocatedBytes == 204 && result.EstimatedTransientPooledBytes == 204,
            "unused transient declarations contribute no allocation or token failure while uncompressed texture estimates sum exact mip storage")
            && Expect(compressedResult.Success && compressedResult.TransientResourceCount == 1
                    && compressedResult.EstimatedTransientAllocatedBytes == 96 && compressedResult.EstimatedTransientPooledBytes == 96,
                "compressed transient texture estimates use block-aware storage for every mip");
    }

    bool TestRenderGraphExecutorCrossQueueOwnershipAndFallback()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        const TextureDescription textureDescription = MakeExecutionTexture("cross-texture", ResourceState::CopyDest);
        const BufferDescription firstBufferDescription = MakeExecutionBuffer("cross-buffer-a", ResourceState::CopyDest);
        const BufferDescription secondBufferDescription = MakeExecutionBuffer("cross-buffer-b", ResourceState::CopyDest);
        auto execute = [&](bool independent)
        {
            RenderGraph graph;
            const auto texture = graph.AddTexture(textureDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const auto firstBuffer = graph.AddBuffer(firstBufferDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const auto secondBuffer = graph.AddBuffer(secondBufferDescription, RenderGraph::ResourceLifetimeKind::Imported);
            const auto graphics = graph.AddPass("Graphics", QueueType::Graphics);
            const auto copy = graph.AddPass("Copy", QueueType::Copy);
            graph.AddWrite(graphics, texture, ResourceState::CopyDest);
            graph.AddWrite(graphics, firstBuffer, ResourceState::CopyDest);
            graph.AddWrite(graphics, secondBuffer, ResourceState::CopyDest);
            graph.AddRead(copy, texture, ResourceState::CopySource, ShaderStage::Compute);
            graph.AddRead(copy, firstBuffer, ResourceState::CopySource, ShaderStage::Compute);
            graph.AddRead(copy, secondBuffer, ResourceState::CopySource, ShaderStage::Compute);
            RenderGraphTestDevice device(8401 + independent, false, independent);
            int callbacks = 0;
            graph.SetPassCallback(graphics, [&](RenderGraph::ExecutionContext&) { ++callbacks; device.Events.push_back("callback:Graphics"); return true; });
            graph.SetPassCallback(copy, [&](RenderGraph::ExecutionContext&) { ++callbacks; device.Events.push_back("callback:Copy"); return true; });
            RenderGraphTestTexture physicalTexture(8401 + independent, textureDescription, ResourceState::CopyDest);
            RenderGraphTestBuffer firstPhysicalBuffer(8401 + independent, firstBufferDescription, ResourceState::CopyDest);
            RenderGraphTestBuffer secondPhysicalBuffer(8401 + independent, secondBufferDescription, ResourceState::CopyDest);
            const bool bound = graph.BindTexture(texture, physicalTexture) && graph.BindBuffer(firstBuffer, firstPhysicalBuffer)
                && graph.BindBuffer(secondBuffer, secondPhysicalBuffer);
            const RenderGraph::ExecuteResult result = bound ? graph.Execute(device, graph.Compile()) : RenderGraph::ExecuteResult {};
            QueueType textureOwner = QueueType::Graphics, firstBufferOwner = QueueType::Graphics, secondBufferOwner = QueueType::Graphics;
            ResourceState textureState = ResourceState::Unknown, firstBufferState = ResourceState::Unknown, secondBufferState = ResourceState::Unknown;
            const bool owners = device.QueryTextureQueueOwner(&physicalTexture, textureOwner)
                && device.QueryBufferQueueOwner(&firstPhysicalBuffer, firstBufferOwner)
                && device.QueryBufferQueueOwner(&secondPhysicalBuffer, secondBufferOwner)
                && device.QueryResourceState(&physicalTexture, textureState)
                && device.QueryResourceState(&firstPhysicalBuffer, firstBufferState)
                && device.QueryResourceState(&secondPhysicalBuffer, secondBufferState);
            const std::vector<std::string> expectedEvents = independent
                ? std::vector<std::string> {
                    "marker-begin:Graphics", "callback:Graphics",
                    "texture-release:cross-texture", "buffer-release:cross-buffer-a",
                    "buffer-release:cross-buffer-b", "marker-end:Graphics",
                    "marker-begin:Copy", "texture-acquire:cross-texture",
                    "buffer-acquire:cross-buffer-a", "buffer-acquire:cross-buffer-b",
                    "callback:Copy", "marker-end:Copy" }
                : std::vector<std::string> {
                    "marker-begin:Graphics", "callback:Graphics", "marker-end:Graphics",
                    "marker-begin:Copy", "texture:cross-texture:CopySource",
                    "buffer:cross-buffer-a:CopySource", "buffer:cross-buffer-b:CopySource",
                    "callback:Copy", "marker-end:Copy" };
            return Expect(result.Success && result.AcceptedPassCount == 2 && result.Completions.size() == 2 && callbacks == 2,
                    independent ? "independent graphics-to-copy graph accepts both queue submissions" : "graphics fallback graph accepts both ordered submissions")
                && Expect(device.GpuWaitDependencyCount == (independent ? 1 : 0) && device.ElidedDependencyCount == (independent ? 0 : 1),
                    "resolved queue topology selects GPU wait only for an independent effective queue")
                && Expect(owners && textureOwner == (independent ? QueueType::Copy : QueueType::Graphics)
                    && firstBufferOwner == (independent ? QueueType::Copy : QueueType::Graphics)
                    && secondBufferOwner == (independent ? QueueType::Copy : QueueType::Graphics)
                    && textureState == ResourceState::CopySource && firstBufferState == ResourceState::CopySource
                    && secondBufferState == ResourceState::CopySource,
                    "texture and both buffers publish the exact accepted acquire state and owner")
                && Expect(independent ? device.DependencyOrder.size() == 1
                        && device.PublishedBufferOwnershipOperations.size() == 4
                        && device.PublishedTextureOwnershipOperations.size() == 2
                        && device.PublishedBufferOwnershipOperations[0] == &firstPhysicalBuffer
                        && device.PublishedBufferOwnershipOperations[1] == &secondPhysicalBuffer
                        && device.PublishedBufferOwnershipOperations[2] == &firstPhysicalBuffer
                        && device.PublishedBufferOwnershipOperations[3] == &secondPhysicalBuffer
                        && device.PublishedTextureOwnershipOperations[0] == &physicalTexture
                        && device.PublishedTextureOwnershipOperations[1] == &physicalTexture
                    : device.PublishedBufferOwnershipOperations.empty() && device.PublishedTextureOwnershipOperations.empty(),
                    "cross-queue releases and acquires publish in recorded order with one deduplicated producer token")
                && Expect(device.CreatedCommandListNames == std::vector<std::string>({ "Graphics", "Copy" })
                        && device.Events == expectedEvents,
                    "exact pass markers enclose callbacks, barriers, releases, and acquires before command-list close");
        };
        RenderGraphTestDevice invalidDevice(8403, false, true);
        RenderGraphTestBuffer firstInvalidBuffer(8403, firstBufferDescription, ResourceState::CopyDest);
        RenderGraphTestBuffer secondInvalidBuffer(8403, secondBufferDescription, ResourceState::CopyDest);
        Engine::Scope<CommandList> invalidList = invalidDevice.CreateCommandList(QueueType::Graphics, "invalid-ownership-batch");
        const bool recordedInvalidBatch = invalidList && invalidList->Begin()
            && invalidList->ReleaseBufferOwnership({ &firstInvalidBuffer, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource })
            && invalidList->ReleaseBufferOwnership({ &secondInvalidBuffer, QueueType::Copy, QueueType::Graphics, ResourceState::CopyDest, ResourceState::CopySource })
            && invalidList->End();
        ResourceState firstInvalidState = ResourceState::Unknown, secondInvalidState = ResourceState::Unknown;
        const bool noPartialPublication = recordedInvalidBatch && !invalidDevice.Submit(*invalidList).IsValid()
            && invalidDevice.NativeSubmissionCount == 0 && invalidDevice.PublishedBufferOwnershipOperations.empty()
            && invalidDevice.QueryResourceState(&firstInvalidBuffer, firstInvalidState)
            && invalidDevice.QueryResourceState(&secondInvalidBuffer, secondInvalidState)
            && firstInvalidState == ResourceState::CopyDest && secondInvalidState == ResourceState::CopyDest;
        return execute(true) && execute(false)
            && Expect(noPartialPublication, "one invalid ownership operation rejects the complete batch before native acceptance or publication");
    }

    bool TestRenderGraphExecutorRejectsMissingProducerTokenBeforeConsumer()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        const TextureDescription description = MakeExecutionTexture("missing-producer", ResourceState::Common);
        RenderGraph graph;
        const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto prefix = graph.AddPass("Prefix");
        const auto consumer = graph.AddPass("Consumer");
        const auto absentProducer = graph.AddPass("AbsentProducer");
        graph.AddRead(prefix, resource, ResourceState::Common, ShaderStage::Pixel);
        graph.AddRead(consumer, resource, ResourceState::Common, ShaderStage::Pixel);
        graph.AddRead(absentProducer, resource, ResourceState::Common, ShaderStage::Pixel);
        graph.AddDependency(prefix, consumer);
        int prefixCallbacks = 0, consumerCallbacks = 0, absentCallbacks = 0;
        graph.SetPassCallback(prefix, [&prefixCallbacks](RenderGraph::ExecutionContext&) { ++prefixCallbacks; return true; });
        graph.SetPassCallback(consumer, [&consumerCallbacks](RenderGraph::ExecutionContext&) { ++consumerCallbacks; return true; });
        graph.SetPassCallback(absentProducer, [&absentCallbacks](RenderGraph::ExecutionContext&) { ++absentCallbacks; return true; });
        RenderGraph::CompileResult compiled = graph.Compile();
        compiled.Dependencies.push_back({ absentProducer, consumer, resource });
        RenderGraphTestTexture texture(8404, description, ResourceState::Common);
        RenderGraphTestDevice device(8404);
        const bool bound = graph.BindTexture(resource, texture);
        const RenderGraph::ExecuteResult result = bound ? graph.Execute(device, compiled) : RenderGraph::ExecuteResult {};
        ResourceState observed = ResourceState::Unknown;
        return Expect(compiled.Success && !result.Success && result.Error.find("no accepted producer token") != std::string::npos,
                "a declared dependency without an accepted producer token fails before the consumer")
            && Expect(prefixCallbacks == 1 && consumerCallbacks == 0 && absentCallbacks == 0,
                "missing producer-token failure invokes neither consumer nor later callback")
            && Expect(result.AcceptedPassCount == 1 && result.Completions.size() == 1 && device.SubmitCount == 1
                && device.QueryResourceState(&texture, observed) && observed == ResourceState::Common,
                "missing producer-token failure preserves the already accepted prefix without later submission");
    }

    bool TestRenderGraphWorkerRecordingContract()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        JobSystem& jobs = JobSystem::Get();
        if (!jobs.IsRunning()) jobs.Initialize(2);
        const u32 caller = jobs.GetCurrentWorkerIndex();
        const TextureDescription description = MakeExecutionTexture("worker-recording", ResourceState::Common);
        const auto hasExactMarkerPairs = [](const RenderGraphTestDevice& device,
            const std::vector<std::string>& labels)
        {
            for (const std::string& label : labels)
            {
                if (std::count(device.Events.begin(), device.Events.end(),
                        "marker-begin:" + label) != 1
                    || std::count(device.Events.begin(), device.Events.end(),
                        "marker-end:" + label) != 1)
                    return false;
            }
            return true;
        };

        RenderGraph defaultGraph;
        const auto defaultResource = defaultGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto defaultPass = defaultGraph.AddPass("Default caller affine");
        defaultGraph.AddRead(defaultPass, defaultResource, ResourceState::Common, ShaderStage::Pixel);
        u32 defaultWorker = 0;
        defaultGraph.SetPassCallback(defaultPass, [&](RenderGraph::ExecutionContext&) { defaultWorker = jobs.GetCurrentWorkerIndex(); return true; });
        RenderGraphTestDevice defaultDevice(8601);
        RenderGraphTestTexture defaultTexture(8601, description, ResourceState::Common);
        const auto defaultResult = defaultGraph.BindTexture(defaultResource, defaultTexture)
            ? defaultGraph.Execute(defaultDevice, defaultGraph.Compile()) : RenderGraph::ExecuteResult {};

        RenderGraph overlapGraph;
        const auto firstResource = overlapGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        TextureDescription secondDescription = description; secondDescription.DebugName = "worker-recording-second";
        const auto secondResource = overlapGraph.AddTexture(secondDescription, RenderGraph::ResourceLifetimeKind::Imported);
        const auto first = overlapGraph.AddPass("Eligible independent first");
        const auto second = overlapGraph.AddPass("Eligible independent second");
        overlapGraph.AddRead(first, firstResource, ResourceState::Common, ShaderStage::Pixel);
        overlapGraph.AddRead(second, secondResource, ResourceState::Common, ShaderStage::Pixel);
        overlapGraph.SetPassWorkerRecordingEligible(first);
        overlapGraph.SetPassWorkerRecordingEligible(second);
        std::mutex overlapMutex;
        std::condition_variable overlapReady;
        u32 entered = 0;
        bool overlapObservedByCallbacks = false;
        const auto overlapCallback = [&](RenderGraph::ExecutionContext&)
        {
            std::unique_lock lock(overlapMutex);
            ++entered;
            overlapReady.notify_all();
            overlapObservedByCallbacks = overlapReady.wait_for(lock, SpiralTests::kHangGuard, [&]() { return entered == 2; });
            return overlapObservedByCallbacks && jobs.GetCurrentWorkerIndex() != kInvalidJobWorkerIndex;
        };
        overlapGraph.SetPassCallback(first, overlapCallback);
        overlapGraph.SetPassCallback(second, overlapCallback);
        RenderGraphTestDevice overlapDevice(8602);
        RenderGraphTestTexture firstTexture(8602, description, ResourceState::Common);
        RenderGraphTestTexture secondTexture(8602, secondDescription, ResourceState::Common);
        const auto overlapResult = overlapGraph.BindTexture(firstResource, firstTexture) && overlapGraph.BindTexture(secondResource, secondTexture)
            ? overlapGraph.Execute(overlapDevice, overlapGraph.Compile()) : RenderGraph::ExecuteResult {};

        RenderGraph inlineGraph;
        const auto inlineResource = inlineGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto inlinePass = inlineGraph.AddPass("Eligible inline");
        inlineGraph.AddRead(inlinePass, inlineResource, ResourceState::Common, ShaderStage::Pixel);
        inlineGraph.SetPassWorkerRecordingEligible(inlinePass);
        u32 inlineWorker = 0;
        inlineGraph.SetPassCallback(inlinePass, [&](RenderGraph::ExecutionContext&) { inlineWorker = jobs.GetCurrentWorkerIndex(); return true; });
        RenderGraphTestDevice inlineDevice(8603);
        RenderGraphTestTexture inlineTexture(8603, description, ResourceState::Common);
        RenderGraph::ExecuteOptions inlineOptions; inlineOptions.RecordingMode = FrameTaskExecutionMode::DeterministicSingleThread;
        const auto inlineResult = inlineGraph.BindTexture(inlineResource, inlineTexture)
            ? inlineGraph.Execute(inlineDevice, inlineGraph.Compile(), inlineOptions) : RenderGraph::ExecuteResult {};

        RenderGraph dependencyGraph;
        const auto dependencyResource = dependencyGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto producer = dependencyGraph.AddPass("Eligible producer");
        const auto consumer = dependencyGraph.AddPass("Eligible same effective consumer");
        dependencyGraph.AddRead(producer, dependencyResource, ResourceState::Common, ShaderStage::Pixel);
        dependencyGraph.AddRead(consumer, dependencyResource, ResourceState::Common, ShaderStage::Pixel);
        dependencyGraph.AddDependency(producer, consumer);
        dependencyGraph.SetPassWorkerRecordingEligible(producer);
        dependencyGraph.SetPassWorkerRecordingEligible(consumer);
        dependencyGraph.SetPassCallback(producer, [](RenderGraph::ExecutionContext&) { return true; });
        dependencyGraph.SetPassCallback(consumer, [](RenderGraph::ExecutionContext&) { return true; });
        RenderGraphTestDevice dependencyDevice(8604);
        RenderGraphTestTexture dependencyTexture(8604, description, ResourceState::Common);
        const auto dependencyResult = dependencyGraph.BindTexture(dependencyResource, dependencyTexture)
            ? dependencyGraph.Execute(dependencyDevice, dependencyGraph.Compile()) : RenderGraph::ExecuteResult {};

        RenderGraph crossQueueGraph;
        const auto crossQueueResource = crossQueueGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto graphics = crossQueueGraph.AddPass("Caller graphics", QueueType::Graphics);
        const auto copy = crossQueueGraph.AddPass("Deferred acquire", QueueType::Copy);
        crossQueueGraph.AddWrite(graphics, crossQueueResource, ResourceState::CopyDest);
        crossQueueGraph.AddRead(copy, crossQueueResource, ResourceState::CopySource, ShaderStage::Compute);
        crossQueueGraph.SetPassWorkerRecordingEligible(copy);
        u32 acquireWorker = 0;
        crossQueueGraph.SetPassCallback(graphics, [](RenderGraph::ExecutionContext&) { return true; });
        crossQueueGraph.SetPassCallback(copy, [&](RenderGraph::ExecutionContext&) { acquireWorker = jobs.GetCurrentWorkerIndex(); return true; });
        RenderGraphTestDevice crossQueueDevice(8605, false, true);
        RenderGraphTestTexture crossQueueTexture(8605, description, ResourceState::Common);
        const auto crossQueueResult = crossQueueGraph.BindTexture(crossQueueResource, crossQueueTexture)
            ? crossQueueGraph.Execute(crossQueueDevice, crossQueueGraph.Compile()) : RenderGraph::ExecuteResult {};

        // Model a competing accepted recording changing the wrapper state
        // after this eligible list was closed but before its deterministic
        // submission turn. The command-list-local expected-before value must
        // reject the stale list without publishing its destination state.
        RenderGraph mismatchGraph;
        const auto mismatchResource = mismatchGraph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
        const auto mismatchPass = mismatchGraph.AddPass("Eligible stale expected-before");
        mismatchGraph.AddWrite(mismatchPass, mismatchResource, ResourceState::CopyDest);
        mismatchGraph.SetPassWorkerRecordingEligible(mismatchPass);
        RenderGraphTestDevice mismatchDevice(8608);
        RenderGraphTestTexture mismatchTexture(8608, description, ResourceState::Common);
        mismatchGraph.SetPassCallback(mismatchPass, [&](RenderGraph::ExecutionContext&) { mismatchTexture.SetState(ResourceState::CopySource); return true; });
        const auto mismatchResult = mismatchGraph.BindTexture(mismatchResource, mismatchTexture)
            ? mismatchGraph.Execute(mismatchDevice, mismatchGraph.Compile()) : RenderGraph::ExecuteResult {};

        const auto testFailure = [&](bool throws)
        {
            RenderGraph graph;
            const auto resource = graph.AddTexture(description, RenderGraph::ResourceLifetimeKind::Imported);
            const auto prefix = graph.AddPass("Eligible prefix");
            const auto failing = graph.AddPass("Eligible failure");
            const auto suffix = graph.AddPass("Eligible suffix");
            graph.AddRead(prefix, resource, ResourceState::Common, ShaderStage::Pixel);
            graph.AddRead(failing, resource, ResourceState::Common, ShaderStage::Pixel);
            graph.AddRead(suffix, resource, ResourceState::Common, ShaderStage::Pixel);
            graph.AddDependency(prefix, failing); graph.AddDependency(failing, suffix);
            graph.SetPassWorkerRecordingEligible(prefix); graph.SetPassWorkerRecordingEligible(failing); graph.SetPassWorkerRecordingEligible(suffix);
            int prefixCallbacks = 0, suffixCallbacks = 0;
            graph.SetPassCallback(prefix, [&](RenderGraph::ExecutionContext&) { ++prefixCallbacks; return true; });
            graph.SetPassCallback(failing, [throws](RenderGraph::ExecutionContext&) -> bool { if (throws) throw std::runtime_error("expected worker failure"); return false; });
            graph.SetPassCallback(suffix, [&](RenderGraph::ExecutionContext&) { ++suffixCallbacks; return true; });
            RenderGraphTestDevice device(throws ? 8607 : 8606);
            RenderGraphTestTexture texture(throws ? 8607 : 8606, description, ResourceState::Common);
            const auto result = graph.BindTexture(resource, texture) ? graph.Execute(device, graph.Compile()) : RenderGraph::ExecuteResult {};
            // Eligible dependent callbacks may pre-record before the compiled
            // submission stage observes the failure. Their closed contexts
            // must still be discarded: only the accepted prefix publishes a
            // token or wrapper state.
            return !result.Success && result.AcceptedPassCount == 1 && result.Completions.size() == 1
                && prefixCallbacks == 1 && suffixCallbacks == 1 && device.SubmitCount == 1
                && device.CreatedCommandListCount == 3
                && device.CreatedCommandListNames == std::vector<std::string>({
                    "Eligible prefix", "Eligible failure", "Eligible suffix" })
                && hasExactMarkerPairs(device, { "Eligible prefix",
                    "Eligible failure", "Eligible suffix" });
        };

        const bool workerMarkers = overlapDevice.CreatedCommandListNames
                == std::vector<std::string>({ "Eligible independent first",
                    "Eligible independent second" })
            && hasExactMarkerPairs(overlapDevice, { "Eligible independent first",
                "Eligible independent second" })
            && dependencyDevice.CreatedCommandListNames
                == std::vector<std::string>({ "Eligible producer",
                    "Eligible same effective consumer" })
            && hasExactMarkerPairs(dependencyDevice, { "Eligible producer",
                "Eligible same effective consumer" });

        return Expect(defaultResult.Success && defaultResult.WorkerRecordedPassCount == 0 && defaultWorker == caller,
                "callbacks remain caller-affine unless the pass explicitly opts into worker recording")
            && Expect(overlapResult.Success && overlapResult.WorkerRecordedPassCount == 2 && overlapResult.WorkerRecordingOverlapObserved && overlapObservedByCallbacks,
                "two independent explicitly eligible recordings overlap on bounded worker tasks")
            && Expect(inlineResult.Success && inlineResult.WorkerRecordedPassCount == 1 && !inlineResult.WorkerRecordingOverlapObserved
                && inlineWorker == caller, "deterministic single-thread recording executes the same eligible callback inline")
            && Expect(dependencyResult.Success && dependencyResult.WorkerRecordedPassCount == 2 && dependencyResult.AcceptedPassCount == 2
                && dependencyDevice.SubmittedCommandListIds.size() == 2 && dependencyDevice.DependencyOrder.size() == 1
                && dependencyDevice.DependencyOrder[0].DeviceId == dependencyResult.Completions[0].DeviceId
                && dependencyDevice.DependencyOrder[0].SubmissionId == dependencyResult.Completions[0].SubmissionId
                && dependencyDevice.ElidedDependencyCount == 1,
                "same-effective eligible dependent recording submits in compiled order with its exact producer token")
            && Expect(crossQueueResult.Success && crossQueueResult.WorkerRecordedPassCount == 0 && acquireWorker == caller
                && crossQueueDevice.GpuWaitDependencyCount == 1, "token-dependent cross-queue acquire remains caller-recorded until its producer submits")
            && Expect(!mismatchResult.Success && mismatchResult.AcceptedPassCount == 0 && mismatchDevice.SubmitCount == 0
                && mismatchTexture.GetState() == ResourceState::CopySource,
                "a stale expected-before state rejects submission without publishing the recorded destination")
            && Expect(workerMarkers,
                "worker-recorded command lists forward exact pass names and balance one marker pair per pass")
            && Expect(testFailure(false) && testFailure(true), "later false and throwing pre-recorded callbacks submit only the earlier prefix and discard suffix contexts");
    }

    class OwnershipTestBuffer final : public Engine::RHI::Buffer
    {
    public:
        explicit OwnershipTestBuffer(Engine::u64 ownerId,
            Engine::RHI::ResourceState state = Engine::RHI::ResourceState::CopyDest,
            Engine::RHI::BufferDescription description = {})
            : m_Description(std::move(description)), m_OwnerId(ownerId), m_State(state) {}
        const Engine::RHI::BufferDescription& GetDescription() const override { return m_Description; }
        void* Map() override { return nullptr; }
        void Unmap() override {}
        Engine::u64 OwnerId() const { return m_OwnerId; }
        Engine::RHI::ResourceState State() const { return m_State; }
    private:
        Engine::RHI::BufferDescription m_Description;
        Engine::u64 m_OwnerId;
        Engine::RHI::ResourceState m_State;
    };

    class OwnershipTestTexture final : public Engine::RHI::Texture
    {
    public:
        explicit OwnershipTestTexture(Engine::u64 ownerId, Engine::RHI::ResourceState state = Engine::RHI::ResourceState::CopyDest,
            Engine::RHI::TextureDescription description = {}, Engine::Ref<Engine::u32> destructionCount = {})
            : m_Description(std::move(description)), m_OwnerId(ownerId), m_State(state), m_DestructionCount(std::move(destructionCount)) {}
        ~OwnershipTestTexture() override { if (m_DestructionCount) ++*m_DestructionCount; }
        const Engine::RHI::TextureDescription& GetDescription() const override { return m_Description; }
        Engine::u64 OwnerId() const { return m_OwnerId; }
        Engine::RHI::ResourceState State() const { return m_State; }
    private:
        Engine::RHI::TextureDescription m_Description;
        Engine::u64 m_OwnerId;
        Engine::RHI::ResourceState m_State;
        Engine::Ref<Engine::u32> m_DestructionCount;
    };

    class ForeignOwnershipTestBuffer final : public Engine::RHI::Buffer
    {
    public:
        const Engine::RHI::BufferDescription& GetDescription() const override { return m_Description; }
        void* Map() override { return nullptr; }
        void Unmap() override {}
    private:
        Engine::RHI::BufferDescription m_Description;
    };

    class OwnershipTestDevice : public Engine::RHI::Device
    {
    public:
        explicit OwnershipTestDevice(Engine::u64 ownerId,
            Engine::u32 maximumTextureTableCapacity = Engine::RHI::kMaximumReadOnlyTextureTableCapacity)
            : m_OwnerId(ownerId)
        {
            m_Capabilities.MaximumReadOnlyTextureTableCapacity = maximumTextureTableCapacity;
        }
        const Engine::RHI::DeviceDescription& GetDescription() const override { return m_Description; }
        const Engine::RHI::DeviceCapabilities& GetCapabilities() const override { return m_Capabilities; }
        Engine::Scope<Engine::RHI::Buffer> CreateBuffer(const Engine::RHI::BufferDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Texture> CreateTexture(const Engine::RHI::TextureDescription&) override { return nullptr; }
        bool OwnsResource(const Engine::RHI::Buffer* resource) const override { const auto* buffer = dynamic_cast<const OwnershipTestBuffer*>(resource); return buffer && buffer->OwnerId() == m_OwnerId; }
        bool OwnsResource(const Engine::RHI::Texture* resource) const override { const auto* texture = dynamic_cast<const OwnershipTestTexture*>(resource); return texture && texture->OwnerId() == m_OwnerId; }
        bool QueryResourceState(const Engine::RHI::Buffer* resource, Engine::RHI::ResourceState& state) const override
        {
            const auto* buffer = dynamic_cast<const OwnershipTestBuffer*>(resource);
            if (!buffer || !OwnsResource(resource) || buffer->State() == Engine::RHI::ResourceState::Unknown) return false;
            state = buffer->State();
            return true;
        }
        bool QueryResourceState(const Engine::RHI::Texture* resource, Engine::RHI::ResourceState& state) const override
        {
            const auto* texture = dynamic_cast<const OwnershipTestTexture*>(resource);
            if (!texture || !OwnsResource(resource) || texture->State() == Engine::RHI::ResourceState::Unknown) return false;
            state = texture->State();
            return true;
        }
        Engine::Scope<Engine::RHI::Shader> CreateShader(const Engine::RHI::ShaderDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::Pipeline> CreatePipeline(const Engine::RHI::PipelineDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::QueryPool> CreateQueryPool(const Engine::RHI::QueryPoolDescription&) override { return nullptr; }
        Engine::Scope<Engine::RHI::CommandList> CreateCommandList(Engine::RHI::QueueType, std::string_view) override { return nullptr; }
        bool UploadBuffer(Engine::RHI::Buffer&, const void*, Engine::u64, Engine::u64) override { return false; }
        bool ReadbackTexture(Engine::RHI::Texture&, Engine::RHI::TextureReadback&) override { return false; }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList&) override { return {}; }
        Engine::RHI::CompletionStatus QueryCompletion(const Engine::RHI::CompletionToken& token) override
        {
            if (token.DeviceId != m_OwnerId) return Engine::RHI::CompletionStatus::Invalid;
            const auto found = m_Completions.find(token.SubmissionId);
            return found == m_Completions.end() ? Engine::RHI::CompletionStatus::Invalid : found->second;
        }
        void SetCompletion(Engine::RHI::CompletionToken token, Engine::RHI::CompletionStatus status)
        {
            if (token.DeviceId == m_OwnerId) m_Completions[token.SubmissionId] = status;
        }
        bool WaitForCompletion(const Engine::RHI::CompletionToken&, Engine::u32) override { return false; }
        bool SubmitAndWait(Engine::RHI::CommandList&) override { return false; }
        void WaitIdle() override {}
    private:
        Engine::RHI::DeviceDescription m_Description;
        Engine::RHI::DeviceCapabilities m_Capabilities;
        Engine::u64 m_OwnerId;
        std::unordered_map<Engine::u64, Engine::RHI::CompletionStatus> m_Completions;
    };

    class SampledTextureTableTestPipeline final : public Engine::RHI::Pipeline
    {
    public:
        explicit SampledTextureTableTestPipeline(Engine::RHI::PipelineDescription description)
            : m_Description(std::move(description)) {}
        const Engine::RHI::PipelineDescription& GetDescription() const override { return m_Description; }
    private:
        Engine::RHI::PipelineDescription m_Description;
    };

    class SampledTextureTableTestShader final : public Engine::RHI::Shader
    {
    public:
        explicit SampledTextureTableTestShader(Engine::RHI::ShaderDescription description)
            : m_Description(std::move(description)) {}
        const Engine::RHI::ShaderDescription& GetDescription() const override { return m_Description; }
    private:
        Engine::RHI::ShaderDescription m_Description;
    };

    class SampledTextureTableTestCommandList final : public Engine::RHI::CommandList
    {
    public:
        explicit SampledTextureTableTestCommandList(Engine::RHI::Device& device) : m_Device(device) {}
        Engine::RHI::QueueType GetQueueType() const override { return Engine::RHI::QueueType::Graphics; }
        bool Begin() override { if (m_Recording) return false; m_Recording = true; m_Closed = false; m_Pipeline = nullptr; m_Table = nullptr; m_FixedTexture = nullptr; m_StructuredBuffer = nullptr; m_RetainedFixedTextures.clear(); m_RetainedStructuredBuffers.clear(); m_VertexBound = false; return true; }
        bool End() override { if (!m_Recording) return false; m_Recording = false; m_Closed = true; return true; }
        void BeginDebugMarker(std::string_view) override {}
        void EndDebugMarker() override {}
        bool BindViewportOutputs(Engine::RHI::Texture&, Engine::RHI::Texture*) override { return false; }
        bool ClearViewportOutputs(const Engine::RHI::ViewportClear&) override { return false; }
        bool TransitionTexture(Engine::RHI::Texture&, Engine::RHI::ResourceState) override { return false; }
        bool TransitionBuffer(Engine::RHI::Buffer&, Engine::RHI::ResourceState) override { return false; }
        void SetGraphicsPipeline(Engine::RHI::Pipeline& pipeline) override
        {
            m_Pipeline = m_Recording && Engine::RHI::IsValidVertexInputLayout(pipeline.GetDescription()) ? &pipeline : nullptr;
            m_Table = nullptr;
            m_FixedTexture = nullptr;
            m_StructuredBuffer = nullptr;
            m_VertexBound = m_Pipeline && m_Pipeline->GetDescription().VertexInputs.empty();
        }
        void SetGraphicsConstantBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        bool BindGraphicsSampledTextureTable(Engine::RHI::TextureBindingTable& table) override
        {
            if (!m_Recording || !m_Pipeline || !m_Pipeline->GetDescription().SampledTextureTable
                || !Engine::RHI::IsValidSampledTextureTableBinding(*m_Pipeline->GetDescription().SampledTextureTable,
                    m_Pipeline->GetDescription().ConstantBufferBindings)
                || !Engine::RHI::HasValidSampledTextureTableReflection(*m_Pipeline->GetDescription().SampledTextureTable,
                    m_Pipeline->GetDescription().VertexShader, m_Pipeline->GetDescription().PixelShader)
                || m_Pipeline->GetDescription().SampledTextureTable->Capacity != table.GetCapacity()
                || !table.IsOwnedBy(m_Device)) return false;
            m_Table = &table;
            return true;
        }
        bool BindGraphicsSampledTextures(std::span<Engine::RHI::Texture* const> textures) override
        {
            m_FixedTexture = nullptr;
            if (!m_Recording || !m_Pipeline || textures.empty()
                || !m_Pipeline->GetDescription().FixedSampledTexture
                || textures.size() != m_Pipeline->GetDescription().FixedSampledTexture->TextureCount)
                return false;
            Engine::RHI::Texture& texture = *textures.front();
            Engine::RHI::ResourceState state = Engine::RHI::ResourceState::Unknown;
            if (!m_Recording || !m_Pipeline
                || !Engine::RHI::IsValidFixedSampledTexturePipeline(m_Pipeline->GetDescription())
                || (m_Pipeline->GetDescription().SampledTextureTable && !m_Table)
                || !m_Device.OwnsResource(&texture)
                || !m_Device.QueryResourceState(&texture, state)
                || state != Engine::RHI::ResourceState::ShaderResource
                || (static_cast<Engine::u32>(texture.GetDescription().Usage)
                    & static_cast<Engine::u32>(Engine::RHI::TextureUsage::ShaderResource)) == 0)
                return false;
            m_FixedTexture = &texture;
            m_RetainedFixedTextures.push_back(&texture);
            return true;
        }
        bool BindGraphicsReadOnlyStructuredBuffer(Engine::RHI::Buffer& buffer) override
        {
            m_StructuredBuffer = nullptr;
            Engine::RHI::ResourceState state = Engine::RHI::ResourceState::Unknown;
            if (!m_Recording || !m_Pipeline
                || !m_Pipeline->GetDescription().FixedReadOnlyStructuredBuffer
                || !Engine::RHI::IsValidFixedReadOnlyStructuredBufferPipeline(
                    m_Pipeline->GetDescription())
                || !m_Device.OwnsResource(&buffer)
                || !m_Device.QueryResourceState(&buffer, state)
                || state != Engine::RHI::ResourceState::ShaderResource
                || !Engine::RHI::IsFixedReadOnlyStructuredBufferDescription(
                    buffer.GetDescription()))
                return false;
            m_StructuredBuffer = &buffer;
            if (std::find(m_RetainedStructuredBuffers.begin(),
                    m_RetainedStructuredBuffers.end(), &buffer)
                == m_RetainedStructuredBuffers.end())
                m_RetainedStructuredBuffers.push_back(&buffer);
            return true;
        }
        void SetViewport(const Engine::RHI::Viewport&) override {}
        void SetScissorRect(const Engine::RHI::ScissorRect&) override {}
        void SetVertexBuffer(Engine::u32 slot, Engine::RHI::Buffer& buffer) override
        {
            m_VertexBound = m_Recording && m_Pipeline
                && Engine::RHI::IsVertexBufferStrideCompatible(m_Pipeline->GetDescription(),
                    slot, buffer.GetDescription().StrideBytes);
            if (m_VertexBound) ++VertexBindingCount;
        }
        void SetIndexBuffer(Engine::RHI::Buffer&, Engine::RHI::IndexFormat) override {}
        bool CopyBuffer(Engine::RHI::Buffer&, Engine::u64, Engine::RHI::Buffer&, Engine::u64, Engine::u64) override { return false; }
        void DrawIndexed(Engine::u32, Engine::u32, Engine::u32, int, Engine::u32) override
        {
            if (m_Recording && m_Pipeline && m_VertexBound
                && (!m_Pipeline->GetDescription().SampledTextureTable || m_Table)
                && (!m_Pipeline->GetDescription().FixedSampledTexture || m_FixedTexture)
                && (!m_Pipeline->GetDescription().FixedReadOnlyStructuredBuffer
                    || m_StructuredBuffer)) ++DrawCount;
        }
        bool ResetQueryPool(Engine::RHI::QueryPool&, Engine::u32, Engine::u32) override { return false; }
        bool WriteTimestamp(Engine::RHI::QueryPool&, Engine::u32) override { return false; }
        bool ResolveQueryPool(Engine::RHI::QueryPool&, Engine::u32, Engine::u32) override { return false; }
        Engine::u32 DrawCount = 0;
        Engine::u32 VertexBindingCount = 0;
        size_t RetainedStructuredBufferCount() const { return m_RetainedStructuredBuffers.size(); }
        size_t RetainedFixedTextureCount() const { return m_RetainedFixedTextures.size(); }
        bool Ready() const { return m_Closed; }
    private:
        Engine::RHI::Device& m_Device;
        bool m_Recording = false;
        bool m_Closed = false;
        bool m_VertexBound = false;
        Engine::RHI::Pipeline* m_Pipeline = nullptr;
        Engine::RHI::TextureBindingTable* m_Table = nullptr;
        Engine::RHI::Texture* m_FixedTexture = nullptr;
        Engine::RHI::Buffer* m_StructuredBuffer = nullptr;
        std::vector<Engine::RHI::Texture*> m_RetainedFixedTextures;
        std::vector<Engine::RHI::Buffer*> m_RetainedStructuredBuffers;
    };

    class SampledTextureTableTestDevice final : public OwnershipTestDevice
    {
    public:
        using OwnershipTestDevice::OwnershipTestDevice;
        Engine::Scope<Engine::RHI::Pipeline> CreatePipeline(const Engine::RHI::PipelineDescription& description) override
        {
            if (!Engine::RHI::IsValidVertexInputLayout(description)
                || !Engine::RHI::IsValidGraphicsOutputContract(description)
                || (description.SampledTextureTable
                    && !Engine::RHI::IsValidSampledTextureTablePipeline(description))
                || (description.FixedSampledTexture
                    && !Engine::RHI::IsValidFixedSampledTexturePipeline(description))
                || !Engine::RHI::IsValidFixedReadOnlyStructuredBufferPipelineContract(description))
                return nullptr;
            ++NativePipelineCreationCount;
            return Engine::CreateScope<SampledTextureTableTestPipeline>(description);
        }
        Engine::Scope<Engine::RHI::CommandList> CreateCommandList(Engine::RHI::QueueType queue, std::string_view) override
        {
            if (queue != Engine::RHI::QueueType::Graphics) return nullptr;
            return Engine::CreateScope<SampledTextureTableTestCommandList>(*this);
        }
        Engine::RHI::CompletionToken Submit(Engine::RHI::CommandList& list) override
        {
            const auto* testList = dynamic_cast<const SampledTextureTableTestCommandList*>(&list);
            if (!testList || !testList->Ready()) return {};
            ++SubmissionCount;
            return { 301, SubmissionCount };
        }
        Engine::u32 NativePipelineCreationCount = 0;
        Engine::u32 SubmissionCount = 0;
    };

    bool TestRhiResourceOwnershipContract()
    {
        OwnershipTestDevice first(101), second(202);
        OwnershipTestBuffer ownBuffer(101), foreignBuffer(202);
        OwnershipTestTexture ownTexture(101), foreignTexture(202);
        OwnershipTestBuffer unknownBuffer(101, Engine::RHI::ResourceState::Unknown);
        OwnershipTestTexture unknownTexture(101, Engine::RHI::ResourceState::Unknown);
        ForeignOwnershipTestBuffer foreignBackendBuffer;
        Engine::RHI::ResourceState observed = Engine::RHI::ResourceState::Unknown;
        return Expect(first.OwnsResource(&ownBuffer), "a device accepts its own buffer")
            && Expect(first.OwnsResource(&ownTexture), "a device accepts its own texture")
            && Expect(!first.OwnsResource(&foreignBuffer), "a same-backend different-device buffer is rejected")
            && Expect(!first.OwnsResource(&foreignTexture), "a same-backend different-device texture is rejected")
            && Expect(!first.OwnsResource(&foreignBackendBuffer), "a foreign-backend buffer is rejected")
            && Expect(!first.OwnsResource(static_cast<const Engine::RHI::Buffer*>(nullptr)), "a null buffer is rejected")
            && Expect(!first.OwnsResource(static_cast<const Engine::RHI::Texture*>(nullptr)), "a null texture is rejected")
            && Expect(!second.OwnsResource(&ownBuffer), "ownership is exact-device rather than description-equivalent")
            && Expect(first.QueryResourceState(&ownBuffer, observed) && observed == Engine::RHI::ResourceState::CopyDest, "an owned buffer exposes only its tracked state")
            && Expect(first.QueryResourceState(&ownTexture, observed) && observed == Engine::RHI::ResourceState::CopyDest, "an owned texture exposes only its tracked state")
            && Expect(!first.QueryResourceState(&foreignBuffer, observed) && !first.QueryResourceState(&foreignTexture, observed), "foreign same-backend resources are rejected")
            && Expect(!first.QueryResourceState(&foreignBackendBuffer, observed), "foreign backend resources are rejected")
            && Expect(!first.QueryResourceState(static_cast<const Engine::RHI::Buffer*>(nullptr), observed)
                && !first.QueryResourceState(static_cast<const Engine::RHI::Texture*>(nullptr), observed), "null resources are rejected")
            && Expect(!first.QueryResourceState(&unknownBuffer, observed) && !first.QueryResourceState(&unknownTexture, observed), "unknown states are rejected");
    }

    bool TestReadOnlyTextureBindingTableContract()
    {
        using namespace Engine::RHI;
        TextureDescription sampled;
        sampled.Usage = TextureUsage::ShaderResource;
        TextureDescription writable = sampled;
        writable.Usage = static_cast<TextureUsage>(static_cast<Engine::u32>(TextureUsage::ShaderResource) | static_cast<Engine::u32>(TextureUsage::RenderTarget));
        const TextureSampler invalidSampler = static_cast<TextureSampler>(99);
        OwnershipTestDevice device(101);
        const Engine::Ref<Engine::u32> errorDestroyed = Engine::CreateRef<Engine::u32>(0);
        const Engine::Ref<Engine::u32> firstDestroyed = Engine::CreateRef<Engine::u32>(0);
        const Engine::Ref<Engine::u32> replacementDestroyed = Engine::CreateRef<Engine::u32>(0);
        Engine::Ref<Texture> error = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, sampled, errorDestroyed);
        Engine::Ref<Texture> first = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, sampled, firstDestroyed);
        Engine::Ref<Texture> replacement = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, sampled, replacementDestroyed);
        Engine::Ref<Texture> second = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, sampled);
        const Engine::Ref<Texture> writableTexture = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, writable);
        const Engine::Ref<Texture> foreign = Engine::CreateRef<OwnershipTestTexture>(202, ResourceState::ShaderResource, sampled);
        OwnershipTestDevice limitedDevice(303, 2);
        const Engine::Ref<Texture> limitedError = Engine::CreateRef<OwnershipTestTexture>(303,
            ResourceState::ShaderResource, sampled);
        TextureBindingTableDescription description { 3, error, TextureSampler::PointClamp };
        const bool invalidCreationRejected = !TextureBindingTable::Create(device, { 1, error, TextureSampler::LinearClamp })
            && !TextureBindingTable::Create(device, { kMaximumReadOnlyTextureTableCapacity + 1, error, TextureSampler::LinearClamp })
            && !TextureBindingTable::Create(device, { 3, error, invalidSampler })
            && !TextureBindingTable::Create(limitedDevice, { 3, limitedError, TextureSampler::LinearClamp })
            && SelectReadOnlyTextureTableCapacity(limitedDevice.GetCapabilities()) == 2;
        Engine::Scope<TextureBindingTable> table = TextureBindingTable::Create(device, description);
        Engine::Scope<TextureBindingTable> distinctTable = TextureBindingTable::Create(device, description);
        const Engine::u64 tableIdentity = table ? table->GetIdentity() : 0;
        const Engine::u64 distinctTableIdentity = distinctTable ? distinctTable->GetIdentity() : 0;
        const Engine::u64 initialRevision = table ? table->GetRevision() : 0;
        distinctTable.reset();
        description.ErrorTexture.reset();
        DeviceCapabilities indexedCapabilities;
        indexedCapabilities.GetFeature(DeviceFeature::DescriptorIndexing) = MakeCapabilityState(
            true, true, true, false, "deterministic descriptor-indexing capability");
        const TextureBindingHandle firstHandle = table ? table->Allocate(first, TextureSampler::LinearWrap) : TextureBindingHandle {};
        const TextureBindingHandle secondHandle = table ? table->Allocate(second, TextureSampler::PointWrap) : TextureBindingHandle {};
        const Engine::u64 allocatedRevision = table ? table->GetRevision() : 0;
        TextureBindingView errorView = table ? table->Resolve({}) : TextureBindingView {};
        error.reset();
        const bool rejectsWithoutMutation = table && !table->Allocate(writableTexture, TextureSampler::LinearClamp).IsValid()
            && !table->Allocate(foreign, TextureSampler::LinearClamp).IsValid()
            && !table->Allocate(second, invalidSampler).IsValid() && table->GetPendingOperationCount() == 0
            && table->GetRevision() == allocatedRevision;
        const CompletionToken update { 101, 11 }, foreignToken { 202, 11 }, removal { 101, 12 };
        device.SetCompletion(update, CompletionStatus::Incomplete);
        const bool queuedUpdate = table && table->QueueUpdate(firstHandle, replacement, TextureSampler::PointClamp, update)
            && !table->QueueRemoval(firstHandle, foreignToken) && !table->QueueUpdate(firstHandle, replacement, invalidSampler, update)
            && table->Resolve(firstHandle).TextureResource == first
            && !table->Retire(update) && table->GetPendingOperationCount() == 1
            && table->GetRevision() == allocatedRevision;
        first.reset();
        replacement.reset();
        const bool retainedWhilePending = *firstDestroyed == 0 && *replacementDestroyed == 0 && *errorDestroyed == 0;
        device.SetCompletion(update, CompletionStatus::Complete);
        const bool updateRetired = table && table->Retire(update) && *firstDestroyed == 1 && *replacementDestroyed == 0
            && table->Resolve(firstHandle).TextureResource && table->Resolve(firstHandle).Sampler == TextureSampler::PointClamp
            && table->GetRevision() == allocatedRevision + 1;
        device.SetCompletion(removal, CompletionStatus::Incomplete);
        const bool queuedRemoval = table && table->QueueRemoval(firstHandle, removal) && !table->Allocate(second, TextureSampler::LinearClamp).IsValid();
        device.SetCompletion(removal, CompletionStatus::Failed);
        const bool removalRetired = table && table->Retire(removal) && *replacementDestroyed == 1;
        Engine::Ref<Texture> reusedTexture = Engine::CreateRef<OwnershipTestTexture>(101, ResourceState::ShaderResource, sampled);
        const TextureBindingHandle reused = table ? table->Allocate(reusedTexture, TextureSampler::LinearClamp) : TextureBindingHandle {};
        const bool revisionContract = table && tableIdentity != 0 && distinctTableIdentity != 0
            && tableIdentity != distinctTableIdentity && initialRevision != 0
            && allocatedRevision == initialRevision + 2
            && table->GetRevision() == allocatedRevision + 3;
        const bool selectedBoundedFallback = table && table->GetSelectedPath() == CapabilityPath::BoundedReadOnlyTextureTable;
        const bool errorViewWasRetained = errorView.IsError && errorView.TextureResource && errorView.Sampler == TextureSampler::PointClamp;
        table.reset();
        const bool errorRetainedByView = *errorDestroyed == 0 && errorView.TextureResource;
        errorView = {};
        const bool errorReleasedAfterView = *errorDestroyed == 1;
        return Expect(selectedBoundedFallback,
                "unimplemented descriptor indexing selects the declared bounded table fallback")
            && Expect(SelectReadOnlyTextureTablePath(indexedCapabilities) == CapabilityPath::ReadOnlyBindlessDescriptorTable,
                "the bindless path is selected only from the usable capability lifecycle")
            && Expect(invalidCreationRejected, "below-minimum global/adapter-oversized and invalid-error-sampler table descriptions are rejected")
            && Expect(firstHandle.IsValid() && secondHandle.IsValid(),
                "allocation is deterministic and capacity includes the error slot")
            && Expect(errorViewWasRetained && errorReleasedAfterView,
                "invalid identities resolve through a retained exact-owned error texture")
            && Expect(rejectsWithoutMutation, "writable foreign and invalid-sampler inputs are rejected without table mutation")
            && Expect(revisionContract,
                "table identity is allocation-unique and published revision advances only for visible slot mutations")
            && Expect(queuedUpdate && retainedWhilePending && updateRetired, "table retains old and replacement resources until its exact GPU token retires")
            && Expect(queuedRemoval && removalRetired && reused.Index == firstHandle.Index && reused.Generation != firstHandle.Generation,
                "Complete and Failed retirement block reuse until the exact token and then advance generation")
            && Expect(errorRetainedByView, "resolved views retain the error resource after caller and table release");
    }

    Engine::Ref<const Engine::TextureGpuResourceBundle> MakeTextureTablePublicationBundle(
        Engine::u64 ownerId, Engine::AssetHandle asset, Engine::u64 generation,
        Engine::RHI::ResourceState state = Engine::RHI::ResourceState::ShaderResource)
    {
        using namespace Engine;
        RHI::TextureDescription description;
        description.DebugName = "TextureTablePublication " + std::to_string(asset);
        description.Extent = { 1, 1 };
        description.TextureFormat = RHI::Format::R8G8B8A8Unorm;
        description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::CopyDest)
            | static_cast<u32>(RHI::TextureUsage::ShaderResource));
        description.InitialState = RHI::ResourceState::CopyDest;

        Ref<TextureGpuResourceBundle> bundle = CreateRef<TextureGpuResourceBundle>();
        bundle->Texture = CreateRef<OwnershipTestTexture>(ownerId, state, description);
        bundle->UploadPlan.Asset = asset;
        bundle->UploadPlan.SourcePath = "Assets/Textures/Publication.png";
        bundle->UploadPlan.Role = TextureRole::Normal;
        bundle->UploadPlan.ColorSpace = TextureColorSpace::Linear;
        bundle->UploadPlan.TargetProfile = TextureTargetProfile::RGBAFallback;
        bundle->UploadPlan.Texture = description;
        bundle->UploadPlan.Subresources = { { 0, { 1, 1 }, 0, 4, 4 } };
        bundle->UploadPlan.Payload = CreateRef<std::vector<u8>>(4, static_cast<u8>(generation));
        bundle->Generation = generation;
        return bundle;
    }

    bool TestTextureTablePublicationRetirement()
    {
        using namespace Engine;
        using namespace Engine::RHI;
        TextureDescription errorDescription;
        errorDescription.DebugName = "TextureTablePublication Error";
        errorDescription.Extent = { 1, 1 };
        errorDescription.TextureFormat = Format::R8G8B8A8Unorm;
        errorDescription.Usage = TextureUsage::ShaderResource;
        OwnershipTestDevice device(401);
        Ref<Texture> errorTexture = CreateRef<OwnershipTestTexture>(401,
            ResourceState::ShaderResource, errorDescription);
        Scope<TextureTablePublication> publication = TextureTablePublication::Create(device,
            { 4, errorTexture, TextureSampler::PointClamp });
        if (!publication) return Expect(false, "texture table publication creates over one exact-device logical table");
        const TextureBindingHandle errorHandle = publication->GetErrorHandle();
        const auto isError = [errorHandle](TextureBindingHandle handle)
        {
            return handle.Index == errorHandle.Index && handle.Generation == errorHandle.Generation;
        };

        Ref<const TextureGpuResourceBundle> first = MakeTextureTablePublicationBundle(401, 11, 1);
        Ref<const TextureGpuResourceBundle> replacement = MakeTextureTablePublicationBundle(401, 11, 2);
        Ref<const TextureGpuResourceBundle> second = MakeTextureTablePublicationBundle(401, 12, 3);
        Ref<const TextureGpuResourceBundle> third = MakeTextureTablePublicationBundle(401, 13, 4);
        const Ref<const TextureGpuResourceBundle> wrongAsset = MakeTextureTablePublicationBundle(401, 14, 5);
        const Ref<const TextureGpuResourceBundle> foreign = MakeTextureTablePublicationBundle(402, 11, 6);
        const Ref<const TextureGpuResourceBundle> unready = MakeTextureTablePublicationBundle(
            401, 11, 7, ResourceState::CopyDest);
        std::string error;
        const bool failureUsesError = isError(publication->Publish(11, {}, TextureSampler::LinearClamp, error))
            && isError(publication->Publish(11, foreign, TextureSampler::LinearClamp, error))
            && isError(publication->Publish(11, unready, TextureSampler::LinearClamp, error))
            && isError(publication->Publish(11, wrongAsset, TextureSampler::LinearClamp, error))
            && publication->GetViewCount() == 0;

        const TextureBindingHandle firstHandle = publication->Publish(11, first, TextureSampler::LinearWrap, error);
        const TextureBindingHandle stableHandle = publication->Publish(11, first, TextureSampler::LinearWrap, error);
        const TextureBindingHandle alternateHandle = publication->Publish(11, first, TextureSampler::PointClamp, error);
        const TextureBindingHandle secondHandle = publication->Publish(12, second, TextureSampler::PointWrap, error);
        const TextureBindingHandle capacityFailure = publication->Publish(13, third, TextureSampler::LinearClamp, error);
        const bool stablePublication = firstHandle.IsValid() && firstHandle.Index != 0
            && stableHandle.Index == firstHandle.Index && stableHandle.Generation == firstHandle.Generation
            && alternateHandle.IsValid() && alternateHandle.Index != firstHandle.Index
            && publication->GetBindingTable()->Resolve(alternateHandle).TextureResource == first->Texture
            && publication->GetBindingTable()->Resolve(alternateHandle).Sampler == TextureSampler::PointClamp
            && secondHandle.IsValid() && secondHandle.Index != firstHandle.Index
            && isError(capacityFailure)
            && isError(publication->Resolve(99, TextureSampler::LinearWrap))
            && publication->GetViewCount() == 3;

        const CompletionToken firstUse { 401, 41 }, lastUse { 401, 42 }, laterUse { 401, 43 };
        const CompletionToken foreignToken { 402, 41 }, untracked { 401, 99 };
        device.SetCompletion(firstUse, CompletionStatus::Incomplete);
        device.SetCompletion(lastUse, CompletionStatus::Incomplete);
        device.SetCompletion(laterUse, CompletionStatus::Incomplete);
        device.SetCompletion(untracked, CompletionStatus::Complete);
        const bool invalidFrameRejected = !publication->RetainAcceptedFrame(foreignToken, { firstHandle }, error)
            && !publication->RetainAcceptedFrame(firstUse, {}, error)
            && !publication->RetainAcceptedFrame(firstUse, { errorHandle }, error);
        const bool framesRetained = publication->RetainAcceptedFrame(firstUse, { firstHandle }, error)
            && publication->RetainAcceptedFrame(lastUse,
                { firstHandle, alternateHandle, secondHandle }, error)
            && !publication->RetainAcceptedFrame(lastUse, { secondHandle }, error)
            && publication->GetRetainedFrameCount() == 2;

        const RHI::Texture* firstTexture = first->Texture.get();
        const RHI::Texture* replacementTexture = replacement->Texture.get();
        std::weak_ptr<const TextureGpuResourceBundle> firstLifetime = first;
        std::weak_ptr<const TextureGpuResourceBundle> replacementLifetime = replacement;
        const bool replacementQueued = publication->QueueReplacement(firstHandle, replacement, error)
            && publication->QueueRemoval(alternateHandle, error)
            && publication->GetPendingOperationCount() == 2
            && isError(publication->Resolve(11, TextureSampler::LinearWrap))
            && isError(publication->Resolve(11, TextureSampler::PointClamp))
            && publication->GetBindingTable()->Resolve(firstHandle).TextureResource.get() == firstTexture
            && !publication->RetainAcceptedFrame(laterUse, { firstHandle }, error)
            && !publication->QueueRemoval(firstHandle, error);
        first.reset();
        replacement.reset();
        const bool generationsRetained = !firstLifetime.expired() && !replacementLifetime.expired();

        device.SetCompletion(firstUse, CompletionStatus::Complete);
        const bool earlierUseRetiredOnly = publication->Retire(firstUse, error)
            && publication->GetRetainedFrameCount() == 1
            && publication->GetPendingOperationCount() == 2
            && publication->GetBindingTable()->Resolve(firstHandle).TextureResource.get() == firstTexture;
        const bool incompleteAndUntrackedRejected = !publication->Retire(lastUse, error)
            && !publication->Retire(untracked, error)
            && publication->GetPendingOperationCount() == 2;
        device.SetCompletion(lastUse, CompletionStatus::Failed);
        const TextureBindingHandle expectedError = publication->GetErrorHandle();
        const bool replacementRetired = publication->Retire(lastUse, error)
            && publication->GetRetainedFrameCount() == 0 && publication->GetPendingOperationCount() == 0
            && publication->Resolve(11, TextureSampler::LinearWrap).Index == firstHandle.Index
            && publication->Resolve(11, TextureSampler::LinearWrap).Generation == firstHandle.Generation
            && isError(publication->Resolve(11, TextureSampler::PointClamp))
            && publication->GetBindingTable()->Resolve(firstHandle).TextureResource.get() == replacementTexture
            && publication->GetBindingTable()->Resolve(firstHandle).Sampler == TextureSampler::LinearWrap
            && publication->GetBindingTable()->Resolve(alternateHandle).IsError
            && firstLifetime.expired() && !replacementLifetime.expired();

        const bool removalQueued = publication->RetainAcceptedFrame(laterUse, { firstHandle }, error)
            && publication->QueueRemoval(firstHandle, error)
            && isError(publication->Resolve(11, TextureSampler::LinearWrap))
            && publication->GetPendingOperationCount() == 1 && publication->GetRetainedFrameCount() == 1;
        device.SetCompletion(laterUse, CompletionStatus::Failed);
        const bool removalRetired = publication->Retire(laterUse, error)
            && publication->GetViewCount() == 1 && publication->GetPendingOperationCount() == 0
            && publication->GetRetainedFrameCount() == 0 && replacementLifetime.expired()
            && publication->Resolve(11, TextureSampler::LinearWrap).Index == expectedError.Index
            && publication->Resolve(11, TextureSampler::LinearWrap).Generation == expectedError.Generation
            && publication->GetBindingTable()->Resolve(firstHandle).IsError;
        const TextureBindingHandle reused = publication->Publish(13, third, TextureSampler::LinearClamp, error);
        const bool generationSafeReuse = reused.IsValid() && reused.Index == firstHandle.Index
            && reused.Generation != firstHandle.Generation;

        const std::array<CompletionToken, TextureTablePublication::RetainedFrameCapacity + 1> boundedTokens {{
            { 401, 51 }, { 401, 52 }, { 401, 53 }, { 401, 54 }, { 401, 55 }
        }};
        bool boundedRetention = !publication->QueueRemoval(reused, error);
        for (size_t index = 0; boundedRetention && index < TextureTablePublication::RetainedFrameCapacity; ++index)
        {
            device.SetCompletion(boundedTokens[index], CompletionStatus::Incomplete);
            boundedRetention = publication->RetainAcceptedFrame(boundedTokens[index], { reused }, error);
        }
        device.SetCompletion(boundedTokens.back(), CompletionStatus::Incomplete);
        boundedRetention = boundedRetention
            && publication->GetRetainedFrameCount() == TextureTablePublication::RetainedFrameCapacity
            && !publication->RetainAcceptedFrame(boundedTokens.back(), { reused }, error);
        for (size_t index = 0; boundedRetention && index < TextureTablePublication::RetainedFrameCapacity; ++index)
        {
            device.SetCompletion(boundedTokens[index], CompletionStatus::Complete);
            boundedRetention = publication->Retire(boundedTokens[index], error);
        }
        boundedRetention = boundedRetention && publication->GetRetainedFrameCount() == 0;

        publication->ReleaseAfterDeviceIdle();
        const bool idleRelease = publication->GetBindingTable() == nullptr
            && publication->GetViewCount() == 0 && publication->GetRetainedFrameCount() == 0
            && publication->GetPendingOperationCount() == 0;
        return Expect(failureUsesError, "texture table publication keeps the declared error handle on invalid T4B bundles")
            && Expect(stablePublication, "stable asset/sampler views allocate independent generation-safe handles over one T4B bundle")
            && Expect(invalidFrameRejected && framesRetained, "accepted frame references validate exact tokens handles and bounded retention")
            && Expect(replacementQueued && generationsRetained && earlierUseRetiredOnly && incompleteAndUntrackedRejected,
                "view replacement and sibling-sampler removal stay hidden through the exact latest accepted use")
            && Expect(replacementRetired, "Failed is terminal for exact replacement publication and retained-frame release")
            && Expect(removalQueued && removalRetired && generationSafeReuse,
                "exact Failed removal advances the slot generation before deterministic reuse")
            && Expect(boundedRetention, "accepted-frame bundle retention enforces and retires its exact four-frame bound")
            && Expect(idleRelease, "device-idle release drops the table assets operations and accepted-frame references");
    }

    bool TestReadOnlyTextureUploadContract()
    {
        using namespace Engine::RHI;
        TextureDescription description;
        description.Extent = { 3, 2 };
        description.TextureFormat = Format::R8G8B8A8Unorm;
        description.Usage = static_cast<TextureUsage>(static_cast<Engine::u32>(TextureUsage::CopyDest) | static_cast<Engine::u32>(TextureUsage::ShaderResource));
        description.InitialState = ResourceState::CopyDest;
        TextureUpload upload;
        upload.Extent = description.Extent;
        upload.TextureFormat = description.TextureFormat;
        upload.RowPitchBytes = 16;
        upload.Bytes = Engine::CreateRef<std::vector<Engine::u8>>(32, 0x5a);
        TextureUpload wrongFormat = upload;
        wrongFormat.TextureFormat = Format::R8Unorm;
        TextureUpload truncated = upload;
        truncated.Bytes = Engine::CreateRef<std::vector<Engine::u8>>(31, 0x5a);
        TextureDescription writable = description;
        writable.Usage = static_cast<TextureUsage>(static_cast<Engine::u32>(writable.Usage) | static_cast<Engine::u32>(TextureUsage::RenderTarget));
        TextureDescription wrongInitial = description;
        wrongInitial.InitialState = ResourceState::ShaderResource;
        TextureDescription compressed = description;
        compressed.Extent = { 8, 8 };
        compressed.TextureFormat = Format::BC7Unorm;
        compressed.MipLevels = 4;
        TextureUploadBatch mipBatch;
        mipBatch.TextureFormat = compressed.TextureFormat;
        mipBatch.Bytes = Engine::CreateRef<std::vector<Engine::u8>>(112, 0x35);
        mipBatch.Subresources = {
            { 0, 0, { 8, 8 }, 0, 32, 64 },
            { 1, 0, { 4, 4 }, 64, 16, 16 },
            { 2, 0, { 2, 2 }, 80, 16, 16 },
            { 3, 0, { 1, 1 }, 96, 16, 16 }
        };
        TextureUploadBatch wrongMipOffset = mipBatch;
        wrongMipOffset.Subresources[2].ByteOffset = 81;
        TextureUploadBatch wrongMipExtent = mipBatch;
        wrongMipExtent.Subresources[1].Extent.Width = 3;
        TextureUploadBatch missingMip = mipBatch;
        missingMip.Subresources.pop_back();
        TextureDescription excessiveMipDescription = compressed;
        excessiveMipDescription.MipLevels = 5;
        TextureUploadBatch excessiveMips = mipBatch;
        excessiveMips.Subresources.push_back({ 4, 0, { 1, 1 }, 112, 16, 16 });
        excessiveMips.Bytes = Engine::CreateRef<std::vector<Engine::u8>>(128, 0x35);
        return Expect(IsReadOnlyTextureUploadCompatible(description, upload), "a full RGBA8 upload accepts exact extent and padded rows")
            && Expect(!IsReadOnlyTextureUploadCompatible(description, wrongFormat), "a texture upload rejects a mismatched format")
            && Expect(!IsReadOnlyTextureUploadCompatible(description, truncated), "a texture upload rejects a truncated row payload")
            && Expect(!IsReadOnlyTextureUploadCompatible(writable, upload), "a texture upload rejects writable destinations")
            && Expect(!IsReadOnlyTextureUploadCompatible(wrongInitial, upload), "a texture upload requires CopyDest publication state")
            && Expect(IsReadOnlyTextureUploadCompatible(compressed, mipBatch), "a complete ordered BC mip chain is compatible")
            && Expect(!IsReadOnlyTextureUploadCompatible(compressed, wrongMipOffset)
                    && !IsReadOnlyTextureUploadCompatible(compressed, wrongMipExtent)
                    && !IsReadOnlyTextureUploadCompatible(compressed, missingMip)
                    && !IsReadOnlyTextureUploadCompatible(excessiveMipDescription, excessiveMips),
                "mip batches reject gaps, incorrect extents, incomplete chains, and levels beyond 1x1");
    }

    bool TestSampledTextureTableBindingContract()
    {
        using namespace Engine::RHI;
        TextureDescription sampled;
        sampled.Usage = TextureUsage::ShaderResource;
        SampledTextureTableTestDevice device(301), foreignDevice(302);
        const Engine::Ref<Texture> error = Engine::CreateRef<OwnershipTestTexture>(301, ResourceState::ShaderResource, sampled);
        const Engine::Ref<Texture> foreignError = Engine::CreateRef<OwnershipTestTexture>(302, ResourceState::ShaderResource, sampled);
        Engine::Scope<TextureBindingTable> table = TextureBindingTable::Create(device, { 2, error, TextureSampler::LinearClamp });
        Engine::Scope<TextureBindingTable> foreignTable = TextureBindingTable::Create(foreignDevice, { 2, foreignError, TextureSampler::LinearClamp });
        Engine::Scope<TextureBindingTable> differentCapacityTable = TextureBindingTable::Create(device, { 3, error, TextureSampler::LinearClamp });

        PipelineDescription declaration;
        declaration.ConstantBufferBindings = {{ 0, 0, ShaderStage::AllGraphics }};
        SampledTextureTableBinding tableDeclaration;
        tableDeclaration.Capacity = 2;
        declaration.SampledTextureTable = tableDeclaration;
        ShaderDescription vertexDescription;
        vertexDescription.Stage = ShaderStage::Vertex;
        ShaderDescription pixelDescription;
        pixelDescription.Stage = ShaderStage::Pixel;
        pixelDescription.Reflection = {
            { "ReadOnlyTextures", 't', 0, 1, ShaderStage::Pixel, "Texture2D", "float32x4", tableDeclaration.Capacity, 0, 1, 4 },
            { "ReadOnlySamplers", 's', 0, 1, ShaderStage::Pixel, "SamplerState", "sampler", tableDeclaration.Capacity, 0, 0, 0 }
        };
        SampledTextureTableTestShader vertex(vertexDescription), pixel(pixelDescription);
        declaration.VertexShader = &vertex;
        declaration.PixelShader = &pixel;
        PipelineDescription collidingSpace = declaration;
        collidingSpace.SampledTextureTable->RegisterSpace = 0;
        PipelineDescription collidingOffsets = declaration;
        collidingOffsets.SampledTextureTable->VulkanSamplerBindingOffset = 1;
        PipelineDescription wrongTextureRegister = declaration;
        wrongTextureRegister.SampledTextureTable->TextureRegister = 1;
        PipelineDescription wrongSamplerRegister = declaration;
        wrongSamplerRegister.SampledTextureTable->SamplerRegister = 1;
        PipelineDescription zeroCapacity = declaration;
        zeroCapacity.SampledTextureTable->Capacity = 0;
        PipelineDescription oversizedCapacity = declaration;
        oversizedCapacity.SampledTextureTable->Capacity = kMaximumReadOnlyTextureTableCapacity + 1;
        PipelineDescription mismatchedTextureArray = declaration;
        ShaderDescription mismatchedTextureDescription = pixelDescription;
        mismatchedTextureDescription.Reflection[0].Count = tableDeclaration.Capacity + 1;
        SampledTextureTableTestShader mismatchedTexturePixel(mismatchedTextureDescription);
        mismatchedTextureArray.PixelShader = &mismatchedTexturePixel;
        PipelineDescription missingSamplerArray = declaration;
        ShaderDescription missingSamplerDescription = pixelDescription;
        missingSamplerDescription.Reflection.pop_back();
        SampledTextureTableTestShader missingSamplerPixel(missingSamplerDescription);
        missingSamplerArray.PixelShader = &missingSamplerPixel;
        PipelineDescription wrongTextureKind = declaration;
        ShaderDescription wrongTextureKindDescription = pixelDescription;
        wrongTextureKindDescription.Reflection[0].ResourceKind = "StructuredBuffer";
        SampledTextureTableTestShader wrongTextureKindPixel(wrongTextureKindDescription);
        wrongTextureKind.PixelShader = &wrongTextureKindPixel;
        PipelineDescription wrongSamplerKind = declaration;
        ShaderDescription wrongSamplerKindDescription = pixelDescription;
        wrongSamplerKindDescription.Reflection[1].ResourceKind = "SamplerComparisonState";
        SampledTextureTableTestShader wrongSamplerKindPixel(wrongSamplerKindDescription);
        wrongSamplerKind.PixelShader = &wrongSamplerKindPixel;
        ShaderDescription combinedPixelDescription = pixelDescription;
        combinedPixelDescription.Reflection.push_back(
            { "SceneShadowDepth", 't', 0, 2, ShaderStage::Pixel,
                "Texture2D", "float32", 1, 0, 1, 1 });
        combinedPixelDescription.Reflection.push_back(
            { "SceneShadowSampler", 's', 0, 2, ShaderStage::Pixel,
                "SamplerState", "sampler", 1, 0, 0, 0 });
        SampledTextureTableTestShader combinedPixel(combinedPixelDescription);
        PipelineDescription combined = declaration;
        combined.PixelShader = &combinedPixel;
        combined.FixedSampledTexture = FixedSampledTextureBinding {};
        combined.FixedSampledTexture->PointSampling = true;
        PipelineDescription invalidFixedSpace = combined;
        invalidFixedSpace.FixedSampledTexture->RegisterSpace = 1;
        PipelineDescription twoFixed = combined;
        twoFixed.FixedSampledTexture->TextureCount = 2;
        ShaderDescription twoFixedDescription = combinedPixelDescription;
        twoFixedDescription.Reflection.push_back({ "SceneAmbientOcclusionMap", 't', 1, 2, ShaderStage::Pixel,
            "Texture2D", "float32x2", 1, 0, 1, 2 });
        SampledTextureTableTestShader twoFixedPixel(twoFixedDescription);
        PipelineDescription twoFixedMatch = twoFixed;
        twoFixedMatch.PixelShader = &twoFixedPixel;
        PipelineDescription threeFixed = twoFixedMatch;
        threeFixed.FixedSampledTexture->TextureCount = 3;
        PipelineDescription missingFixedSampler = combined;
        ShaderDescription missingFixedSamplerDescription = combinedPixelDescription;
        missingFixedSamplerDescription.Reflection.pop_back();
        SampledTextureTableTestShader missingFixedSamplerPixel(missingFixedSamplerDescription);
        missingFixedSampler.PixelShader = &missingFixedSamplerPixel;
        PipelineDescription multisampledRead = combined;
        multisampledRead.FixedSampledTexture->Multisampled = true;
        ShaderDescription multisampledPixelDescription = combinedPixelDescription;
        multisampledPixelDescription.Reflection[2].ResourceKind = "Texture2DMS";
        SampledTextureTableTestShader multisampledPixel(multisampledPixelDescription);
        PipelineDescription multisampledMatch = multisampledRead;
        multisampledMatch.PixelShader = &multisampledPixel;
        PipelineDescription multisampledMissing = combined;
        multisampledMissing.PixelShader = &multisampledPixel;
        PipelineDescription oddSampleCount = combined;
        oddSampleCount.SampleCount = 3;
        PipelineDescription depthOnly = combined;
        depthOnly.ColorFormat = Format::Unknown;
        depthOnly.DepthFormat = Format::D32Float;
        depthOnly.DepthTestEnable = true;
        depthOnly.DepthWriteEnable = true;
        PipelineDescription invalidDepthOnly = depthOnly;
        invalidDepthOnly.DepthWriteEnable = false;
        Engine::Scope<Pipeline> pipeline = device.CreatePipeline(declaration);
        Engine::Scope<Pipeline> rejectedSpace = device.CreatePipeline(collidingSpace);
        Engine::Scope<Pipeline> rejectedOffsets = device.CreatePipeline(collidingOffsets);
        Engine::Scope<Pipeline> rejectedTextureRegister = device.CreatePipeline(wrongTextureRegister);
        Engine::Scope<Pipeline> rejectedSamplerRegister = device.CreatePipeline(wrongSamplerRegister);
        Engine::Scope<Pipeline> rejectedZeroCapacity = device.CreatePipeline(zeroCapacity);
        Engine::Scope<Pipeline> rejectedOversizedCapacity = device.CreatePipeline(oversizedCapacity);
        Engine::Scope<Pipeline> rejectedTextureArray = device.CreatePipeline(mismatchedTextureArray);
        Engine::Scope<Pipeline> rejectedSamplerArray = device.CreatePipeline(missingSamplerArray);
        Engine::Scope<Pipeline> rejectedTextureKind = device.CreatePipeline(wrongTextureKind);
        Engine::Scope<Pipeline> rejectedSamplerKind = device.CreatePipeline(wrongSamplerKind);
        Engine::Scope<Pipeline> combinedPipeline = device.CreatePipeline(combined);
        Engine::Scope<Pipeline> rejectedFixedSpace = device.CreatePipeline(invalidFixedSpace);
        Engine::Scope<Pipeline> rejectedMissingFixedSampler = device.CreatePipeline(missingFixedSampler);
        Engine::Scope<Pipeline> depthOnlyPipeline = device.CreatePipeline(depthOnly);
        Engine::Scope<Pipeline> rejectedDepthOnly = device.CreatePipeline(invalidDepthOnly);
        Engine::Scope<CommandList> list = device.CreateCommandList(QueueType::Graphics, "sampled-table-contract");
        auto* recording = dynamic_cast<SampledTextureTableTestCommandList*>(list.get());
        const bool bindingFlow = list && recording && table && foreignTable && differentCapacityTable && list->Begin()
            && !list->BindGraphicsSampledTextureTable(*table)
            && pipeline && (list->SetGraphicsPipeline(*pipeline), true)
            && !list->BindGraphicsSampledTextureTable(*foreignTable)
            && !list->BindGraphicsSampledTextureTable(*differentCapacityTable)
            && list->BindGraphicsSampledTextureTable(*table)
            && (list->DrawIndexed(3, 1, 0, 0, 0), recording->DrawCount == 1)
            && list->End();
        Engine::Scope<CommandList> combinedList = device.CreateCommandList(
            QueueType::Graphics, "sampled-table-plus-fixed-depth-contract");
        auto* combinedRecording = dynamic_cast<SampledTextureTableTestCommandList*>(combinedList.get());
        const bool combinedBindingFlow = combinedList && combinedRecording
            && combinedPipeline && combinedList->Begin()
            && (combinedList->SetGraphicsPipeline(*combinedPipeline), true)
            && !combinedList->BindGraphicsSampledTexture(*error)
            && combinedList->BindGraphicsSampledTextureTable(*table)
            && !combinedList->BindGraphicsSampledTextures(std::array<Texture*, 2> { error.get(), error.get() })
            && combinedList->BindGraphicsSampledTexture(*error)
            && (combinedList->DrawIndexed(3, 1, 0, 0, 0),
                combinedRecording->DrawCount == 1
                    && combinedRecording->RetainedFixedTextureCount() == 1)
            && combinedList->End();

        return Expect(IsValidSampledTextureTablePipeline(declaration),
                "sampled texture table reserves space one and Vulkan offsets one/two with matching reflected bounded arrays")
            && Expect(!rejectedSpace && !rejectedOffsets && !rejectedTextureRegister && !rejectedSamplerRegister
                    && !rejectedZeroCapacity && !rejectedOversizedCapacity && !rejectedTextureArray && !rejectedSamplerArray
                    && !rejectedTextureKind && !rejectedSamplerKind,
                "pipeline creation rejects invalid capacities and missing or mismatched reflected texture/sampler arrays")
            && Expect(bindingFlow,
                "recording rejects absent-pipeline, foreign-table, and capacity-mismatched binds before exact declared-table consumption")
            && Expect(IsValidFixedSampledTexturePipeline(combined)
                    && combined.FixedSampledTexture->PointSampling
                    && combinedBindingFlow && !rejectedFixedSpace
                    && !rejectedMissingFixedSampler,
                "one point-sampled fixed texture coexists with the bounded material table and requires table-first exact binding")
            && Expect(IsValidFixedSampledTexturePipeline(twoFixedMatch) && !IsValidFixedSampledTexturePipeline(twoFixed)
                    && !IsValidFixedSampledTexturePipeline(threeFixed),
                "a second fixed texture must be declared by the shader, and there is no third")
            && Expect(IsValidFixedSampledTexturePipeline(multisampledMatch)
                    && !IsValidFixedSampledTexturePipeline(multisampledRead)
                    && !IsValidFixedSampledTexturePipeline(multisampledMissing)
                    && !IsValidGraphicsOutputContract(oddSampleCount),
                "a multisampled fixed texture binding and its shader declaration must agree")
            && Expect(IsValidGraphicsOutputContract(depthOnly) && depthOnlyPipeline
                    && !IsValidGraphicsOutputContract(invalidDepthOnly) && !rejectedDepthOnly,
                "a colorless graphics pipeline is admitted only as a depth-testing depth-writing pass");
    }

    bool TestSceneSampleCountSelectionFallsBackToSupportedCounts()
    {
        using namespace Engine;
        const auto select = [](u32 colorMask, u32 depthMask, std::string_view request)
        {
            RHI::DeviceCapabilities capabilities;
            capabilities.Formats = {
                { RHI::Format::R16G16B16A16Float, RHI::FormatUsage::None, colorMask },
                { RHI::Format::D32Float, RHI::FormatUsage::None, depthMask } };
            return SelectSceneSampleCount(capabilities, request);
        };
        RHI::TextureDescription target;
        target.Extent = { 4, 4 };
        target.Usage = RHI::TextureUsage::RenderTarget;
        target.SampleCount = 4;
        RHI::TextureDescription mipped = target;
        mipped.MipLevels = 2;
        RHI::TextureDescription sampledOnly = target;
        sampledOnly.Usage = RHI::TextureUsage::ShaderResource;
        RHI::TextureDescription odd = target;
        odd.SampleCount = 3;
        return Expect(select(15, 15, "") == 4 && select(15, 15, "8") == 8
                && select(15, 15, "1") == 1 && select(15, 15, "3") == 4
                && select(15, 15, "2x") == 4, "a valid request is honoured and an invalid one means 4x")
            && Expect(select(15, 3, "") == 2 && select(3, 15, "8") == 2 && select(1, 15, "") == 1
                && SelectSceneSampleCount({}) == 1, "color and depth must both support the count")
            && Expect(RHI::IsValidTextureSampleCount(target) && !RHI::IsValidTextureSampleCount(mipped)
                && !RHI::IsValidTextureSampleCount(sampledOnly) && !RHI::IsValidTextureSampleCount(odd),
                "only single-mip attachments with a power-of-two count may be multisampled");
    }

    bool TestSceneRenderingSettingsDefaultAndFallback()
    {
        using namespace Engine;
        RHI::DeviceCapabilities capabilities;
        capabilities.Formats = {
            { RHI::Format::R16G16B16A16Float, RHI::FormatUsage::None, 7 },
            { RHI::Format::D32Float, RHI::FormatUsage::None, 7 } };
        const SceneRenderingSettings defaults;
        const SceneRenderingStatus status = ResolveSceneRenderingSettings(defaults, capabilities);
        SceneRenderingSettings eight = defaults;
        eight.SampleCount = 8;
        const SceneRenderingStatus fallback = ResolveSceneRenderingSettings(eight, capabilities);
        const SceneRenderingStatus overridden = ResolveSceneRenderingSettings(defaults, capabilities, "1", "none");
        const SceneRenderingStatus badOverride = ResolveSceneRenderingSettings(defaults, capabilities, "", "taa");
        SceneRenderingSettings badCount = defaults;
        badCount.SampleCount = 3;
        SceneRenderingSettings badShadow = defaults;
        badShadow.ShadowResolution = 1000;
        SceneRenderingSettings badRadius = defaults;
        badRadius.AmbientOcclusionRadius = 0.0;
        SceneRenderingSettings badStrength = defaults;
        badStrength.AmbientOcclusionStrength = std::numeric_limits<double>::quiet_NaN();
        SceneRenderingSettings onlyOcclusion = defaults;
        onlyOcclusion.AmbientOcclusion = NewProjectSceneRenderingSettings().AmbientOcclusion;
        const SceneRenderingSettings before = Renderer::GetSceneRenderingSettings();
        return Expect(defaults.SampleCount == 4 && defaults.Cleanup == SceneEdgeCleanup::Cmaa2
                && status.Active == defaults && status.Fallback.empty()
                && before == defaults, "the default is 4x multisampling together with CMAA2")
            && Expect(fallback.Active.SampleCount == 4 && !fallback.Fallback.empty()
                && fallback.Active.Cleanup == SceneEdgeCleanup::Cmaa2,
                "an unsupported count falls back and says so")
            && Expect(overridden.Active.SampleCount == 1 && overridden.Active.Cleanup == SceneEdgeCleanup::None
                && !overridden.Fallback.empty() && badOverride.Active == defaults,
                "a valid command-line override wins and an invalid one is ignored")
            && Expect(defaults.AmbientOcclusion == SceneAmbientOcclusion::Off
                && NewProjectSceneRenderingSettings().AmbientOcclusion != SceneAmbientOcclusion::Off
                && NewProjectSceneRenderingSettings() == onlyOcclusion && IsValidSceneRenderingSettings(onlyOcclusion),
                "ambient occlusion is on in a new project only, and nothing else differs")
            && Expect(!Renderer::SetSceneRenderingSettings(badCount) && !Renderer::SetSceneRenderingSettings(badShadow)
                && !Renderer::SetSceneRenderingSettings(badRadius) && !Renderer::SetSceneRenderingSettings(badStrength)
                && Renderer::GetSceneRenderingSettings() == before, "invalid settings are rejected unchanged");
    }

    // The register layout below is what both compute recorders bind.
    bool TestSpatialAntialiasingShadersCompileWithTheirLayout()
    {
        using namespace Engine;
        for (const SceneEdgeCleanup method : { SceneEdgeCleanup::Cmaa2, SceneEdgeCleanup::Fxaa })
        {
            const ShaderSourceFile source = ShaderLibrary::LoadSource(
                GetSpatialAntialiasingShaderPath(method), "Spatial antialiasing test");
            if (!Expect(source.Status == ShaderSourceStatus::Loaded, "spatial antialiasing source loads"))
                return false;
            SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
            for (const char* entryPoint : GetSpatialAntialiasingEntryPoints(method))
            {
                const PortableShaderRequest request =
                    MakeSpatialAntialiasingShaderRequest(source, method, entryPoint);
                const PortableShaderPackage package = compiler.Compile(request);
                std::string error;
                const bool valid = PortableShaderContract::ValidatePackage(request, package, error);
                for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                    if (!valid)
                        std::cerr << "  " << diagnostic.Target << ": " << diagnostic.Message << '\n';
                if (!Expect(valid, std::string(entryPoint) + ": " + error))
                    return false;
            }
        }
        return true;
    }

    bool TestComputeDispatchContract()
    {
        using namespace Engine::RHI;
        class TestShader final : public Shader
        {
        public:
            explicit TestShader(ShaderDescription description) : m_Description(std::move(description)) {}
            const ShaderDescription& GetDescription() const override { return m_Description; }
        private:
            ShaderDescription m_Description;
        };
        class TestPipeline final : public Pipeline
        {
        public:
            explicit TestPipeline(PipelineDescription description) : m_Description(std::move(description)) {}
            const PipelineDescription& GetDescription() const override { return m_Description; }
        private:
            PipelineDescription m_Description;
        };
        class TestTexture final : public Texture
        {
        public:
            explicit TestTexture(TextureDescription description) : m_Description(std::move(description)) {}
            const TextureDescription& GetDescription() const override { return m_Description; }
        private:
            TextureDescription m_Description;
        };
        class TestBuffer final : public Buffer
        {
        public:
            explicit TestBuffer(BufferDescription description) : m_Description(std::move(description)) {}
            const BufferDescription& GetDescription() const override { return m_Description; }
            void* Map() override { return nullptr; }
            void Unmap() override {}
        private:
            BufferDescription m_Description;
        };
        ShaderDescription description;
        description.Stage = ShaderStage::Compute;
        description.Reflection = {
            { "Source", 't', 0, 0, ShaderStage::Compute, "Texture2D", "float32x4", 1, 0, 1, 4 },
            { "Output", 'u', 0, 0, ShaderStage::Compute, "RWTexture2D", "float32x4", 1, 0, 1, 4 },
            { "Counters", 'u', 1, 0, ShaderStage::Compute, "RWByteAddressBuffer", "unknown", 1, 0, 0, 0 } };
        TestShader shader(description);
        PipelineDescription pipelineDescription;
        pipelineDescription.Type = PipelineType::Compute;
        pipelineDescription.ComputeShader = &shader;
        TestPipeline pipeline(pipelineDescription);
        ShaderDescription withConstants = description;
        withConstants.Reflection.push_back({ "Constants", 'b', 0, 0, ShaderStage::Compute, "ConstantBuffer", "struct{}", 1, 16, 0, 0 });
        TestShader constantsShader(withConstants);
        PipelineDescription constantsPipeline = pipelineDescription;
        constantsPipeline.ComputeShader = &constantsShader;
        ShaderDescription gap = description;
        gap.Reflection[2].Register = 2;
        TestShader gapShader(gap);
        PipelineDescription gapPipeline = pipelineDescription;
        gapPipeline.ComputeShader = &gapShader;

        TextureDescription textureDescription;
        textureDescription.Usage = TextureUsage::ShaderResource;
        TestTexture source(textureDescription);
        textureDescription.Usage = TextureUsage::UnorderedAccess;
        TestTexture output(textureDescription);
        BufferDescription bufferDescription;
        bufferDescription.SizeBytes = 16;
        bufferDescription.Usage = BufferUsage::Storage;
        TestBuffer counters(bufferDescription);
        bufferDescription.Usage = static_cast<BufferUsage>(
            static_cast<Engine::u32>(BufferUsage::Storage) | static_cast<Engine::u32>(BufferUsage::IndirectArgs));
        TestBuffer arguments(bufferDescription);

        ComputeDispatch valid;
        valid.ComputePipeline = &pipeline;
        valid.SampledTextures = { &source };
        valid.Storage = { { &output, nullptr }, { nullptr, &counters } };
        ComputeDispatch indirect = valid;
        indirect.IndirectArguments = &arguments;
        // A multisampled image needs a shader that reads samples, and the other way round.
        TextureDescription multisampledDescription;
        multisampledDescription.Usage = TextureUsage::ShaderResource;
        multisampledDescription.SampleCount = 4;
        TestTexture multisampled(multisampledDescription);
        ShaderDescription readsSamples = description;
        readsSamples.Reflection[0].ResourceKind = "Texture2DMS";
        TestShader samplesShader(readsSamples);
        PipelineDescription samplesDescription = pipelineDescription;
        samplesDescription.ComputeShader = &samplesShader;
        TestPipeline samplesPipeline(samplesDescription);
        ComputeDispatch samples = valid;
        samples.ComputePipeline = &samplesPipeline;
        samples.SampledTextures = { &multisampled };
        ComputeDispatch samplesFromSingle = samples;
        samplesFromSingle.SampledTextures = { &source };
        ComputeDispatch singleFromSamples = valid;
        singleFromSamples.SampledTextures = { &multisampled };
        ComputeDispatch swapped = valid;
        std::swap(swapped.Storage[0], swapped.Storage[1]);
        ComputeDispatch missing = valid;
        missing.Storage.pop_back();
        ComputeDispatch readOnlyOutput = valid;
        readOnlyOutput.Storage[0].StorageTexture = &source;
        ComputeDispatch empty = valid;
        empty.GroupCount[1] = 0;
        ComputeDispatch notIndirect = valid;
        notIndirect.IndirectArguments = &counters;
        ComputeDispatch aliased = indirect;
        aliased.Storage[1].StorageBuffer = &arguments;
        return Expect(IsValidComputePipeline(pipelineDescription) && !IsValidComputePipeline(constantsPipeline)
                && !IsValidComputePipeline(gapPipeline),
                "a compute layout is consecutive textures and storage only")
            && Expect(IsValidComputeDispatch(valid) && IsValidComputeDispatch(indirect),
                "complete direct and indirect dispatches are valid")
            && Expect(IsValidComputeDispatch(samples) && !IsValidComputeDispatch(samplesFromSingle)
                && !IsValidComputeDispatch(singleFromSamples),
                "the sample count has to match what the shader reads")
            && Expect(!IsValidComputeDispatch(swapped) && !IsValidComputeDispatch(missing)
                && !IsValidComputeDispatch(readOnlyOutput) && !IsValidComputeDispatch(empty)
                && !IsValidComputeDispatch(notIndirect) && !IsValidComputeDispatch(aliased),
                "wrong kinds, counts, usages, empty groups and an aliased argument buffer are rejected");
    }

    bool TestFixedReadOnlyStructuredBufferBindingContract()
    {
        using namespace Engine::RHI;

        ShaderDescription vertexDescription;
        vertexDescription.Stage = ShaderStage::Vertex;
        ShaderDescription pixelDescription;
        pixelDescription.Stage = ShaderStage::Pixel;
        pixelDescription.Reflection = {
            { "FixedWords", 't', 0, 3, ShaderStage::Pixel, "StructuredBuffer",
                "uint32x4", 1, 0, 1, 4 }
        };
        SampledTextureTableTestShader vertex(vertexDescription), pixel(pixelDescription);

        PipelineDescription declaration;
        declaration.VertexShader = &vertex;
        declaration.PixelShader = &pixel;
        declaration.ConstantBufferBindings = {{ 0, 0, ShaderStage::AllGraphics }};
        declaration.FixedReadOnlyStructuredBuffer = FixedReadOnlyStructuredBufferBinding {};

        const auto withReflectionMutation = [&](const std::function<void(ShaderReflectionBinding&)>& mutate)
        {
            ShaderDescription changedDescription = pixelDescription;
            mutate(changedDescription.Reflection[0]);
            return changedDescription;
        };
        ShaderDescription wrongRegisterDescription = withReflectionMutation(
            [](auto& binding) { binding.Register = 1; });
        ShaderDescription wrongSpaceDescription = withReflectionMutation(
            [](auto& binding) { binding.Space = 2; });
        ShaderDescription wrongTypeDescription = withReflectionMutation(
            [](auto& binding) { binding.TypeShape = "uint32x3"; binding.Columns = 3; });
        ShaderDescription wrongCountDescription = withReflectionMutation(
            [](auto& binding) { binding.Count = 2; });
        ShaderDescription wrongKindDescription = withReflectionMutation(
            [](auto& binding) { binding.Kind = 'u'; binding.ResourceKind = "RWStructuredBuffer"; });
        ShaderDescription wrongStageDescription = withReflectionMutation(
            [](auto& binding) { binding.Stages = ShaderStage::Vertex; });
        ShaderDescription duplicateDescription = pixelDescription;
        duplicateDescription.Reflection.push_back(pixelDescription.Reflection[0]);
        ShaderDescription missingDescription = pixelDescription;
        missingDescription.Reflection.clear();
        SampledTextureTableTestShader wrongRegister(wrongRegisterDescription), wrongSpace(wrongSpaceDescription),
            wrongType(wrongTypeDescription), wrongCount(wrongCountDescription), wrongKind(wrongKindDescription),
            wrongStage(wrongStageDescription), duplicate(duplicateDescription), missing(missingDescription);

        const auto withPixel = [&](SampledTextureTableTestShader& shader)
        {
            PipelineDescription changed = declaration;
            changed.PixelShader = &shader;
            return changed;
        };
        PipelineDescription wrongBindingRegister = declaration;
        wrongBindingRegister.FixedReadOnlyStructuredBuffer->ShaderRegister = 1;
        PipelineDescription wrongBindingSpace = declaration;
        wrongBindingSpace.FixedReadOnlyStructuredBuffer->RegisterSpace = 2;
        PipelineDescription wrongBindingStride = declaration;
        wrongBindingStride.FixedReadOnlyStructuredBuffer->ElementStrideBytes = 8;
        PipelineDescription undeclared = declaration;
        undeclared.FixedReadOnlyStructuredBuffer.reset();
        PipelineDescription noStructured = undeclared;
        noStructured.PixelShader = &missing;

        SampledTextureTableTestDevice device(301), foreignDevice(302);
        Engine::Scope<Pipeline> pipeline = device.CreatePipeline(declaration);
        Engine::Scope<Pipeline> ordinaryPipeline = device.CreatePipeline(noStructured);
        const bool malformedRejected = !device.CreatePipeline(wrongBindingRegister)
            && !device.CreatePipeline(wrongBindingSpace) && !device.CreatePipeline(wrongBindingStride)
            && !device.CreatePipeline(withPixel(wrongRegister))
            && !device.CreatePipeline(withPixel(wrongSpace))
            && !device.CreatePipeline(withPixel(wrongType))
            && !device.CreatePipeline(withPixel(wrongCount))
            && !device.CreatePipeline(withPixel(wrongKind))
            && !device.CreatePipeline(withPixel(wrongStage))
            && !device.CreatePipeline(withPixel(duplicate))
            && !device.CreatePipeline(withPixel(missing))
            && !device.CreatePipeline(undeclared);

        BufferDescription validDescription;
        validDescription.SizeBytes = 32;
        validDescription.StrideBytes = 16;
        validDescription.Usage = static_cast<BufferUsage>(
            static_cast<Engine::u32>(BufferUsage::Structured)
            | static_cast<Engine::u32>(BufferUsage::CopyDest));
        BufferDescription wrongUsageDescription = validDescription;
        wrongUsageDescription.Usage = BufferUsage::CopyDest;
        const auto withExtraUsage = [](BufferDescription description, BufferUsage extra)
        {
            description.Usage = static_cast<BufferUsage>(
                static_cast<Engine::u32>(description.Usage)
                | static_cast<Engine::u32>(extra));
            return description;
        };
        BufferDescription copySourceDescription = validDescription;
        copySourceDescription.Usage = static_cast<BufferUsage>(
            static_cast<Engine::u32>(BufferUsage::Structured)
            | static_cast<Engine::u32>(BufferUsage::CopySource));
        BufferDescription bothCopyDescription = withExtraUsage(
            copySourceDescription, BufferUsage::CopyDest);
        const BufferDescription vertexUsageDescription = withExtraUsage(
            validDescription, BufferUsage::Vertex);
        const BufferDescription indexDescription = withExtraUsage(validDescription, BufferUsage::Index);
        const BufferDescription constantDescription = withExtraUsage(validDescription, BufferUsage::Constant);
        const BufferDescription indirectDescription = withExtraUsage(validDescription, BufferUsage::IndirectArgs);
        const BufferDescription accelerationDescription = withExtraUsage(
            validDescription, BufferUsage::AccelerationStructure);
        BufferDescription unknownUsageDescription = validDescription;
        unknownUsageDescription.Usage = static_cast<BufferUsage>(
            static_cast<Engine::u32>(validDescription.Usage) | (1u << 31u));
        BufferDescription wrongStrideDescription = validDescription;
        wrongStrideDescription.StrideBytes = 8;
        BufferDescription wrongShapeDescription = validDescription;
        wrongShapeDescription.SizeBytes = 20;
        BufferDescription writableDescription = validDescription;
        writableDescription.Usage = static_cast<BufferUsage>(
            static_cast<Engine::u32>(validDescription.Usage)
            | static_cast<Engine::u32>(BufferUsage::Storage));
        BufferDescription cpuVisibleDescription = validDescription;
        cpuVisibleDescription.CpuAccess = BufferCpuAccess::Write;
        BufferDescription cpuReadableDescription = validDescription;
        cpuReadableDescription.CpuAccess = BufferCpuAccess::Read;
        OwnershipTestBuffer valid(301, ResourceState::ShaderResource, validDescription);
        OwnershipTestBuffer validB(301, ResourceState::ShaderResource, validDescription);
        OwnershipTestBuffer foreign(302, ResourceState::ShaderResource, validDescription);
        OwnershipTestBuffer wrongUsage(301, ResourceState::ShaderResource, wrongUsageDescription);
        OwnershipTestBuffer vertexUsage(301, ResourceState::ShaderResource, vertexUsageDescription);
        OwnershipTestBuffer indexUsage(301, ResourceState::ShaderResource, indexDescription);
        OwnershipTestBuffer constantUsage(301, ResourceState::ShaderResource, constantDescription);
        OwnershipTestBuffer indirectUsage(301, ResourceState::ShaderResource, indirectDescription);
        OwnershipTestBuffer accelerationUsage(301, ResourceState::ShaderResource, accelerationDescription);
        OwnershipTestBuffer unknownUsage(301, ResourceState::ShaderResource, unknownUsageDescription);
        OwnershipTestBuffer wrongStride(301, ResourceState::ShaderResource, wrongStrideDescription);
        OwnershipTestBuffer wrongShape(301, ResourceState::ShaderResource, wrongShapeDescription);
        OwnershipTestBuffer writable(301, ResourceState::ShaderResource, writableDescription);
        OwnershipTestBuffer cpuVisible(301, ResourceState::ShaderResource, cpuVisibleDescription);
        OwnershipTestBuffer wrongState(301, ResourceState::CopyDest, validDescription);

        Engine::Scope<CommandList> list = device.CreateCommandList(
            QueueType::Graphics, "fixed-structured-buffer-contract");
        auto* recording = dynamic_cast<SampledTextureTableTestCommandList*>(list.get());
        bool lifecycle = false;
        if (list && recording && pipeline && ordinaryPipeline && list->Begin())
        {
            const bool beforePipelineRejected = !list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->SetGraphicsPipeline(*pipeline);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool missingRejected = recording->DrawCount == 0;
            const bool invalidBuffersRejected = !list->BindGraphicsReadOnlyStructuredBuffer(foreign)
                && !list->BindGraphicsReadOnlyStructuredBuffer(wrongUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(vertexUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(indexUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(constantUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(indirectUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(accelerationUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(unknownUsage)
                && !list->BindGraphicsReadOnlyStructuredBuffer(wrongStride)
                && !list->BindGraphicsReadOnlyStructuredBuffer(wrongShape)
                && !list->BindGraphicsReadOnlyStructuredBuffer(writable)
                && !list->BindGraphicsReadOnlyStructuredBuffer(cpuVisible)
                && !list->BindGraphicsReadOnlyStructuredBuffer(wrongState);
            const bool validBound = list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool declaringDraw = recording->DrawCount == 1;
            const bool invalidAfterValid = !list->BindGraphicsReadOnlyStructuredBuffer(wrongUsage);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool invalidClearedActive = recording->DrawCount == 1
                && recording->RetainedStructuredBufferCount() == 1;
            const bool reboundA = list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool reboundADraw = recording->DrawCount == 2;
            const bool validBBound = list->BindGraphicsReadOnlyStructuredBuffer(validB);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool reboundBDraw = recording->DrawCount == 3
                && recording->RetainedStructuredBufferCount() == 2;
            list->SetGraphicsPipeline(*ordinaryPipeline);
            const bool ordinaryRejectsBind = !list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool ordinaryDraw = recording->DrawCount == 4;
            list->SetGraphicsPipeline(*pipeline);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool staleRejected = recording->DrawCount == 4;
            const bool finalRebound = list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool ended = list->End();
            const bool afterEndBindRejected = !list->BindGraphicsReadOnlyStructuredBuffer(valid);
            list->DrawIndexed(3, 1, 0, 0, 0);
            const bool afterEndDrawRejected = recording->DrawCount == 5;
            const bool nextRecordingClearsRetention = list->Begin()
                && recording->RetainedStructuredBufferCount() == 0 && list->End();
            lifecycle = beforePipelineRejected && missingRejected && invalidBuffersRejected
                && validBound && declaringDraw && invalidAfterValid && invalidClearedActive
                && reboundA && reboundADraw && validBBound && reboundBDraw
                && ordinaryRejectsBind && ordinaryDraw && staleRejected && finalRebound
                && ended && afterEndBindRejected && afterEndDrawRejected
                && nextRecordingClearsRetention;
        }

        const bool bufferDescriptions = IsFixedReadOnlyStructuredBufferDescription(validDescription)
            && IsFixedReadOnlyStructuredBufferDescription(copySourceDescription)
            && IsFixedReadOnlyStructuredBufferDescription(bothCopyDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(wrongUsageDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(vertexUsageDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(indexDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(constantDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(indirectDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(accelerationDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(unknownUsageDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(wrongStrideDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(wrongShapeDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(writableDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(cpuVisibleDescription)
            && !IsFixedReadOnlyStructuredBufferDescription(cpuReadableDescription);
        return Expect(pipeline && ordinaryPipeline && malformedRejected,
                   "fixed structured-buffer pipelines require one exact pixel t0 space3 StructuredBuffer<uint4> declaration")
            && Expect(bufferDescriptions,
                "fixed structured buffers require nonempty stride-16 immutable exact-shape descriptions")
            && Expect(!foreignDevice.OwnsResource(&valid) && lifecycle,
                "binding rejects foreign malformed missing and stale buffers while ordinary and rebound draws remain valid");
    }

    bool TestRhiSingleSlotVertexStrideContract()
    {
        using namespace Engine::RHI;

        // Independent oracle: keep the width table and 64-bit end calculation
        // local so this test cannot reproduce overflow through the RHI helper.
        const auto independentlyValid = [](const PipelineDescription& description)
        {
            if (description.VertexInputs.empty()) return description.VertexStrideBytes == 0;
            if (description.VertexStrideBytes == 0) return false;
            for (const VertexInputAttribute& input : description.VertexInputs)
            {
                Engine::u32 width = 0;
                if (input.AttributeFormat == Format::R32G32Float) width = 8;
                else if (input.AttributeFormat == Format::R32G32B32Float) width = 12;
                else if (input.AttributeFormat == Format::R32G32B32A32Float) width = 16;
                else return false;
                const Engine::u64 end = static_cast<Engine::u64>(input.OffsetBytes) + width;
                if (input.InputSlot != 0 || input.InputRate != VertexInputRate::PerVertex
                    || input.InstanceStepRate != 0 || end > std::numeric_limits<Engine::u32>::max()
                    || end > description.VertexStrideBytes) return false;
            }
            return true;
        };

        ShaderDescription vertexDescription;
        vertexDescription.Stage = ShaderStage::Vertex;
        ShaderDescription pixelDescription;
        pixelDescription.Stage = ShaderStage::Pixel;
        SampledTextureTableBinding tableDeclaration;
        tableDeclaration.Capacity = 2;
        pixelDescription.Reflection = {
            { "ReadOnlyTextures", 't', 0, 1, ShaderStage::Pixel, "Texture2D", "float32x4", 2, 0, 1, 4 },
            { "ReadOnlySamplers", 's', 0, 1, ShaderStage::Pixel, "SamplerState", "sampler", 2, 0, 0, 0 }
        };
        SampledTextureTableTestShader vertexShader(vertexDescription), pixelShader(pixelDescription);

        PipelineDescription legacy;
        legacy.VertexShader = &vertexShader;
        legacy.PixelShader = &pixelShader;
        legacy.VertexInputs = {
            { "POSITION", 0, Format::R32G32B32Float, 0, 0 },
            { "COLOR", 0, Format::R32G32B32Float, 0, 12 },
            { "TEXCOORD", 0, Format::R32G32Float, 0, 24 }
        };
        legacy.VertexStrideBytes = 32;
        legacy.ConstantBufferBindings = {{ 0, 0, ShaderStage::AllGraphics }};
        legacy.SampledTextureTable = tableDeclaration;

        PipelineDescription upcoming = legacy;
        upcoming.VertexInputs.push_back({ "NORMAL", 0, Format::R32G32B32Float, 0, 32 });
        upcoming.VertexStrideBytes = 44;
        PipelineDescription withTangent = upcoming;
        withTangent.VertexInputs.push_back({ "TANGENT", 0, Format::R32G32B32A32Float, 0, 44 });
        withTangent.VertexStrideBytes = 60;
        PipelineDescription clippedTangent = withTangent;
        clippedTangent.VertexStrideBytes = 59;
        PipelineDescription padded = legacy;
        padded.VertexStrideBytes = 48;
        PipelineDescription empty = legacy;
        empty.VertexInputs.clear();
        empty.VertexStrideBytes = 0;

        PipelineDescription zeroStride = legacy;
        zeroStride.VertexStrideBytes = 0;
        PipelineDescription undersized = upcoming;
        undersized.VertexStrideBytes = 43;
        PipelineDescription overflow = legacy;
        overflow.VertexInputs = {{ "POSITION", 0, Format::R32G32B32Float, 0,
            std::numeric_limits<Engine::u32>::max() - 7 }};
        PipelineDescription unsupportedFormat = legacy;
        unsupportedFormat.VertexInputs[0].AttributeFormat = Format::R8Unorm;
        PipelineDescription unsupportedSlot = legacy;
        unsupportedSlot.VertexInputs[0].InputSlot = 1;
        PipelineDescription unsupportedRate = legacy;
        unsupportedRate.VertexInputs[0].InputRate = VertexInputRate::PerInstance;
        unsupportedRate.VertexInputs[0].InstanceStepRate = 1;
        PipelineDescription nonzeroEmptyStride = empty;
        nonzeroEmptyStride.VertexStrideBytes = 32;

        const std::array<const PipelineDescription*, 13> cases {{
            &legacy, &upcoming, &withTangent, &clippedTangent, &padded, &empty, &zeroStride, &undersized, &overflow,
            &unsupportedFormat, &unsupportedSlot, &unsupportedRate, &nonzeroEmptyStride
        }};
        const bool oracleAgreement = std::all_of(cases.begin(), cases.end(), [&](const PipelineDescription* description)
        {
            return IsValidVertexInputLayout(*description) == independentlyValid(*description);
        });

        SampledTextureTableTestDevice device(301);
        Engine::Scope<Pipeline> legacyPipeline = device.CreatePipeline(legacy);
        Engine::Scope<Pipeline> upcomingPipeline = device.CreatePipeline(upcoming);
        Engine::Scope<Pipeline> paddedPipeline = device.CreatePipeline(padded);
        Engine::Scope<Pipeline> emptyPipeline = device.CreatePipeline(empty);
        const bool invalidRejected = !device.CreatePipeline(zeroStride) && !device.CreatePipeline(undersized)
            && !device.CreatePipeline(overflow) && !device.CreatePipeline(unsupportedFormat)
            && !device.CreatePipeline(unsupportedSlot) && !device.CreatePipeline(unsupportedRate)
            && !device.CreatePipeline(nonzeroEmptyStride);
        const bool validationWasTransactional = invalidRejected
            && device.NativePipelineCreationCount == 4 && device.SubmissionCount == 0;

        TextureDescription sampled;
        sampled.Usage = TextureUsage::ShaderResource;
        const Engine::Ref<Texture> error = Engine::CreateRef<OwnershipTestTexture>(
            301, ResourceState::ShaderResource, sampled);
        Engine::Scope<TextureBindingTable> table = TextureBindingTable::Create(
            device, { 2, error, TextureSampler::LinearClamp });
        BufferDescription wrongVertexDescription;
        wrongVertexDescription.StrideBytes = 44;
        wrongVertexDescription.Usage = BufferUsage::Vertex;
        BufferDescription matchingVertexDescription = wrongVertexDescription;
        matchingVertexDescription.StrideBytes = 32;
        OwnershipTestBuffer wrongVertex(301, ResourceState::ShaderResource, wrongVertexDescription);
        OwnershipTestBuffer matchingVertex(301, ResourceState::ShaderResource, matchingVertexDescription);
        Engine::Scope<CommandList> list = device.CreateCommandList(QueueType::Graphics, "vertex-stride-contract");
        auto* recording = dynamic_cast<SampledTextureTableTestCommandList*>(list.get());
        bool recordingFlow = false;
        if (list && recording && legacyPipeline && table && list->Begin())
        {
            list->SetGraphicsPipeline(*legacyPipeline);
            const bool tableBound = list->BindGraphicsSampledTextureTable(*table);
            list->SetVertexBuffer(0, wrongVertex);
            list->DrawIndexed(3, 1, 0, 0, 0);
            list->SetVertexBuffer(0, matchingVertex);
            list->DrawIndexed(3, 1, 0, 0, 0);
            recordingFlow = tableBound && list->End();
        }
        const CompletionToken submission = recordingFlow ? device.Submit(*list) : CompletionToken {};
        const bool lifecycle = recording && recording->VertexBindingCount == 1 && recording->DrawCount == 1
            && submission.IsValid() && device.SubmissionCount == 1;

        return Expect(oracleAgreement && independentlyValid(legacy) && independentlyValid(upcoming)
                && independentlyValid(padded) && independentlyValid(empty),
                "an independent width oracle accepts legacy 32-byte, upcoming 44-byte, padded, and empty zero-stride layouts")
            && Expect(!independentlyValid(zeroStride) && !independentlyValid(undersized)
                    && !independentlyValid(overflow) && !independentlyValid(unsupportedFormat)
                    && !independentlyValid(unsupportedSlot) && !independentlyValid(unsupportedRate)
                    && !independentlyValid(nonzeroEmptyStride),
                "zero undersized overflow multi-slot instanced unknown-format and nonzero-empty layouts reject")
            && Expect(legacyPipeline && upcomingPipeline && paddedPipeline && emptyPipeline
                    && validationWasTransactional,
                "invalid layouts fail before native pipeline creation recording or submission mutation")
            && Expect(lifecycle,
                "a mismatched vertex buffer stride records no binding or draw before the matching legacy stride completes one submission");
    }

    class BufferOwnershipTestBuffer final : public Engine::RHI::Buffer
    {
    public:
        explicit BufferOwnershipTestBuffer(std::string name = "ownership")
        {
            m_Description.DebugName = std::move(name);
            m_Description.SizeBytes = 4096;
            m_Description.Usage = static_cast<Engine::RHI::BufferUsage>(
                static_cast<Engine::u32>(Engine::RHI::BufferUsage::CopySource)
                | static_cast<Engine::u32>(Engine::RHI::BufferUsage::CopyDest));
            m_Description.InitialState = Engine::RHI::ResourceState::CopyDest;
        }
        const Engine::RHI::BufferDescription& GetDescription() const override { return m_Description; }
        void* Map() override { return nullptr; }
        void Unmap() override {}
    private:
        Engine::RHI::BufferDescription m_Description;
    };

    class BufferOwnershipContractList final : public Engine::RHI::CommandList
    {
    public:
        BufferOwnershipContractList(Engine::RHI::BufferOwnershipTracker& tracker, Engine::RHI::QueueType requested,
            bool copyIndependent, bool computeIndependent)
            : m_Tracker(tracker), m_Requested(requested), m_CopyIndependent(copyIndependent), m_ComputeIndependent(computeIndependent) {}

        Engine::RHI::QueueType GetQueueType() const override { return m_Requested; }
        bool Begin() override { if (m_Recording) return false; m_Recording = true; m_Operation.reset(); return true; }
        bool End() override { if (!m_Recording) return false; m_Recording = false; return true; }
        void BeginDebugMarker(std::string_view) override {}
        void EndDebugMarker() override {}
        bool BindViewportOutputs(Engine::RHI::Texture&, Engine::RHI::Texture*) override { return false; }
        bool ClearViewportOutputs(const Engine::RHI::ViewportClear&) override { return false; }
        bool TransitionTexture(Engine::RHI::Texture&, Engine::RHI::ResourceState) override { return false; }
        bool TransitionBuffer(Engine::RHI::Buffer& buffer, Engine::RHI::ResourceState state) override
        {
            return m_Recording && m_Tracker.CanUse(&buffer)
                && Engine::RHI::IsBufferStateCompatible(buffer.GetDescription().Usage, buffer.GetDescription().CpuAccess, state);
        }
        bool ReleaseBufferOwnership(const Engine::RHI::BufferOwnershipRelease& release) override
        {
            if (!m_Recording || m_Operation) return false;
            Engine::RHI::RecordedBufferOwnershipOperation operation;
            if (!m_Tracker.RecordRelease(release, Resolve(m_Requested), Resolve(release.SourceQueue),
                Resolve(release.DestinationQueue), operation)) return false;
            m_Operation = operation;
            return true;
        }
        bool AcquireBufferOwnership(const Engine::RHI::BufferOwnershipAcquire& acquire) override
        {
            if (!m_Recording || m_Operation) return false;
            Engine::RHI::RecordedBufferOwnershipOperation operation;
            if (!m_Tracker.RecordAcquire(acquire, Resolve(m_Requested), Resolve(acquire.SourceQueue),
                Resolve(acquire.DestinationQueue), operation)) return false;
            m_Operation = operation;
            ++AcquireTransitionCount;
            return true;
        }
        void SetGraphicsPipeline(Engine::RHI::Pipeline&) override {}
        void SetGraphicsConstantBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetViewport(const Engine::RHI::Viewport&) override {}
        void SetScissorRect(const Engine::RHI::ScissorRect&) override {}
        void SetVertexBuffer(Engine::u32, Engine::RHI::Buffer&) override {}
        void SetIndexBuffer(Engine::RHI::Buffer&, Engine::RHI::IndexFormat) override {}
        bool CopyBuffer(Engine::RHI::Buffer& destination, Engine::u64, Engine::RHI::Buffer& source, Engine::u64, Engine::u64) override
        {
            return m_Recording && m_Tracker.CanUse(&destination) && m_Tracker.CanUse(&source);
        }
        void DrawIndexed(Engine::u32, Engine::u32, Engine::u32, int, Engine::u32) override {}
        bool ResetQueryPool(Engine::RHI::QueryPool&, Engine::u32, Engine::u32) override { return false; }
        bool WriteTimestamp(Engine::RHI::QueryPool&, Engine::u32) override { return false; }
        bool ResolveQueryPool(Engine::RHI::QueryPool&, Engine::u32, Engine::u32) override { return false; }

        const std::optional<Engine::RHI::RecordedBufferOwnershipOperation>& Operation() const { return m_Operation; }
        int AcquireTransitionCount = 0;

    private:
        Engine::RHI::QueueType Resolve(Engine::RHI::QueueType requested) const
        {
            if (requested == Engine::RHI::QueueType::Copy && !m_CopyIndependent) return Engine::RHI::QueueType::Graphics;
            if (requested == Engine::RHI::QueueType::Compute && !m_ComputeIndependent) return Engine::RHI::QueueType::Graphics;
            return requested;
        }

        Engine::RHI::BufferOwnershipTracker& m_Tracker;
        Engine::RHI::QueueType m_Requested;
        bool m_CopyIndependent;
        bool m_ComputeIndependent;
        bool m_Recording = false;
        std::optional<Engine::RHI::RecordedBufferOwnershipOperation> m_Operation;
    };

    bool TestRhiBufferOwnershipLifecycleContract()
    {
        using namespace Engine::RHI;
        BufferOwnershipTracker tracker;
        BufferOwnershipTestBuffer buffer, foreign("foreign"), second("second");
        const bool registered = tracker.Register(buffer, QueueType::Graphics, ResourceState::CopyDest)
            && tracker.Register(second, QueueType::Graphics, ResourceState::CopyDest);
        BufferOwnershipRelease release { &buffer, QueueType::Graphics, QueueType::Copy,
            ResourceState::CopyDest, ResourceState::CopySource };
        BufferOwnershipContractList source(tracker, QueueType::Graphics, true, true);
        QueueType owner = QueueType::Copy;
        ResourceState state = ResourceState::Unknown;

        const bool invalidRecording = source.Begin()
            && !source.ReleaseBufferOwnership({ nullptr, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource })
            && !source.ReleaseBufferOwnership({ &foreign, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource })
            && !source.ReleaseBufferOwnership({ &buffer, QueueType::Graphics, QueueType::Graphics, ResourceState::CopyDest, ResourceState::CopySource })
            && !source.ReleaseBufferOwnership({ &buffer, QueueType::Copy, QueueType::Graphics, ResourceState::CopyDest, ResourceState::CopySource })
            && !source.ReleaseBufferOwnership({ &buffer, QueueType::Graphics, QueueType::Copy, ResourceState::Common, ResourceState::CopySource })
            && !source.ReleaseBufferOwnership({ &buffer, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::RenderTarget });
        const bool privateRecording = source.ReleaseBufferOwnership(release)
            && !source.ReleaseBufferOwnership(release)
            && tracker.QueryOwner(&buffer, owner) && owner == QueueType::Graphics
            && tracker.QueryState(&buffer, state) && state == ResourceState::CopyDest
            && !tracker.HasPending(&buffer) && source.End();
        const bool releaseValidated = source.Operation() && tracker.ValidateSubmission(*source.Operation(), {});
        const bool failedReleasePrivate = releaseValidated && !tracker.PublishRelease(*source.Operation(), {})
            && !tracker.HasPending(&buffer) && tracker.CanUse(&buffer);
        const CompletionToken releaseToken { 71, 5 };
        const bool releaseAccepted = tracker.PublishRelease(*source.Operation(), releaseToken)
            && tracker.HasPending(&buffer) && !tracker.CanUse(&buffer) && !tracker.CanDestroy(&buffer)
            && !tracker.QueryOwner(&buffer, owner) && !tracker.QueryState(&buffer, state)
            && !tracker.PublishOrdinaryState(buffer, ResourceState::Common);

        BufferOwnershipContractList blockedSource(tracker, QueueType::Graphics, true, true);
        BufferOwnershipContractList destination(tracker, QueueType::Copy, true, true);
        BufferOwnershipContractList unsupportedExpectedBefore(tracker, QueueType::Graphics, true, true);
        const bool expectedBeforeFailsClosed = unsupportedExpectedBefore.Begin()
            && !static_cast<CommandList&>(unsupportedExpectedBefore).TransitionBuffer(second, ResourceState::CopyDest, ResourceState::CopySource)
            && unsupportedExpectedBefore.End();
        BufferOwnershipAcquire acquire;
        static_cast<BufferOwnershipRelease&>(acquire) = release;
        acquire.ReleaseToken = releaseToken;
        BufferOwnershipAcquire wrongToken = acquire;
        wrongToken.ReleaseToken = { 72, 5 };
        BufferOwnershipAcquire zeroToken = acquire;
        zeroToken.ReleaseToken = {};
        BufferOwnershipAcquire mismatch = acquire;
        mismatch.After = ResourceState::Common;
        BufferOwnershipContractList wrongDestination(tracker, QueueType::Graphics, true, true);
        const bool pendingGuards = blockedSource.Begin() && !blockedSource.TransitionBuffer(buffer, ResourceState::Common)
            && !blockedSource.CopyBuffer(second, 0, buffer, 0, 4) && !blockedSource.ReleaseBufferOwnership(release)
            && blockedSource.End() && wrongDestination.Begin() && !wrongDestination.AcquireBufferOwnership(acquire)
            && wrongDestination.End() && destination.Begin() && !destination.AcquireBufferOwnership(zeroToken)
            && !destination.AcquireBufferOwnership(wrongToken) && !destination.AcquireBufferOwnership(mismatch)
            && destination.AcquireBufferOwnership(acquire) && !destination.AcquireBufferOwnership(acquire) && destination.End();
        const bool failedAcquirePersistent = destination.Operation()
            && !tracker.ValidateSubmission(*destination.Operation(), {})
            && !tracker.ValidateSubmission(*destination.Operation(), { { 72, 5 } })
            && !tracker.ValidateSubmission(*destination.Operation(), { releaseToken, releaseToken })
            && tracker.HasPending(&buffer) && !tracker.CanUse(&buffer);
        const bool acquireAccepted = tracker.ValidateSubmission(*destination.Operation(), { releaseToken })
            && tracker.PublishAcquire(*destination.Operation()) && !tracker.HasPending(&buffer)
            && tracker.QueryOwner(&buffer, owner) && owner == QueueType::Copy
            && tracker.QueryState(&buffer, state) && state == ResourceState::CopySource
            && tracker.CanUse(&buffer) && tracker.CanDestroy(&buffer) && destination.AcquireTransitionCount == 1;

        return Expect(registered && invalidRecording, "ownership release rejects null foreign same-effective wrong-queue state and usage inputs")
            && Expect(privateRecording && failedReleasePrivate, "release recording and failed acceptance publish no owner state or pending transfer")
            && Expect(releaseAccepted, "accepted release publishes only a token-bound pending transfer")
            && Expect(expectedBeforeFailsClosed, "an adapter without expected-before validation rejects instead of using its legacy transition")
            && Expect(pendingGuards, "pending transfer blocks ordinary transition copy second release and duplicate acquire recording")
            && Expect(failedAcquirePersistent, "missing foreign and duplicate release-token dependencies preserve pending state")
            && Expect(acquireAccepted, "accepted exact-token acquire publishes destination owner and state exactly once");
    }

    bool TestRhiBufferOwnershipRecoveryAndAdapterSeams()
    {
        using namespace Engine::RHI;
        BufferOwnershipTracker tracker;
        BufferOwnershipTestBuffer first("recover-first"), second("recover-second"), fallback("fallback");
        tracker.Register(first, QueueType::Graphics, ResourceState::CopyDest);
        tracker.Register(second, QueueType::Graphics, ResourceState::CopyDest);
        tracker.Register(fallback, QueueType::Graphics, ResourceState::CopyDest);
        const BufferOwnershipRelease firstRelease { &first, QueueType::Graphics, QueueType::Copy,
            ResourceState::CopyDest, ResourceState::CopySource };
        const BufferOwnershipRelease secondRelease { &second, QueueType::Graphics, QueueType::Compute,
            ResourceState::CopyDest, ResourceState::Common };
        RecordedBufferOwnershipOperation firstOperation, secondOperation, fallbackOperation;
        const CompletionToken firstToken { 81, 7 }, secondToken { 81, 8 };
        const bool pending = tracker.RecordRelease(firstRelease, QueueType::Graphics, QueueType::Graphics, QueueType::Copy, firstOperation)
            && tracker.RecordRelease(secondRelease, QueueType::Graphics, QueueType::Graphics, QueueType::Compute, secondOperation)
            && tracker.PublishRelease(firstOperation, firstToken) && tracker.PublishRelease(secondOperation, secondToken);
        PendingBufferOwnershipTransfer pendingSnapshot;
        const bool compensationPlan = tracker.QueryPending(&first, pendingSnapshot)
            && pendingSnapshot.Resource == &first && pendingSnapshot.Source == QueueType::Graphics
            && pendingSnapshot.Destination == QueueType::Copy && pendingSnapshot.Before == ResourceState::CopyDest
            && pendingSnapshot.After == ResourceState::CopySource && pendingSnapshot.ReleaseToken.DeviceId == firstToken.DeviceId
            && pendingSnapshot.ReleaseToken.SubmissionId == firstToken.SubmissionId;
        QueueType owner = QueueType::Copy;
        ResourceState state = ResourceState::Unknown;
        const bool exactRecovery = !tracker.Recover(first, secondToken, CompletionStatus::Complete)
            && !tracker.Recover(first, firstToken, CompletionStatus::Incomplete)
            && tracker.Recover(first, firstToken, CompletionStatus::Complete)
            && tracker.QueryOwner(&first, owner) && owner == QueueType::Graphics
            && tracker.QueryState(&first, state) && state == ResourceState::CopyDest
            && !tracker.HasPending(&first) && tracker.HasPending(&second)
            && tracker.Recover(second, secondToken, CompletionStatus::Complete) && !tracker.HasPending(&second);
        const BufferOwnershipRelease fallbackRelease { &fallback, QueueType::Graphics, QueueType::Copy,
            ResourceState::CopyDest, ResourceState::CopySource };
        const bool vulkanFallback = !tracker.RecordRelease(fallbackRelease, QueueType::Graphics,
            QueueType::Graphics, QueueType::Graphics, fallbackOperation) && !tracker.HasPending(&fallback);
        const bool liveRemoval = tracker.Unregister(fallback) && !tracker.IsLive(&fallback) && !tracker.CanUse(&fallback);
        const bool d3d12Policy = GetNVRHID3D12BufferOwnershipBarrier(BufferOwnershipOperationType::Release)
                == NVRHID3D12BufferOwnershipBarrier::None
            && GetNVRHID3D12BufferOwnershipBarrier(BufferOwnershipOperationType::Acquire)
                == NVRHID3D12BufferOwnershipBarrier::PortableStateTransition;
        return Expect(pending && compensationPlan && exactRecovery, "recovery snapshot preserves the exact token and reversible source destination state plan")
            && Expect(vulkanFallback && liveRemoval, "same-effective Vulkan-style graphics fallback never enters transfer state and dead wrappers unregister")
            && Expect(d3d12Policy, "D3D12 release emits no ownership barrier while acquire requires the portable state transition");
    }

    class TextureOwnershipTestTexture final : public Engine::RHI::Texture
    {
    public:
        explicit TextureOwnershipTestTexture(Engine::RHI::TextureDescription description = {})
        {
            if (description.Extent.Width == 0)
            {
                description.Extent = { 4, 4 };
                description.TextureFormat = Engine::RHI::Format::R8G8B8A8Unorm;
                description.Usage = static_cast<Engine::RHI::TextureUsage>(static_cast<Engine::u32>(Engine::RHI::TextureUsage::CopyDest) | static_cast<Engine::u32>(Engine::RHI::TextureUsage::CopySource));
            }
            m_Description = std::move(description);
        }
        const Engine::RHI::TextureDescription& GetDescription() const override { return m_Description; }
    private: Engine::RHI::TextureDescription m_Description;
    };

    bool TestRhiTextureOwnershipLifecycleContract()
    {
        using namespace Engine::RHI;
        TextureOwnershipTracker tracker;
        TextureOwnershipTestTexture texture, foreign;
        TextureDescription unsupportedDescription = texture.GetDescription();
        unsupportedDescription.MipLevels = 2;
        TextureOwnershipTestTexture multiMip(unsupportedDescription);
        TextureDescription unsupportedLayerDescription = texture.GetDescription();
        unsupportedLayerDescription.ArrayLayers = 2;
        TextureOwnershipTestTexture unsupportedLayer(unsupportedLayerDescription);
        TextureDescription multisampledDescription = texture.GetDescription();
        multisampledDescription.SampleCount = 4;
        multisampledDescription.Usage = static_cast<TextureUsage>(
            static_cast<Engine::u32>(TextureUsage::RenderTarget) | static_cast<Engine::u32>(TextureUsage::CopySource));
        TextureOwnershipTestTexture multisampled(multisampledDescription);
        TextureDescription incompatibleDescription = texture.GetDescription();
        incompatibleDescription.Usage = TextureUsage::CopyDest;
        TextureOwnershipTestTexture incompatible(incompatibleDescription);
        TextureOwnershipTestTexture common;
        const TextureOwnershipRelease release { &texture, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource };
        RecordedTextureOwnershipOperation op;
        const CompletionToken releaseToken { 73, 1 };
        TextureOwnershipAcquire acquire; static_cast<TextureOwnershipRelease&>(acquire) = release; acquire.ReleaseToken = releaseToken;
        QueueType owner = QueueType::Copy; ResourceState state = ResourceState::Unknown;
        const bool multiMipTracked = tracker.Register(multiMip, QueueType::Graphics, ResourceState::CopyDest)
            && tracker.QueryOwner(&multiMip, owner) && owner == QueueType::Graphics
            && tracker.QueryState(&multiMip, state) && state == ResourceState::CopyDest
            && tracker.PublishOrdinaryState(multiMip, ResourceState::CopySource)
            && tracker.QueryState(&multiMip, state) && state == ResourceState::CopySource
            && !tracker.RecordRelease({ &multiMip, QueueType::Graphics, QueueType::Copy,
                    ResourceState::CopySource, ResourceState::CopyDest },
                QueueType::Graphics, QueueType::Graphics, QueueType::Copy, op);
        // A multisampled target is tracked like any other but never changes queue.
        const bool multisampledTracked = tracker.Register(multisampled, QueueType::Graphics, ResourceState::RenderTarget)
            && tracker.QueryState(&multisampled, state) && state == ResourceState::RenderTarget
            && !tracker.RecordRelease({ &multisampled, QueueType::Graphics, QueueType::Copy,
                    ResourceState::RenderTarget, ResourceState::CopySource },
                QueueType::Graphics, QueueType::Graphics, QueueType::Copy, op);
        const bool rejected = !tracker.Register(unsupportedLayer, QueueType::Graphics, ResourceState::CopyDest)
            && !tracker.Register(foreign, QueueType::Graphics, ResourceState::Unknown)
            && tracker.Register(common, QueueType::Graphics, ResourceState::Common)
            && !tracker.RecordRelease(release, QueueType::Graphics, QueueType::Graphics, QueueType::Graphics, op)
            && !tracker.RecordRelease({ &foreign, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource }, QueueType::Graphics, QueueType::Graphics, QueueType::Copy, op)
            && !tracker.Register(incompatible, QueueType::Graphics, ResourceState::CopySource)
            && tracker.Register(incompatible, QueueType::Graphics, ResourceState::CopyDest)
            && !tracker.RecordRelease({ &incompatible, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource }, QueueType::Graphics, QueueType::Graphics, QueueType::Copy, op);
        const bool released = tracker.Register(texture, QueueType::Graphics, ResourceState::CopyDest)
            && tracker.RecordRelease(release, QueueType::Graphics, QueueType::Graphics, QueueType::Copy, op)
            && tracker.ValidateSubmission(op, {}) && tracker.PublishRelease(op, releaseToken)
            && tracker.HasPending(&texture) && !tracker.CanUse(&texture) && !tracker.CanDestroy(&texture)
            && !tracker.QueryOwner(&texture, owner) && !tracker.QueryState(&texture, state)
            && !tracker.PublishOrdinaryState(texture, ResourceState::CopySource);
        RecordedTextureOwnershipOperation acquireOp;
        const bool acquired = tracker.RecordAcquire(acquire, QueueType::Copy, QueueType::Graphics, QueueType::Copy, acquireOp)
            && !tracker.RecordAcquire({ &texture, QueueType::Graphics, QueueType::Copy, ResourceState::CopyDest, ResourceState::CopySource, { 73, 2 } }, QueueType::Copy, QueueType::Graphics, QueueType::Copy, op)
            && !tracker.ValidateSubmission(acquireOp, {}) && !tracker.ValidateSubmission(acquireOp, { releaseToken, releaseToken })
            && tracker.ValidateSubmission(acquireOp, { releaseToken })
            && tracker.PublishAcquire(acquireOp) && !tracker.HasPending(&texture)
            && tracker.QueryOwner(&texture, owner) && owner == QueueType::Copy
            && tracker.QueryState(&texture, state) && state == ResourceState::CopySource;
        PendingTextureOwnershipTransfer recoverySnapshot;
        const bool recoverySetup = tracker.PublishOrdinaryState(texture, ResourceState::CopyDest)
            && tracker.RecordRelease({ &texture, QueueType::Copy, QueueType::Graphics, ResourceState::CopyDest, ResourceState::CopySource },
                QueueType::Copy, QueueType::Copy, QueueType::Graphics, op)
            && tracker.PublishRelease(op, { 73, 2 }) && tracker.HasPending(&texture)
            && tracker.QueryPending(&texture, recoverySnapshot) && recoverySnapshot.Resource == &texture
            && recoverySnapshot.Source == QueueType::Copy && recoverySnapshot.Destination == QueueType::Graphics
            && recoverySnapshot.Before == ResourceState::CopyDest && recoverySnapshot.After == ResourceState::CopySource
            && recoverySnapshot.ReleaseToken.DeviceId == 73 && recoverySnapshot.ReleaseToken.SubmissionId == 2
            && !tracker.Recover(texture, { 73, 1 }, CompletionStatus::Complete)
            && !tracker.Recover(texture, { 73, 2 }, CompletionStatus::Incomplete)
            && tracker.Recover(texture, { 73, 2 }, CompletionStatus::Complete)
            && tracker.QueryOwner(&texture, owner) && owner == QueueType::Copy
            && tracker.QueryState(&texture, state) && state == ResourceState::CopyDest;
        const bool passed = multiMipTracked && multisampledTracked && rejected && released && acquired && recoverySetup;
        return passed;
    }

    bool TestVulkanQueueAdmissionPolicy()
    {
        using namespace Engine::RHI;
        const VulkanQueueAdmission fallback {};
        const VulkanQueueAdmission sameFamily { true, true, 3, 3, 3 };
        const VulkanQueueAdmission splitFamilies { true, true, 0, 2, 1 };
        const QueueResolution fallbackCopy = ResolveVulkanQueue(fallback, QueueType::Copy);
        const QueueResolution sameCompute = ResolveVulkanQueue(sameFamily, QueueType::Compute);
        const QueueResolution splitCopy = ResolveVulkanQueue(splitFamilies, QueueType::Copy);
        const bool resolution = ResolveVulkanQueue(fallback, QueueType::Graphics).Independent
            && fallbackCopy.Requested == QueueType::Copy && fallbackCopy.Effective == QueueType::Graphics
            && !fallbackCopy.Independent && sameCompute.Effective == QueueType::Compute && sameCompute.Independent
            && splitCopy.Effective == QueueType::Copy && splitCopy.Independent;
        const bool policy = VulkanQueuesMayShareResources(fallback, QueueType::Graphics, QueueType::Copy)
            && VulkanQueuesMayShareResources(sameFamily, QueueType::Graphics, QueueType::Compute)
            && !VulkanQueuesMayShareResources(splitFamilies, QueueType::Graphics, QueueType::Copy)
            && !VulkanQueuesMayShareResources(splitFamilies, QueueType::Copy, QueueType::Compute);
        return Expect(resolution && policy, "Vulkan queue admission resolves fallback and rejects only different-family shared resources");
    }

}

bool TestPresentationPolicyResolverRejectsReplacementModes()
{
    using namespace Engine;
    const auto synchronized = ResolveVulkanPresentationPolicy(PresentationPolicy::Synchronized, { 1, 2, 3 }, 2, 0);
    const auto immediate = ResolveVulkanPresentationPolicy(PresentationPolicy::TearingAllowed, { 1, 2, 3, 0 }, 2, 0);
    const auto fifoFallback = ResolveVulkanPresentationPolicy(PresentationPolicy::TearingAllowed, { 1, 2, 3 }, 2, 0);
    return Expect(synchronized.Actual == PresentationActualMode::VulkanFifo && synchronized.FallbackReason == "none",
            "synchronized Vulkan policy resolves FIFO")
        && Expect(immediate.Actual == PresentationActualMode::VulkanImmediate && immediate.FallbackReason == "none",
            "TearingAllowed selects IMMEDIATE only when supported")
        && Expect(fifoFallback.Actual == PresentationActualMode::VulkanFifo
                && fifoFallback.FallbackReason.find("without replacement") != std::string::npos,
            "TearingAllowed falls back to FIFO instead of MAILBOX or FIFO_RELAXED");
}

bool TestPresentationPolicyFallbackTransitionAppliesOnce()
{
    using namespace Engine;
    PresentationPolicyTransitionState transition;
    transition.Request(PresentationPolicy::TearingAllowed);
    const bool firstPending = transition.IsPending();
    // Model an unsupported backend committing FIFO/synchronized while retaining
    // TearingAllowed as the last applied request.
    transition.Commit();
    const bool stableAcrossFrames = !transition.IsPending() && transition.Generation == 1;
    for (int frame = 0; frame != 8; ++frame)
        if (transition.IsPending()) return Expect(false, "unsupported presentation fallback is not retried every frame");
    transition.Request(PresentationPolicy::Synchronized);
    const bool changedRequestPending = transition.IsPending();
    transition.Commit();
    return Expect(firstPending && stableAcrossFrames && changedRequestPending && transition.Generation == 2,
        "presentation transition records requested fallback once and generations only real requests");
}

class DetachCountingLayer final : public Engine::Layer
{
public:
    explicit DetachCountingLayer(int& detachCount)
        : Engine::Layer("DetachCountingLayer"), m_DetachCount(detachCount)
    {
    }

    void OnDetach() override { ++m_DetachCount; }

private:
    int& m_DetachCount;
};

bool TestLayerStackClearDetachesExactlyOnce()
{
    int detachCount = 0;
    {
        Engine::LayerStack layers;
        layers.PushLayer(Engine::CreateScope<DetachCountingLayer>(detachCount));
        layers.PushOverlay(Engine::CreateScope<DetachCountingLayer>(detachCount));
        layers.Clear();
        layers.Clear();
        if (!Expect(detachCount == 2, "explicit layer-stack clear detaches every layer exactly once"))
            return false;
    }
    return Expect(detachCount == 2, "an explicitly cleared layer stack stays detached during destruction");
}

// The Editor's new-project default under its default sun (30000 lux, a light
// grey-blue material) must be displayable: EV100 0 clipped the whole scene white.
static bool TestNewProjectExposureShowsDefaultSceneUnclipped()
{
    const Engine::RendererColorPipelineSettings settings = Engine::NewProjectColorPipelineSettings();
    const double litFace = 0.75 / 3.14159265358979 * 30000.0 * 0.7 * Engine::ManualExposureScale(settings);
    return Engine::IsValidRendererColorPipelineSettings(settings)
        && litFace > 0.18 && litFace < 1.0
        && Engine::RendererColorPipelineSettings {}.ManualExposureEV100 == 0.0;
}

// D3D12 binds the light payload as a root SRV, where GetDimensions is garbage:
// it made every lit pixel the magenta error colour.
static bool TestSceneShaderDoesNotQueryRootDescriptorSize()
{
    std::ifstream file("Engine/Shaders/EditorViewport.hlsl");
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return !source.empty() && source.find("SceneLightPayload.GetDimensions") == std::string::npos;
}

// A person's launch may change its graphics API and opens a message window, so nothing
// a script starts may count as one.
static bool TestUnattendedLaunchDecision()
{
    const auto unattended = [](const char* argument, bool headless, bool background)
    {
        char program[] = "Editor";
        std::string text = argument;
        char* values[] = { program, text.data() };
        Engine::ApplicationSpecification specification;
        specification.CommandLineArgs = { 2, values };
        specification.Window.Headless = headless;
        return Engine::IsUnattendedLaunch(specification, background);
    };
    using Engine::ResolveBackgroundWindow;
    return !unattended("--project=Game", false, ResolveBackgroundWindow(false, nullptr, false))
        && !unattended("--renderer-vulkan", false, ResolveBackgroundWindow(false, "0", true))
        && unattended("--project=Game", true, false)
        && unattended("--project=Game", false, ResolveBackgroundWindow(false, nullptr, true))
        && unattended("--project=Game", false, ResolveBackgroundWindow(false, "1", false))
        // Also when somebody asked to see the window of an automated run.
        && unattended("--smoke-test", false, ResolveBackgroundWindow(true, "0", false))
        && unattended("--capture-viewport", false, false)
        && unattended("--frame-pacing-benchmark", false, false)
        && unattended("--renderer-fallback-smoke=D3D12", false, false);
}

static bool TestProcessHasItsOwnTempFolder()
{
    // Canonical, because Windows gets a folder past MAX_PATH by its short name.
    return (std::filesystem::canonical(std::filesystem::temp_directory_path()) / "file").parent_path().filename()
        == Spiral::Tests::PrivateTempFolder::Name();
}

// The API of a start, for builds this machine cannot make. Rows: build, argument, expected.
static bool TestNativeApiChoice()
{
    constexpr auto D3D12 = Engine::RHI::Backend::NVRHID3D12;
    constexpr auto Vulkan = Engine::RHI::Backend::NVRHIVulkan;
    const struct { bool HasD3D12; bool HasVulkan; const char* Argument; Engine::RHI::Backend Expected; } rows[] = {
        { true, true, "--project=Game", D3D12 },
        { true, true, "--renderer-vulkan", Vulkan },
        { true, true, "--vulkan-render-smoke", Vulkan },
        { true, true, "--renderer-d3d12", D3D12 },
        { true, true, "--renderer-fallback-smoke=Vulkan", Vulkan },
        { true, true, "--renderer-fallback-smoke=D3D12", D3D12 },
        { true, false, "--project=Game", D3D12 },
        { true, false, "--renderer-fallback-smoke=Vulkan", D3D12 },
        { true, false, "--renderer-vulkan", Vulkan },
        { false, true, "--project=Game", Vulkan },
        { false, true, "--smoke-test", Vulkan },
        { false, true, "--renderer-fallback-smoke=D3D12", Vulkan },
        { false, true, "--renderer-d3d12", D3D12 },
    };
    for (const auto& row : rows)
    {
        char program[] = "Editor";
        std::string text = row.Argument;
        char* values[] = { program, text.data() };
        if (Engine::Renderer::ChooseNativeApi({ 2, values }, row.HasD3D12, row.HasVulkan) != row.Expected)
            return false;
    }
    return true;
}

static bool TestBackgroundWindowDecision()
{
    using Engine::ResolveBackgroundWindow;
    return !ResolveBackgroundWindow(true, "0", true) && !ResolveBackgroundWindow(false, "0", true)
        && ResolveBackgroundWindow(false, "1", false) && ResolveBackgroundWindow(false, nullptr, true)
        && ResolveBackgroundWindow(true, nullptr, false) && !ResolveBackgroundWindow(false, nullptr, false);
}


void SpiralTests::ReportSkipped(std::string_view reason)
{
    g_SkipReason = reason;
}

bool SpiralTests::MakeTestDirectoryPrivate(const std::filesystem::path& path)
{
#if defined(GE_PLATFORM_WINDOWS)
    return MakePackageTestDirectoryPrivate(path);
#else
    std::error_code error;
    std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, error);
    return !error;
#endif
}

#if defined(GE_PLATFORM_WINDOWS)
bool SpiralTests::CreateTestJunction(const std::filesystem::path& junction, const std::filesystem::path& target)
{
    return CreatePackageTestJunction(junction, target);
}
#endif

// --gltf-report <folder>: imports every .gltf and .glb below the folder into a throwaway
// registry and prints what came out, for Scripts/CheckGltfImport.py to compare with the files.
int ReportGltfImports(const std::filesystem::path& folder)
{
    using namespace Engine;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder))
        if (entry.path().extension() == ".gltf" || entry.path().extension() == ".glb")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const std::filesystem::path& file : files)
    {
        AssetRegistry registry;
        registry.SetCookedArtifactBasePath("output/tests/gltf-report");
        const GltfImportResult result = GltfImporter::Import(file, registry);
        std::cout << "GLTF\t" << file.generic_string() << '\t';
        MeshArtifact mesh;
        std::string error;
        if (!result.Succeeded || !ResolveMeshArtifact(registry, result.MeshAsset, mesh, error))
        {
            std::cout << "FAIL\t" << result.Error << error << '\n';
            continue;
        }
        double low[3] { 1e300, 1e300, 1e300 }, high[3] { -1e300, -1e300, -1e300 }, volume = 0.0;
        long long facing = 0;
        for (const MeshArtifactVertex& vertex : mesh.Vertices)
            for (size_t axis = 0; axis < 3; ++axis)
            {
                low[axis] = std::min<double>(low[axis], vertex.Position[axis]);
                high[axis] = std::max<double>(high[axis], vertex.Position[axis]);
            }
        for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3)
        {
            const MeshArtifactVertex& a = mesh.Vertices[mesh.Indices[index]];
            const float* p = a.Position;
            const float* q = mesh.Vertices[mesh.Indices[index + 1]].Position;
            const float* r = mesh.Vertices[mesh.Indices[index + 2]].Position;
            const double u[3] { q[0] - p[0], q[1] - p[1], q[2] - p[2] }, v[3] { r[0] - p[0], r[1] - p[1], r[2] - p[2] };
            const double n[3] { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
            volume += (p[0] * n[0] + p[1] * n[1] + p[2] * n[2]) / 6.0;
            const double with = n[0] * a.Normal[0] + n[1] * a.Normal[1] + n[2] * a.Normal[2];
            facing += with > 0.0 ? 1 : with < 0.0 ? -1 : 0;
        }
        std::cout << "OK\t" << std::setprecision(9) << result.PartCount << '\t' << result.TriangleCount;
        for (const double value : { low[0], low[1], low[2], high[0], high[1], high[2], volume })
            std::cout << '\t' << value;
        std::cout << '\t' << facing << '\t' << result.Materials.size();
        for (const MaterialAsset& material : result.Materials)
            std::cout << '\t' << material.BaseColor.X << ',' << material.BaseColor.Y << ',' << material.BaseColor.Z
                << ',' << material.Metallic << ',' << material.Roughness << ',' << material.TwoSided
                << ',' << (material.GetTexture(MaterialTextureSlot::BaseColor) != kInvalidAssetHandle)
                << ',' << (material.GetTexture(MaterialTextureSlot::Normal) != kInvalidAssetHandle);
        std::cout << '\n';
    }
    return 0;
}

int main(int argc, char** argv)
{
#if defined(_WIN32)
    // A crash or assert must report to stderr, never as a dialog over the user's work.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
    Engine::EnableLongPaths(); // as EntryPoint.h does for the engine
#if defined(GE_PLATFORM_LINUX)
    if (argc >= 2 && std::string_view(argv[1]) == kLinuxFatalSignalProbeArgument)
        return RunLinuxFatalSignalProbe(argc, argv);
#endif

    if (argc == 3 && std::string_view(argv[1]) == "--gltf-report")
        return ReportGltfImports(argv[2]);

#define FAST_TEST(name, function) TestCase { name, function, TestTier::Fast }
#define INTEGRATION_TEST(name, function) TestCase { name, function, TestTier::Integration }
    const std::vector<TestCase> tests = {
        FAST_TEST("New project exposure shows the default scene unclipped", TestNewProjectExposureShowsDefaultSceneUnclipped),
        FAST_TEST("Scene shader never queries a root descriptor size", TestSceneShaderDoesNotQueryRootDescriptorSize),
        FAST_TEST("Background window decision honours the on-screen override", TestBackgroundWindowDecision),
        FAST_TEST("Only a launch by a person counts as attended", TestUnattendedLaunchDecision),
        FAST_TEST("A start without a named backend uses an API the build has", TestNativeApiChoice),
        FAST_TEST("Every test process has a temp folder of its own", TestProcessHasItsOwnTempFolder),
        FAST_TEST("Core SHA-256 matches independent vectors and streaming boundaries", TestCoreSha256VectorsAndStreaming),
        FAST_TEST("External HTTPS navigation accepts only the declared host", TestExternalHttpsUrlPolicy),
        INTEGRATION_TEST("Fab receipts derive stable identity and preserve provenance transactionally", Spiral::Tests::TestFabImportReceiptAuthority),
        INTEGRATION_TEST("Fab immutable asset generations retain exact rooted resolvers", SpiralTests::TestFabImmutableAssetGenerations),
        INTEGRATION_TEST("Fab hostile ZIP admission streams bounded canonical members and rejects unsafe archives atomically", SpiralTests::TestFabZipAdmission),
        INTEGRATION_TEST("Common PNG and JPEG decoders admit bounded images and reject hostile inputs atomically", SpiralTests::TestCommonImageAdmission),
        INTEGRATION_TEST("Asset registry refuses unsaveable metadata and normalizes source paths in linear time", SpiralTests::TestAssetRegistryRejectsUnsaveableMetadataAndNormalizesLinearly),
        INTEGRATION_TEST("Asset watcher resolves against an explicit project root and reports every transition", SpiralTests::TestAssetWatcherUsesExplicitProjectRootAndReportsEveryTransition),
        INTEGRATION_TEST("Asset watcher poll cost scales linearly with the asset count", SpiralTests::TestAssetWatcherScalesLinearlyWithAssetCount),
        INTEGRATION_TEST("glTF import places every node, mirrors into engine space and keeps earlier imports", SpiralTests::TestGltfImportPlacesEveryNodeAndKeepsEarlierImports),
        INTEGRATION_TEST("Project imports: a copied or moved project keeps its own", SpiralTests::TestCopiedProjectsKeepTheirOwnImports),
        INTEGRATION_TEST("Project imports: a project from before owns them after opening", SpiralTests::TestProjectsFromBeforeOwnTheirImportsAfterOpening),
        INTEGRATION_TEST("Project imports: an interrupted one leaves the project as it was", SpiralTests::TestInterruptedImportsLeaveTheProjectAsItWas),
        INTEGRATION_TEST("Project imports: saving removes only what nobody uses", SpiralTests::TestSavingRemovesOnlyImportsNobodyUses),
        INTEGRATION_TEST("glTF importer rejects unsupported geometry encodings escaping buffers and overflowing accessors", SpiralTests::TestGltfImporterRejectsUnsupportedEncodingsAndEscapingBuffers),
        INTEGRATION_TEST("Mesh and texture artifact loaders reject declared counts the file cannot supply", SpiralTests::TestMeshAndTextureArtifactsRejectDeclaredCountsTheFileCannotSupply),
        INTEGRATION_TEST("Mesh and texture artifact stores publish atomically across processes", SpiralTests::TestMeshAndTextureArtifactStoresPublishAtomicallyAcrossProcesses),
        INTEGRATION_TEST("Material asset saves non-finite and precise values that reload exactly", SpiralTests::TestMaterialAssetSavesNonFiniteAndPreciseValuesRoundTripExactly),
        FAST_TEST("Decimal text reads the same on every system", SpiralTests::TestDecimalTextReadsTheSameOnEverySystem),
        INTEGRATION_TEST("Project text files hold every value on every system", SpiralTests::TestProjectTextFilesHoldEveryValueOnEverySystem),
        INTEGRATION_TEST("Fab glTF prepare bakes node transforms and derives normals against independent oracles", SpiralTests::TestFabGltfPrepareBakesGeometryAgainstIndependentOracles),
        INTEGRATION_TEST("Fab glTF prepare maps materials textures roles and colour spaces exactly", SpiralTests::TestFabGltfPrepareMapsMaterialsTexturesRolesAndColorSpaces),
        INTEGRATION_TEST("Fab glTF prepare accepts optional content and names what is lost", SpiralTests::TestFabGltfPrepareAcceptsOptionalContentAndNamesWhatIsLost),
        INTEGRATION_TEST("Fab glTF prepare rejects unsupported and hostile packages without output", SpiralTests::TestFabGltfPrepareRejectsUnsupportedAndHostilePackagesWithoutOutput),
        INTEGRATION_TEST("A Fab model imports with every one of its materials", SpiralTests::TestFabGltfImportsEveryMaterialOfAModel),
        INTEGRATION_TEST("Fab import controller commits every material at once", SpiralTests::TestFabImportControllerCommitsEveryMaterialAtOnce),
        FAST_TEST("Mesh artifacts store material slots only when used", SpiralTests::TestMeshArtifactsStoreMaterialSlotsOnlyWhenUsed),
        FAST_TEST("Scenes store part materials only when used", SpiralTests::TestScenesStorePartMaterialsOnlyWhenUsed),
        FAST_TEST("Every mesh part is drawn once with its own material", SpiralTests::TestEveryMeshPartIsDrawnOnceWithItsOwnMaterial),
        INTEGRATION_TEST("Both glTF importers bring tangents, normal maps and two-sidedness through", SpiralTests::TestGltfImportersBringSurfaceDetailThrough),
        INTEGRATION_TEST("Both glTF importers keep a normal map aligned with the same slope modelled", SpiralTests::TestGltfImportersKeepNormalMapsAlignedWithModelledSlopes),
        FAST_TEST("Generated mesh tangents match analytic frames and split mirrored seams", SpiralTests::TestGeneratedTangentsMatchAnalyticFrames),
        INTEGRATION_TEST("Old mesh artifacts gain tangents in memory and stay untouched on disk", SpiralTests::TestOldMeshArtifactsGainTangentsWithoutBeingRewritten),
        INTEGRATION_TEST("Invalid mesh tangents are rejected, not repaired", SpiralTests::TestInvalidMeshTangentsAreRejected),
        FAST_TEST("See-through parts are sorted back to front", SpiralTests::TestSeeThroughPartsAreSorted),
        FAST_TEST("Opacity and transmission are stored only when used", SpiralTests::TestSeeThroughMaterialFormat),
        FAST_TEST("Surface flags follow the material and the transform's mirroring", SpiralTests::TestSurfaceFlagsFollowMaterialAndTransform),
        INTEGRATION_TEST("Fab glTF cook stages deterministic generations and stable identities", SpiralTests::TestFabGltfCookStagesDeterministicGenerationsAndStableIdentities),
        INTEGRATION_TEST("Fab glTF candidate construction is failure-atomic and preserves old resolvers", SpiralTests::TestFabGltfCandidateConstructionIsFailureAtomicAndPreservesOldResolvers),
        INTEGRATION_TEST("Project manifest format 7 migrates earlier formats and rejects malformed input transactionally", SpiralTests::TestProjectManifestCodec),
        INTEGRATION_TEST("Scene material and manifest writers are atomic under real failure and publish directories without replacement", SpiralTests::TestProjectPersistenceWritersAreCrashSafe),
        INTEGRATION_TEST("Project commit publishes revisions atomically behind one manifest pointer", SpiralTests::TestProjectCommitPublishesRevisionsAtomically),
        INTEGRATION_TEST("Project commit injected failures cancellations and crashes preserve the old project", SpiralTests::TestProjectCommitInjectedFailuresPreserveOldProject),
        INTEGRATION_TEST("Project commit generation publication is create-once and adopt-or-fail", SpiralTests::TestProjectCommitGenerationPublicationIsCreateOnce),
        INTEGRATION_TEST("Project commit rejects path escapes stale bases and lock contention", SpiralTests::TestProjectCommitRejectsEscapesStaleBasesAndLockContention),
        INTEGRATION_TEST("Project commit excludes concurrent writers", SpiralTests::TestProjectCommitConcurrentWritersAreExcluded),
        INTEGRATION_TEST("Fab project state detects tamper and orphans", SpiralTests::TestFabProjectStateDetectsTamperAndOrphans),
        INTEGRATION_TEST("Fab project validation always finishes with a result", SpiralTests::TestFabProjectValidatorAlwaysFinishes),
        INTEGRATION_TEST("Fab immutable materials load from their generation root", SpiralTests::TestFabImmutableMaterialLoad),
        INTEGRATION_TEST("Fab ZIP staging sink writes owner-only exact trees and removes only what it owns", SpiralTests::TestFabZipStagingSinkWritesOwnerOnlyExactTrees),
        INTEGRATION_TEST("Fab import controller works in project paths around and past MAX_PATH", SpiralTests::TestFabImportControllerWorksInLongProjectPaths),
        INTEGRATION_TEST("Fab import controller imports folder ZIP and bare GLB packages end to end", SpiralTests::TestFabImportControllerImportsFolderZipAndGlbPackages),
        INTEGRATION_TEST("Fab import controller classifies reimport replacement update and conflict", SpiralTests::TestFabImportControllerClassifiesReimportReplacementAndConflict),
        INTEGRATION_TEST("Fab import controller rejects hostile packages without changing the project", SpiralTests::TestFabImportControllerRejectsHostilePackagesWithoutChangingTheProject),
        INTEGRATION_TEST("Fab import controller validates and binds provenance", SpiralTests::TestFabImportControllerValidatesAndBindsProvenance),
        INTEGRATION_TEST("Fab import controller cancels at every hook and injects commit failures", SpiralTests::TestFabImportControllerCancelsAtEveryHookAndInjectsCommitFailures),
        INTEGRATION_TEST("Fab import controller rejects stale bases and assignment mismatches", SpiralTests::TestFabImportControllerRejectsStaleBasesAndAssignmentMismatches),
        INTEGRATION_TEST("Fab import controller state machine matches its model", SpiralTests::TestFabImportControllerStateMachineMatchesModel),
        FAST_TEST("UI texture service handles stay generation-safe reject stale and forged handles and enforce the texture limit", SpiralTests::TestUiTextureServiceHandleLifecycleAndLimits),
        FAST_TEST("UI texture service dirty-rectangle writes match an independent oracle under generated inputs", SpiralTests::TestUiTextureServiceDirtyRectContentMatchesIndependentOracle),
        FAST_TEST("UI texture service retires textures only after their write tokens and presentation serials complete", SpiralTests::TestUiTextureServiceDeferredRetirementWaitsForWriteTokensAndPresentation),
        FAST_TEST("UI texture service failures are atomic and never leave a partially registered texture", SpiralTests::TestUiTextureServiceFailuresAreAtomicAndNeverRegisterPartialTextures),
        FAST_TEST("UI texture service shutdown drains enforces the main-thread rule and never waits for the GPU", SpiralTests::TestUiTextureServiceShutdownDrainThreadRulesAndNoStall),
        FAST_TEST("UI viewport secondary present-mode table never selects a blocking mode and matches a set-membership oracle", SpiralTests::TestUiViewportPresentModeSelection),
        FAST_TEST("UI viewport capability decision reports the first failing reason and enables only Vulkan on X11 or Win32", SpiralTests::TestUiViewportCapabilityDecision),
        FAST_TEST("Presentation serial ledger shares one serial per frame and lets a detached fence hold it", SpiralTests::TestPresentationSerialLedgerHandCases),
        FAST_TEST("Presentation serial ledger matches a brute-force reference model and covers texture release bounds under generated frames", SpiralTests::TestPresentationSerialLedgerMatchesReferenceModel),
        FAST_TEST("RHI texture write validator matches an independent oracle and rejects overflow", SpiralTests::TestRhiTextureWriteValidationMatchesIndependentOracle),
        FAST_TEST("RHI texture write fake-device contract covers state regions retention no-stall and atomicity", SpiralTests::TestRhiTextureWriteFakeDeviceContract),
        FAST_TEST("RHI texture write defaults reject without backend support", SpiralTests::TestRhiTextureWriteDefaultsRejectWithoutBackendSupport),
        FAST_TEST("Input modifier translation maps GLFW bits to engine flags exhaustively", SpiralTests::TestInputModifierTranslation),
        FAST_TEST("Input events carry scancode modifiers characters cursor enter and content scale through the GLFW-free seam", SpiralTests::TestInputEventTranslationAndDispatch),
        FAST_TEST("New input events leave existing event types categories and constructors unchanged", SpiralTests::TestInputEventConsumerCompatibility),
        FAST_TEST("Browser frame swizzle and physical size match scalar oracles", SpiralTests::TestBrowserSwizzleAndPhysicalSize),
        FAST_TEST("Browser frame mirror matches a scalar reference under generated dirty rectangles", SpiralTests::TestBrowserFrameMirrorProperty),
        FAST_TEST("Browser dirty rectangle coalescing never loses a pixel", SpiralTests::TestBrowserDirtyRectCoalescing),
        FAST_TEST("Browser navigation policy allows only the declared https hosts", SpiralTests::TestBrowserNavigationPolicy),
        FAST_TEST("Browser download policy sanitises names and refuses hostile decisions", SpiralTests::TestBrowserDownloadPolicy),
        FAST_TEST("Browser key translation matches the GLFW to virtual-key oracle", SpiralTests::TestBrowserKeyTranslation),
        FAST_TEST("Browser input router scenarios keep ownership and editor-shortcut guards", SpiralTests::TestBrowserInputRouterScenarios),
        FAST_TEST("Browser input router matches an independent model under random sequences", SpiralTests::TestBrowserInputRouterModel),
        INTEGRATION_TEST("Fab intake classifies packages by content without following links", SpiralTests::TestFabIntakeClassification),
        FAST_TEST("Browser surface fake session delivers callbacks on the pump thread", SpiralTests::TestBrowserSurfaceFakeSession),
        FAST_TEST("History labels format sanitise and hash against independent oracles", SpiralTests::TestHistoryLabelFormatting),
        FAST_TEST("History label sanitising matches an independent UTF-8 model under generated bytes", SpiralTests::TestHistoryLabelSanitizeProperty),
        FAST_TEST("History store accounting eviction order and redo invalidation match hand-computed tables", SpiralTests::TestHistoryStoreAccountingEvictionAndInvalidation),
        FAST_TEST("History store barriers jumps marks reset and restore failures change nothing on failure", SpiralTests::TestHistoryStoreBarrierJumpResetAndRestoreFailure),
        FAST_TEST("History store gestures and transactions coalesce to one entry and reject interleaving", SpiralTests::TestHistoryStoreGesturesAndTransactions),
        FAST_TEST("History edit gesture tracker matches an interval reference under generated widget streams", SpiralTests::TestHistoryEditGestureTracker),
        FAST_TEST("History store matches a vector-of-states reference model under 600-operation generated sequences", SpiralTests::TestHistoryStoreMatchesReferenceModel),
        FAST_TEST("History shortcut table matches a hand-written oracle over the whole input space", SpiralTests::TestHistoryShortcutDecisionTable),
        FAST_TEST("History naming matches the owner wording for every property and Edit menu state", SpiralTests::TestHistoryNamingTablesAndMenuText),
        FAST_TEST("Editor history state equality is broken by a mutation of every named field and only those", SpiralTests::TestEditorHistoryStateEqualityNamesEveryField),
        FAST_TEST("Editor history state detects main camera edits and estimates monotonically", SpiralTests::TestEditorHistoryStateCameraEditAndEstimate),
        FAST_TEST("Editor chord key table matches the GLFW key codes and every chord round trips through text", SpiralTests::TestShortcutKeyTableMatchesGlfwAndChordsRoundTrip),
        FAST_TEST("Editor chord parser rejects malformed text and leaves its output untouched", SpiralTests::TestShortcutChordParsingRejectsMalformedText),
        FAST_TEST("Editor shortcut map matches a brute-force overlap and resolution oracle under generated bindings", SpiralTests::TestShortcutMapMatchesBruteForceOracle),
        FAST_TEST("Editor shortcut rebinding is atomic and reports the conflicting command", SpiralTests::TestShortcutMapRebindIsAtomic),
        FAST_TEST("Editor shortcut file codec round trips and fails closed on malformed input", SpiralTests::TestShortcutCodecRoundTripsAndFailsClosed),
        FAST_TEST("Editor command registry enforces registration rules and keeps default shortcuts conflict-free", SpiralTests::TestCommandRegistryRegistrationRules),
        FAST_TEST("Editor command dispatch matches a model for sources, arguments, availability, and failure reasons", SpiralTests::TestCommandRegistryDispatchMatchesModel),
        FAST_TEST("Editor command registry bounds reentrant dispatch and gates typed control per command", SpiralTests::TestCommandRegistryReentrancyAndSources),
        FAST_TEST("Editor command arguments are a closed typed set validated before execution", SpiralTests::TestCommandRegistryTypedArguments),
        FAST_TEST("Editor fuzzy match scores and highlights agree with hand-computed golden cases", SpiralTests::TestFuzzyMatchGoldenCases),
        FAST_TEST("Editor fuzzy match agrees with an exhaustive alignment oracle under generated text", SpiralTests::TestFuzzyMatchAgreesWithBruteForceOracle),
        FAST_TEST("Editor fuzzy ranking is total, stable, and prefers prefixes under generated candidates", SpiralTests::TestFuzzyRankProperties),
        FAST_TEST("Editor log buffer ring keeps exact capacity, order, and counters at B-1, B, and B+1", SpiralTests::TestLogBufferRingBoundaries),
        FAST_TEST("Editor log buffer matches a naive vector model under generated appends, clears, and filters", SpiralTests::TestLogBufferMatchesNaiveModel),
        FAST_TEST("Editor log buffer stays consistent under concurrent producers, readers, and clears", SpiralTests::TestLogBufferConcurrentProducers),
        FAST_TEST("Editor bounded text is cut at UTF-8 sequence boundaries", SpiralTests::TestTextTruncationNeverSplitsUtf8),
        FAST_TEST("Editor notifications expire, dedupe, hold, and evict against an injected clock", SpiralTests::TestNotificationsExpiryUsesInjectedClock),
        FAST_TEST("Editor notifications match a deadline model under generated post, hold, dismiss, and clock sequences", SpiralTests::TestNotificationsMatchModel),
        FAST_TEST("Selection model matches a stamp-based reference over generated click, toggle, range and prune sequences", SpiralTests::TestSelectionModelAgainstReferenceModel),
        FAST_TEST("Selection model scripted semantics: anchors, primary promotion, restore after removal", SpiralTests::TestSelectionModelScriptedSequences),
        FAST_TEST("Entity naming validates, sanitizes and resolves unique names that never collide with lookup-reserved names", SpiralTests::TestEntityNamingPolicy),
        FAST_TEST("Hierarchy model filters, locks, plans renames and reorders against naive oracles", SpiralTests::TestHierarchyModelFilterLocksReorderAndRename),
        FAST_TEST("Entity clipboard round-trips and rejects corrupt, truncated, oversized and foreign payloads atomically", SpiralTests::TestEntityClipboardRoundTripAndCorruption),
        FAST_TEST("Layout codec is canonical, golden-byte exact and round-trips generated workspace stores", SpiralTests::TestLayoutCodecRoundTripAndGrammar),
        FAST_TEST("Layout codec rejects hostile, truncated, oversized and duplicate-key input with the previous state untouched", SpiralTests::TestLayoutCodecRejectsHostileInputAtomically),
        FAST_TEST("Layout store operations, reset-to-default, detached-restore opt-in and legacy migration", SpiralTests::TestLayoutStoreOperationsAndLegacyMigration),
        INTEGRATION_TEST("Layout persistence is atomic under injected write failures and fails closed on disk", SpiralTests::TestLayoutPersistenceIsAtomicAndFailClosed),
        FAST_TEST("Math ray-plane and line intersections match hand-computed cases", SpiralTests::TestMathRayPlaneAndLineHandCases),
        FAST_TEST("Math ray-AABB covers hand cases, boundary contact, and degenerate boxes", SpiralTests::TestMathRayAabbHandCasesAndEdges),
        FAST_TEST("Math ray-AABB matches a 12-triangle Moller-Trumbore model under generated rays", SpiralTests::TestMathRayAabbMatchesTriangleOracle),
        FAST_TEST("Math ray-to-segment distance and skew-line closest points match independent oracles", SpiralTests::TestMathRaySegmentDistanceMatchesOracle),
        FAST_TEST("Gizmo snap settings default off, validate their ranges, and invert with Ctrl", SpiralTests::TestGizmoSnapSettingsValidationAndCtrlInversion),
        FAST_TEST("Gizmo test Int128 oracle matches native 128-bit arithmetic", SpiralTests::TestGizmoOracleInt128MatchesNativeArithmetic),
        FAST_TEST("Gizmo snap rounding matches an exact integer model including ties and large indices", SpiralTests::TestGizmoSnapRoundingMatchesExactOracle),
        FAST_TEST("Gizmo sector-local translation snapping matches the Int128 model across sectors", SpiralTests::TestGizmoSnapTranslationMatchesInt128Oracle),
        FAST_TEST("Gizmo translation snapping handles sector rollover and fails atomically", SpiralTests::TestGizmoSnapTranslationBoundariesAndFailureAtomicity),
        FAST_TEST("Gizmo Euler recomposition matches engine rotation matrices with continuity and gimbal handling", SpiralTests::TestGizmoEulerRecompositionContinuityAndGimbal),
        FAST_TEST("Gizmo apply operations match Rodrigues, lattice and clamp oracles", SpiralTests::TestGizmoApplyOperationsMatchOracles),
        FAST_TEST("Gizmo projection round-trips against a pinhole oracle and keeps a constant screen size", SpiralTests::TestGizmoProjectionRoundTripsAndConstantSize),
        FAST_TEST("Gizmo view construction rejects invalid cameras without writing", SpiralTests::TestGizmoViewValidationAndAtomicity),
        FAST_TEST("Gizmo handle geometry and hit testing match hand-computed pixels and a sampled reference", SpiralTests::TestGizmoHandleGeometryAndHitTesting),
        FAST_TEST("Gizmo solvers recover true displacements, angles and scale factors", SpiralTests::TestGizmoSolversRecoverTrueDisplacements),
        FAST_TEST("Gizmo drag solve then apply then re-project returns the cursor", SpiralTests::TestGizmoDragRoundTripsThroughApply),
        FAST_TEST("Gizmo draw list uses the injected palette, outlines, hover and active states", SpiralTests::TestGizmoDrawListContracts),
        FAST_TEST("Gizmo state machine runs scripted drags, snaps, cancels and rejected writes", SpiralTests::TestGizmoStateMachineScriptedGestures),
        FAST_TEST("Gizmo state machine matches a phase reference under generated pointer traces", SpiralTests::TestGizmoStateMachineModelProperty),
        FAST_TEST("Gizmo session state, snap ranges, lattice note, history keys and registered commands match hand tables", SpiralTests::TestGizmoSessionStateSnapSettingsAndCommands),
        FAST_TEST("Gizmo session translate drags equal the start plus the snapped delta against a pinhole oracle with Ctrl inversion", SpiralTests::TestGizmoSessionTranslateIsStartPlusSnappedDelta),
        FAST_TEST("Gizmo session local-space translate snaps relative increments along the entity's axes", SpiralTests::TestGizmoSessionLocalSpaceTranslateSnapsRelativeIncrements),
        FAST_TEST("Gizmo session rotate and scale drags match angle, factor, clamp and uniform-scale oracles", SpiralTests::TestGizmoSessionRotateAndScaleDragsMatchOracles),
        FAST_TEST("Gizmo session records one named history entry per drag, undoes exactly, and Esc restores bit-exactly", SpiralTests::TestGizmoSessionOneHistoryEntryPerDragAndExactCancel),
        FAST_TEST("Gizmo session pointer ownership latches press-on-handle through release and handle priority holds", SpiralTests::TestGizmoSessionPointerOwnershipAndHitPriority),
        FAST_TEST("Gizmo session tool switching leaves no stale hover and locks state changes during a drag", SpiralTests::TestGizmoSessionToolSwitchingAndDragLock),
        FAST_TEST("Gizmo session yields to navigation, blocked input and view changes and cancels an open drag", SpiralTests::TestGizmoSessionYieldsToNavigationAndBlockedInput),
        FAST_TEST("Gizmo session stays exact at sector 1e12, carries across the half-extent and refuses an unrepresentable carry", SpiralTests::TestGizmoSessionFarSectorPrecisionAndRollover),
        FAST_TEST("Gizmo session survives zero-sized viewports, singular cameras, hostile pointers, deleted targets and refused writes", SpiralTests::TestGizmoSessionDegenerateInputs),
        FAST_TEST("Gizmo session draws only the injected palette and the DESIGN selection tokens", SpiralTests::TestGizmoSessionDrawListUsesInjectedPalette),
        FAST_TEST("Gizmo session keeps its protocol invariants under 250 generated pointer, key, camera and selection traces", SpiralTests::TestGizmoSessionGeneratedTracesKeepInvariants),
        INTEGRATION_TEST("Mesh bounds match hand-computed values and only cover drawn geometry", SpiralTests::TestMeshBoundsMatchHandComputedValuesAndOnlyCoverDrawnGeometry),
        INTEGRATION_TEST("Mesh bounds generated meshes match brute force and transforms contain geometry", SpiralTests::TestMeshBoundsGeneratedMeshesMatchBruteForceAndTransformsContainGeometry),
        INTEGRATION_TEST("Mesh bounds resolve cooked artifacts and fail closed", SpiralTests::TestMeshBoundsResolveCookedArtifactsAndFailClosed),
        INTEGRATION_TEST("Mesh bounds of transformed scene instances match hand-computed boxes", SpiralTests::TestMeshBoundsTransformedSceneInstancesMatchHandComputedBoxes),
        FAST_TEST("Picking rays and projection match the renderer view matrices under generated cameras", SpiralTests::TestPickingRayConventionsMatchRendererMatrices),
        FAST_TEST("Picking viewport mapping matches hand-computed rays and round-trips", SpiralTests::TestPickingViewportMappingHandComputedAndRoundTrip),
        FAST_TEST("Picking oriented box matches hand-computed rotated and scaled cases", SpiralTests::TestPickingOrientedBoxHandComputedCases),
        FAST_TEST("Picking oriented box matches a 12-triangle brute force and interior rays always hit", SpiralTests::TestPickingOrientedBoxMatchesBruteForceAndContainsInteriorRays),
        FAST_TEST("Picking triangle refinement matches a plane oracle and honors the triangle budget", SpiralTests::TestPickingTriangleRefinementMatchesPlaneOracleAndBudgetPolicy),
        FAST_TEST("Picking nearest hit breaks ties by order, misses beside concave meshes, and differences sector-local positions", SpiralTests::TestPickingNearestHitTieBreakConcaveMissAndSectorPrecision),
        FAST_TEST("Picking framing is tangent to the tight frustum plane and keeps the view direction", SpiralTests::TestPickingFramingFitsSphereAndKeepsViewDirection),
        INTEGRATION_TEST("Picking latency of brute-force refinement on 250k and 500k triangle meshes is reported and bounded", SpiralTests::TestPickingLatencyForLargeMeshes),
        FAST_TEST("Panel visibility codec round-trips every combination and matches hand-written text", SpiralTests::TestPanelVisibilityRoundTripsEveryCombinationAndMatchesHandWrittenText),
        FAST_TEST("Panel visibility codec rejects a malformed corpus without changing the output", SpiralTests::TestPanelVisibilityRejectsMalformedFilesWithoutChangingTheOutput),
        FAST_TEST("Panel visibility codec rejects or stays self-consistent under structure-aware mutation", SpiralTests::TestPanelVisibilityMutatedFilesAreRejectedOrSelfConsistent),
        INTEGRATION_TEST("Log sink delivers filtered lines in order and leaves console output unchanged", SpiralTests::TestLogSinkDeliversFilteredLinesInOrderAndLeavesConsoleOutputUnchanged),
        INTEGRATION_TEST("Log sink registration removal and shutdown follow the contract", SpiralTests::TestLogSinkRegistrationRemovalAndShutdownContract),
        INTEGRATION_TEST("Log sink reentrancy and throwing sinks cannot break logging", SpiralTests::TestLogSinkReentrancyAndThrowingSinksCannotBreakLogging),
        INTEGRATION_TEST("Log sink concurrent producers churn and removal are serialized", SpiralTests::TestLogSinkConcurrentProducersChurnAndRemovalAreSerialized),
        INTEGRATION_TEST("Scene restore entity undoes deletes byte-exactly", SpiralTests::TestSceneRestoreEntityUndoesDeletesByteExactly),
        INTEGRATION_TEST("Scene restore entity rejects invalid requests failure-atomically", SpiralTests::TestSceneRestoreEntityRejectsInvalidRequestsFailureAtomically),
        INTEGRATION_TEST("Scene clone entity copies components under fresh ids and undoes exactly", SpiralTests::TestSceneCloneEntityCopiesComponentsUnderFreshIdsAndUndoesExactly),
        INTEGRATION_TEST("Scene restore entity id counter ordering camera and paste rules", SpiralTests::TestSceneRestoreEntityIdCounterOrderingCameraAndPasteRules),
        FAST_TEST("Browser panel view-size debounce applies a settled size once and caps it", SpiralTests::TestBrowserPanelViewDebounce),
        FAST_TEST("Browser panel texture uploader keeps dirty regions across backpressure and replaces textures without blanking", SpiralTests::TestBrowserPanelTextureUploaderScenarios),
        FAST_TEST("Browser panel texture uploader matches an independent texel oracle under generated frames and backpressure", SpiralTests::TestBrowserPanelTextureUploaderProperty),
        FAST_TEST("Browser panel lifecycle loads once shuts down in contract order and fails closed on every startup error", SpiralTests::TestBrowserPanelLifecycleAndStartupFailures),
        FAST_TEST("Browser panel routes events through the input router with DIP conversion and focus rules", SpiralTests::TestBrowserPanelInputRouting),
        FAST_TEST("Browser panel downloads status and failure containment never leak URLs or escape exceptions", SpiralTests::TestBrowserPanelDownloadsStatusAndContainment),
        FAST_TEST("Fab notice dismissal codec accepts only the exact grammar and the visibility rule follows the stored version", SpiralTests::TestFabNoticeDismissalCodecAndVisibility),
        FAST_TEST("Fab notice dismissal file is owner-only atomic symlink-safe and survives sign-out beside the profile", SpiralTests::TestFabNoticeDismissalFileIsOwnerOnlyTransactionalAndBesideTheProfile),
        FAST_TEST("Fab licence gate table refuses Reference-Only code-plugin UE-only and Other and requires CC-BY attribution", SpiralTests::TestFabLicenseGateTable),
        FAST_TEST("Fab Open in browser opens only policy-allowed https pages without queries and falls back to the home page", SpiralTests::TestFabOpenInBrowserDecision),
        FAST_TEST("Fab kill switch resolution and security-check page hints follow their tables", SpiralTests::TestFabKillSwitchAndPageHintTables),
        FAST_TEST("Browser panel notice never delays the start and the kill switch Open in browser and page hints behave", SpiralTests::TestBrowserPanelEpicSafeguards),
        FAST_TEST("Browser sign-in default host table lists only documented providers and stays exact-host https-only", SpiralTests::TestBrowserSigninDefaultHostTable),
        FAST_TEST("Browser sign-in consent host popup target and granted hosts follow the exact-host policy", SpiralTests::TestBrowserSigninConsentAndPopupPolicy),
        FAST_TEST("Browser accept-language list follows the locale variables and rejects anything that is not a plain tag", SpiralTests::TestBrowserSigninAcceptLanguageList),
        FAST_TEST("Browser sign-in host codec and file are strict owner-only atomic and transactional against malformed input", SpiralTests::TestBrowserSigninHostCodecAndFile),
        FAST_TEST("Browser sign-in host codec survives generated mutations without changing the book on rejection", SpiralTests::TestBrowserSigninHostCodecProperty),
        FAST_TEST("Browser sign-in host book matches an independent model under generated operations", SpiralTests::TestBrowserSigninHostBookModel),
        FAST_TEST("Browser sign-in consent state machine matches an independent model under generated events", SpiralTests::TestBrowserSigninConsentModel),
        FAST_TEST("Browser panel sign-in flow denies consents grants persists and diagnoses by host only", SpiralTests::TestBrowserSigninPanelFlow),
#if defined(GE_PLATFORM_LINUX) || defined(GE_PLATFORM_WINDOWS)
        INTEGRATION_TEST("Local package snapshot copies deterministic immutable directory input", TestLocalPackageSnapshotCopiesDeterministically),
        INTEGRATION_TEST("Local package snapshot rejects hostile roots paths and objects", TestLocalPackageSnapshotRejectsHostileInputs),
        INTEGRATION_TEST("Local package snapshot enforces limits races cancellation and cleanup", TestLocalPackageSnapshotLimitsRacesAndCancellation),
#if defined(GE_PLATFORM_LINUX)
        INTEGRATION_TEST("Local package snapshot rejects a FIFO swapped in after the inventory without blocking", TestLocalPackageSnapshotRejectsFifoSwapWithoutBlocking),
#endif
#endif
        FAST_TEST("Generated test support replays and minimizes counterexamples", TestGeneratedTestSupportReplaysAndMinimizes),
        INTEGRATION_TEST("Generated counterexample artifacts preserve replay data", TestGeneratedCounterexampleArtifactPreservesReplayData),
        INTEGRATION_TEST("Structured Scene and shader fuzz corpus replays deterministically", TestStructuredFuzzCorpusReplay),
#if defined(GE_PLATFORM_LINUX)
        INTEGRATION_TEST("Linux fatal signals publish minimal receipts and preserve default termination", TestLinuxFatalSignalSafety),
        INTEGRATION_TEST("GLFW init failure reports GLFW's own cause", TestGlfwInitFailureReportsItsCause),
#endif
        FAST_TEST("Frame pacing policy resolves overrides and validates targets", TestFramePacingPolicyResolutionAndValidation),
        FAST_TEST("Renderer color pipeline settings validate manual calibrated exposure and post-tone-map grading", TestRendererColorPipelineSettingsValidateExposureAndPostToneMapGrade),
        FAST_TEST("Presentation policy resolves immediate or no-replacement FIFO", TestPresentationPolicyResolverRejectsReplacementModes),
        FAST_TEST("Presentation fallback transition commits once across stable frames", TestPresentationPolicyFallbackTransitionAppliesOnce),
        FAST_TEST("Layer stack clear detaches exactly once before subsystem teardown", TestLayerStackClearDetachesExactlyOnce),
        FAST_TEST("Monotonic deadline waiter retries early wakes and exposes fallback cleanup", TestMonotonicDeadlineWaiterDeterministicFailureAndTailPaths),
        FAST_TEST("Smooth Frametime pacer preserves deadlines overruns and mode switches", TestSmoothFrametimePacerDeadlinesAndModeSwitch),
        FAST_TEST("Smooth Frametime smoke accepts correct pacing and rejects each defect", TestFramePacingSmokeRejectsEachDefect),
        FAST_TEST("Frame limiter follows the new target from its first interval", TestFrameLimiterFollowsTheNewTargetAtOnce),
        FAST_TEST("Frame lifecycle telemetry orders phases and retains unavailable feedback", TestFrameLifecycleTelemetryOrderAndUnavailableStates),
        FAST_TEST("Renderer GPU timing preserves exact frame pass and status identity", TestRendererGpuTimingPublicationPreservesExactFrameAndStatuses),
        INTEGRATION_TEST("Frame pacing benchmark retains, aggregates, and exports stable capture artifacts", TestFramePacingBenchmarkRetentionStatisticsAndStableExport),
        INTEGRATION_TEST("Frame pacing attachment readiness and release preserve exact external identity", TestFramePacingAttachmentReadinessAndReleaseValidation),
        INTEGRATION_TEST("Slang compiler emits validated portable shader packages", TestSlangShaderCompilerProducesPortableValidatedPackages),
        INTEGRATION_TEST("Async shader publication is nonblocking deduplicated and atomic", TestAsyncShaderPackagePublicationIsNonblockingDeduplicatedAndAtomic),
        INTEGRATION_TEST("Async shader failure retention inline equivalence and shutdown safety", TestAsyncShaderFailureRetentionInlineEquivalenceAndShutdownSafety),
        FAST_TEST("D3D12 viewport shader reload tickets reject stale publication", TestD3D12ViewportShaderReloadTickets),
        FAST_TEST("Render graph orders hazards and lifetimes deterministically", TestRenderGraphOrdersHazardsAndLifetimesDeterministically),
        FAST_TEST("Generated render-graph hazards match the reference state model", TestGeneratedRenderGraphHazardProperties),
        FAST_TEST("Render graph tracks RAW WAR WAW barriers and queue transitions", TestRenderGraphTracksRawWarWawBarriersAndQueueTransitions),
        FAST_TEST("Render graph rejects invalid declarations and cycles", TestRenderGraphRejectsInvalidDeclarationsAndCycles),
        FAST_TEST("Render graph executor rejects invalid bindings before recording", TestRenderGraphExecutorRejectsBindingsBeforeRecording),
        FAST_TEST("Render graph executor stops after callback failure", TestRenderGraphExecutorStopsAfterCallbackFailure),
        FAST_TEST("Render graph executor orders barriers and restricts context", TestRenderGraphExecutorOrdersBarriersAndRestrictsContext),
        FAST_TEST("Render graph executor exhausts and reuses exact retired contexts", TestRenderGraphExecutorPoolExhaustionAndExactRetirement),
        FAST_TEST("Render graph transient allocation reuses compatible lifetimes after exact retirement", TestRenderGraphTransientAllocationReuseAndExactRetirement),
        FAST_TEST("Render graph transient accepted prefixes retain exact retirement", TestRenderGraphTransientAcceptedPrefixRetainsRetirement),
        FAST_TEST("Render graph transient logical texture estimates cover mips and formats", TestRenderGraphTransientLogicalTextureCost),
        FAST_TEST("Render graph executor translates cross-queue ownership and fallback", TestRenderGraphExecutorCrossQueueOwnershipAndFallback),
        FAST_TEST("Render graph executor preserves accepted prefix on missing producer token", TestRenderGraphExecutorRejectsMissingProducerTokenBeforeConsumer),
        FAST_TEST("Render graph worker recording preserves eligibility ordering and retirement", TestRenderGraphWorkerRecordingContract),
        FAST_TEST("Submitted render graph frames retire exact tokens without waiting", TestSubmittedRenderGraphFrameOwnerRetiresWithoutWaiting),
        FAST_TEST("Submitted RenderGraph frame owner leaves a rejected graph with its caller", TestSubmittedRenderGraphFrameOwnerRejectionKeepsGraphOwnership),
        FAST_TEST("RenderGraph destroys a failed worker recording on a reused context", TestRenderGraphDiscardsFailedWorkerRecordingOnReusedContext),
        FAST_TEST("RenderGraph Execute rejects forged or stale CompileResults before submission", TestRenderGraphExecuteRejectsForgedOrStaleCompileResults),
        FAST_TEST("RenderGraph refuses an independent-queue first use before any submission", TestRenderGraphRejectsIndependentQueueFirstUseBeforeSubmission),
        FAST_TEST("Render graph timestamp scopes retire exact frame and pass identity", TestRenderGraphTimestampScopesRetireWithExactFrameIdentity),
        FAST_TEST("RHI buffer transition contract rejects incompatible states", TestRhiBufferTransitionContract),
        FAST_TEST("RHI completion token contract rejects unissued identities", TestRhiCompletionTokenContract),
        FAST_TEST("Vulkan completion collection runs once per terminal transition", TestVulkanCompletionGarbageCollectionTransition),
        FAST_TEST("Vulkan completion history compacts terminal prefixes around failure holes", TestVulkanCompletionHistoryCompactionContract),
        FAST_TEST("RHI timestamp query lifecycle preserves generation-safe nonblocking results", TestTimestampQueryPoolLifecycleContract),
        FAST_TEST("RHI timestamp query transactions retain native state through exact-token retirement", TestTimestampQueryTransactionRetirementContract),
        FAST_TEST("RHI timestamp query retirement serializes concurrent pass reservations", TestTimestampQueryRetirementQueueConcurrentReservations),
        FAST_TEST("RHI submission dependencies reject invalid token graphs", TestRhiSubmissionDependencyValidation),
        FAST_TEST("RHI queue topology submits dependencies without premature publication", TestRhiQueueTopologyDependencySubmissionContract),
        FAST_TEST("RHI resource-state query rejects null foreign and unknown resources", TestRhiResourceOwnershipContract),
        FAST_TEST("RHI read-only texture binding table preserves error and GPU-retired identities", TestReadOnlyTextureBindingTableContract),
        FAST_TEST("Texture table publication retires exact stable-asset generations", TestTextureTablePublicationRetirement),
        FAST_TEST("Texture runtime composes catalog cache table and exact retirement", TestTextureRuntimePublicationComposition),
        FAST_TEST("Renderer material catalog publishes immutable exact generations", TestImmutableMaterialCatalogPublication),
        FAST_TEST("Material texture binding resolves semantic slots samplers and fallbacks", TestMaterialTextureBindingResolution),
        INTEGRATION_TEST("Material sampler declarations migrate and validate transactionally", TestMaterialSamplerSchemaMigration),
        FAST_TEST("Material surface updates validate transactionally", TestMaterialSurfaceValidationIsTransactional),
        FAST_TEST("RHI read-only texture upload validates the full-subresource contract", TestReadOnlyTextureUploadContract),
        FAST_TEST("RHI single-slot vertex stride validates layout and binding transactionally", TestRhiSingleSlotVertexStrideContract),
        FAST_TEST("RHI sampled texture-table binding validates pipeline space offsets and exact ownership", TestSampledTextureTableBindingContract),
        FAST_TEST("RHI fixed read-only structured-buffer binding validates declaration shape ownership and lifecycle", TestFixedReadOnlyStructuredBufferBindingContract),
        FAST_TEST("RHI buffer ownership lifecycle publishes only accepted exact-token pairs", TestRhiBufferOwnershipLifecycleContract),
        FAST_TEST("RHI buffer ownership recovery and adapter seams preserve fallback semantics", TestRhiBufferOwnershipRecoveryAndAdapterSeams),
        FAST_TEST("RHI texture ownership tracker preserves accepted-token pending publication", TestRhiTextureOwnershipLifecycleContract),
        FAST_TEST("Vulkan queue admission preserves fallback same-family and split-family policy", TestVulkanQueueAdmissionPolicy),
        FAST_TEST("JobSystem contains worker exceptions", TestJobSystemContainsWorkerExceptions),
        FAST_TEST("JobSystem inline fallback is reentrant", TestJobSystemInlineFallbackIsReentrant),
        FAST_TEST("JobSystem steals nested worker jobs", TestJobSystemStealsNestedWorkerJobs),
        FAST_TEST("Worker wait and nested graph are safe", TestWorkerWaitAndNestedGraphAreSafe),
        FAST_TEST("Frame task graph publishes deterministically", TestFrameTaskGraphPublishesDeterministically),
        FAST_TEST("Frame task graph propagates failure", TestFrameTaskGraphPropagatesFailure),
        FAST_TEST("Frame task graph schedules fan-in and fan-out", TestFrameTaskGraphSchedulesFanInAndFanOut),
        INTEGRATION_TEST("Frame task graph completion notification retains wait state", TestFrameTaskGraphCompletionNotificationLifetime),
        FAST_TEST("Frame task graph rejects cycles", TestFrameTaskGraphRejectsCycles),
        FAST_TEST("Frame task graph rejects invalid dependencies", TestFrameTaskGraphRejectsInvalidDependencies),
        INTEGRATION_TEST("Scene round trip", TestSceneRoundTrip),
        FAST_TEST("Scene full-transform mutation validates and preserves prior state", TestSceneFullTransformMutationIsTransactional),
        INTEGRATION_TEST("Cooked mesh artifacts validate and resolve transactionally", TestMeshArtifactValidationAndResolution),
        INTEGRATION_TEST("glTF geometric normals preserve authored data and derive deterministic fallback", TestGltfGeometricNormalImportPolicy),
        INTEGRATION_TEST("Texture artifacts cook the deterministic RGBA fallback transactionally", TestTextureArtifactFallbackCooking),
        INTEGRATION_TEST("KTX2 Basis textures cook deterministic compressed targets transactionally", TestKtx2BasisCooking),
        INTEGRATION_TEST("Texture artifact variants coexist and resolve transactionally", TestTextureArtifactVariantSetResolution),
        FAST_TEST("Texture mip completion preserves authority and role filters", TestTextureMipCompletionPolicy),
        FAST_TEST("Texture artifacts select exact-device immutable mip upload plans", TestTextureArtifactUploadPlan),
        FAST_TEST("Mesh GPU resource cache preserves exact immutable generations", TestMeshGpuResourceCache),
        FAST_TEST("Mesh GPU resource cache reuses shared decoded artifacts by identity and equal decodes by content", TestMeshGpuResourceCacheSharedArtifactReuse),
        INTEGRATION_TEST("Renderer frame mesh path with 200 instances over 20 meshes is an order of magnitude cheaper than per-instance decoding", TestRendererFrameMeshPathCostWithSharedMeshes),
        INTEGRATION_TEST("Material texture resolution never rereads cooked textures per instance and drops verdicts on republication", TestMaterialTextureResolutionDoesNotRereadCookedTexturesPerInstance),
        INTEGRATION_TEST("Retained resolver snapshot decodes each artifact once and invalidates exactly on publication", SpiralTests::TestRetainedResolverCacheDecodesOncePerSnapshotAndInvalidatesOnPublication),
        INTEGRATION_TEST("Clustered local-light screen bounds cover every pixel inside the light sphere", SpiralTests::TestClusteredLightGridLocalLightBoundsCoverEveryPixelInsideTheSphere),
        FAST_TEST("Shadow texel lattice is fixed in the world under camera translation", SpiralTests::TestShadowTexelLatticeIsFixedInTheWorldUnderCameraTranslation),
        FAST_TEST("Scene light payload slots use power-of-two capacity buckets", SpiralTests::TestSceneLightPayloadSlotCapacityBuckets),
        FAST_TEST("Pending presentation policy defers on a minimized window instead of failing", SpiralTests::TestPendingPresentationPolicyDecisionDefersInsteadOfFailing),
        FAST_TEST("Presentation transition commit is idempotent and counts once per request", SpiralTests::TestPresentationTransitionCommitIsIdempotentAndOncePerRequest),
        FAST_TEST("Suboptimal swapchain results request one recreation per extent", SpiralTests::TestSuboptimalRecreationGateRequestsOncePerExtent),
        FAST_TEST("Layer stack rolls back a layer whose attach throws without detaching it", SpiralTests::TestLayerStackRollsBackALayerWhoseAttachThrows),
        FAST_TEST("Profile scopes can share a block and take a temporary name", SpiralTests::TestProfileScopesCanShareABlock),
        INTEGRATION_TEST("JobSystem WaitIdle outlasts the destruction of a job's captured state", SpiralTests::TestJobSystemWaitIdleOutlastsJobCaptureDestruction),
        INTEGRATION_TEST("JobSystem accounts for a job only after its work and captured state are finished", SpiralTests::TestJobSystemAccountsForJobAfterItsWorkFinished),
        INTEGRATION_TEST("A recovery copy restores everything unsaved, exactly", SpiralTests::TestRecoveryCopyRestoresEverythingUnsaved),
        INTEGRATION_TEST("A recovery copy reads its numbers the same on every system", SpiralTests::TestRecoveryCopyReadsNumbersTheSameOnEverySystem),
        INTEGRATION_TEST("Recovery copies in earlier formats and below long paths open", SpiralTests::TestRecoveryCopyOpensEarlierFormatsAndLongPaths),
        INTEGRATION_TEST("Damaged, newer and foreign recovery copies are never offered or removed", SpiralTests::TestRecoveryCopyRejectsDamageAndForeignCopies),
        INTEGRATION_TEST("A failed recovery write and a second Editor keep every good copy", SpiralTests::TestRecoveryCopyFailuresKeepTheGoodCopy),
        INTEGRATION_TEST("An atomic replacement is confirmed on disk and leaves no temporary file", SpiralTests::TestAtomicFileKeepsOldBytesUntilReplaced),
        INTEGRATION_TEST("Only an abandoned Save As copy is removed, and no link is followed", SpiralTests::TestAbandonedSaveAsCopiesAreTheOnlyFoldersRemoved),
        INTEGRATION_TEST("Atomic file replacement keeps the mode, follows a symlinked directory and bounds temporary names", SpiralTests::TestAtomicFilePreservesModeFollowsSymlinkedParentAndBoundsTemporaryNames),
        INTEGRATION_TEST("Long paths work without the registry setting and keep the name refusals", SpiralTests::TestLongPathsWorkWithoutTheRegistrySetting),
        INTEGRATION_TEST("A reader waits for a file being replaced and a blocked save keeps the old file and says why", SpiralTests::TestAtomicFileReadersWaitForReplacementAndBlockedSavesSayWhy),
        INTEGRATION_TEST("Frame task graph runs worker tasks on the caller when every worker is busy", SpiralTests::TestFrameTaskGraphRunsWorkerTasksWhenEveryWorkerIsBusy),
        INTEGRATION_TEST("Minimized application loop runs no UI phase, latches one decision and waits instead of spinning", SpiralTests::TestApplicationMinimizeLatchesOneUiDecisionAndBacksOff),
        INTEGRATION_TEST("Application teardown cancels layer jobs before the job system joins its workers", SpiralTests::TestApplicationShutdownCancelsLayerJobsBeforeJoiningWorkers),
        INTEGRATION_TEST("Scene load rejects unrenderable transforms, invalid cameras and wrapped ids atomically", SpiralTests::TestSceneLoadRejectsUnrenderableTransformsCamerasAndWrappedIds),
        INTEGRATION_TEST("Scene save refuses everything the loader rejects and keeps the last good file", SpiralTests::TestSceneSaveRefusesEverythingTheLoaderRejectsAndKeepsTheLastGoodFile),
        FAST_TEST("Camera projection validation reaches every producer", SpiralTests::TestCameraProjectionValidationReachesEveryProducer),
        INTEGRATION_TEST("Scene files hold every value exactly on every system", SpiralTests::TestSceneFilesHoldEveryValueExactlyOnEverySystem),
        INTEGRATION_TEST("Scene main camera absence survives save and reload", SpiralTests::TestSceneMainCameraAbsenceSurvivesSaveAndReload),
        INTEGRATION_TEST("Scene entity id counter saturates instead of wrapping", SpiralTests::TestSceneEntityIdCounterSaturatesInsteadOfWrapping),
        INTEGRATION_TEST("Scene load and entity creation scale linearly", SpiralTests::TestSceneLoadAndLookupScaleLinearly),
        INTEGRATION_TEST("Generated scene populations save only what loads back identically", SpiralTests::TestSceneGeneratedPopulationsSaveOnlyWhatLoadsBack),
        INTEGRATION_TEST("Deadline waiter charges only the waiting thread's CPU time", SpiralTests::TestDeadlineWaiterChargesOnlyTheWaitingThreadsCpu),
        INTEGRATION_TEST("Frame pacing capture retain and amend cost is independent of capture size", SpiralTests::TestFramePacingCaptureAmendAndRecordCostIsIndependentOfCaptureSize),
        FAST_TEST("Exposure meter reads known luminance patterns", SpiralTests::TestExposureMeterReadsKnownLuminancePatterns),
        FAST_TEST("Exposure meter ignores the sun, black, empty and invalid input", SpiralTests::TestExposureMeterIgnoresWhatIsNotTheScene),
        FAST_TEST("Automatic exposure converges alike at 30 and 240 frames per second", SpiralTests::TestAutomaticExposureConvergesAlikeAtAnyFrameRate),
        FAST_TEST("Automatic exposure cuts, holds and limits", SpiralTests::TestAutomaticExposureCutsHoldsAndLimits),
        FAST_TEST("Automatic exposure settings are bounded", SpiralTests::TestAutomaticExposureSettings),
        FAST_TEST("Scene exposure shaders compile with their layout", SpiralTests::TestSceneExposureShadersCompileWithTheirLayout),
        FAST_TEST("Sky scattering matches the path-traced reference", SpiralTests::TestSkyScatteringMatchesThePathTracedReference),
        FAST_TEST("Sky sun transmittance matches the spectral reference", SpiralTests::TestSkySunTransmittanceMatchesTheReference),
        FAST_TEST("Sky illuminance follows the sun from noon to the horizon", SpiralTests::TestSkyIlluminanceFollowsTheSunFromNoonToTheHorizon),
        FAST_TEST("Sky and haze settings change the frame and reject bad values", SpiralTests::TestSkySettings),
        FAST_TEST("Scene environment saves, loads and stays with its scene", SpiralTests::TestSceneEnvironment),
        INTEGRATION_TEST("Sky atmosphere preparation cost is reported and stays finite", SpiralTests::TestSceneSkyAtmospherePreparationCostIsReported),
        FAST_TEST("Texture GPU resource cache publishes exact immutable generations", TestTextureGpuResourceCache),
        INTEGRATION_TEST("Scene version 5 canonical persistence", TestSceneVersionFiveCanonicalPersistence),
        INTEGRATION_TEST("Scene loads legacy absolute transforms", TestSceneLoadsLegacyAbsoluteTransforms),
        INTEGRATION_TEST("Scene rejects invalid version 4 world state", TestSceneRejectsInvalidVersionFourWorldState),
        FAST_TEST("Camera-relative large-world transform", TestCameraRelativeLargeWorldTransform),
        FAST_TEST("World grid canonicalization and bounds", TestWorldGridCanonicalizationAndBounds),
        FAST_TEST("Generated world-grid normalization preserves canonical reference results", TestGeneratedWorldGridNormalizationProperties),
        FAST_TEST("Per-view sector-snapped origin tracking", TestPerViewSectorSnappedOriginTracking),
        FAST_TEST("Scene raster origin epoch invariance", TestSceneRasterOriginEpochInvariance),
        FAST_TEST("Scene surface basis and material rows publish deterministically", TestSceneSurfaceBasisAndMaterialRows),
        FAST_TEST("Scene debug visualization publication is monotonic and frame coherent", TestSceneDebugVisualizationPublicationIsFrameCoherent),
        FAST_TEST("Scene debug visualization overlay clips and packs transactionally", TestSceneDebugVisualizationOverlayClipsAndPacksTransactionally),
        FAST_TEST("Scene debug overlay depth is perspective correct and occlusion tolerance holds", TestSceneDebugOverlayDepthIsPerspectiveCorrectAndOcclusionToleranceHolds),
        FAST_TEST("Scene sky atmosphere preparation is deterministic and bounded", TestSceneSkyAtmospherePreparationIsDeterministicAndBounded),
        FAST_TEST("Scene shadow map preparation is stabilized and classifies caster modes", TestSceneShadowMapPreparationIsStableAndExplicit),
        FAST_TEST("Scene shadow map fits casters and reaches every receiver", TestSceneShadowMapFitsCastersAndReachesEveryReceiver),
        FAST_TEST("New scene has lit ground and room for an import", TestNewSceneHasLitGroundAndRoomForAnImport),
        FAST_TEST("Basic PBR CPU reference uses accepted convention", TestBasicPbrCpuReferenceUsesAcceptedConvention),
        FAST_TEST("Clustered light grid builds bounded deterministic assignments", TestClusteredLightGridBuildsBoundedDeterministicAssignments),
        FAST_TEST("Scene light payload packs complete typed records transactionally", TestSceneLightPayloadPacksTransactionally),
        INTEGRATION_TEST("Photometric light schema publication and diagnostics are transactional", TestPhotometricLightAuthoringPublicationAndDiagnostics),
        FAST_TEST("Scene render snapshot extraction and retained epochs", TestSceneRenderSnapshotExtractionAndRetainedEpochs),
        INTEGRATION_TEST("Scene rejects truncated components", TestSceneRejectsTruncatedComponent),
        INTEGRATION_TEST("Scene loads version-one camera", TestSceneLoadsVersionOneCamera),
        INTEGRATION_TEST("Scene rejects duplicate entities", TestSceneRejectsDuplicateEntities),
        FAST_TEST("Capability state keeps lifecycle stages distinct", TestCapabilityStateKeepsLifecycleStagesDistinct),
        FAST_TEST("Capability selection retains fallbacks and rejections", TestCapabilitySelectionRetainsFallbacksAndRejections),
        FAST_TEST("Capability selection validates format usage and stable ranking", TestCapabilitySelectionValidatesFormatUsageAndStableRanking),
        FAST_TEST("Capability selection rejects API limits and synchronization", TestCapabilitySelectionRejectsApiLimitsAndSynchronization),
        FAST_TEST("Capability selection honors strict preference", TestCapabilitySelectionHonorsStrictPreference),
        FAST_TEST("Capability diagnostics helpers are deterministic and bounds safe", TestCapabilityDiagnosticsHelpersAreDeterministicAndBoundsSafe),
        FAST_TEST("Editor capability reason diagnostics preserve fallbacks and rejections", TestEditorCapabilityReasonDiagnosticsPreserveFallbacksAndRejections),
        FAST_TEST("Frame timing capability group selects usable GPU timestamps", TestFrameTimingCapabilityGroupSelectsUsableGpuTimestamps),
        FAST_TEST("Frame timing capability group selects portable CPU fallback", TestFrameTimingCapabilityGroupSelectsPortableCpuFallback),
        INTEGRATION_TEST("Portable shader contract validates deterministic cache and layouts", TestPortableShaderContract),
        FAST_TEST("Frame timing capability group rejects invalid timestamp lifecycle", TestFrameTimingCapabilityGroupRejectsInvalidTimestampLifecycle),
        FAST_TEST("Transient capability group selects placed aliasing only when both RHI features are usable", TestTransientCapabilityGroupSelectsPlacedAliasingOnlyWhenBothRhiFeaturesAreUsable),
        FAST_TEST("Scene sample count selection falls back to supported counts", TestSceneSampleCountSelectionFallsBackToSupportedCounts),
        FAST_TEST("Scene rendering settings default and fallback", TestSceneRenderingSettingsDefaultAndFallback),
        FAST_TEST("Spatial antialiasing shaders compile with their layout", TestSpatialAntialiasingShadersCompileWithTheirLayout),
        FAST_TEST("Compute dispatch contract", TestComputeDispatchContract),
        FAST_TEST("Transient capability group selects GPU-retired non-aliased fallback", TestTransientCapabilityGroupSelectsGpuRetiredNonAliasedFallback)
    };
#undef INTEGRATION_TEST
#undef FAST_TEST

    RunnerOptions options;
    std::string parseError;
    if (!ParseRunnerOptions(argc, argv, options, parseError))
    {
        std::cerr << "EngineTests argument error: " << parseError << '\n';
        PrintRunnerUsage(argv[0]);
        return 2;
    }
    if (options.Help)
    {
        PrintRunnerUsage(argv[0]);
        return 0;
    }
    if (options.List)
    {
        for (const TestCase& test : tests)
            std::cout << ToString(test.Tier) << '\t' << test.Name << '\n';
        return 0;
    }

    std::vector<const TestCase*> selected;
    for (const TestCase& test : tests)
    {
        if (MatchesSelection(test, options))
            selected.push_back(&test);
    }
    if (selected.empty())
    {
        std::cerr << "EngineTests selection matched zero tests: " << SelectionDescription(options) << '\n';
        return 2;
    }

    const bool containsIntegration = std::any_of(selected.begin(), selected.end(), [](const TestCase* test)
    {
        return test->Tier == TestTier::Integration;
    });
    const unsigned long long budgetMs = options.BudgetMs.value_or(containsIntegration ? 300000ull : 60000ull);
    const std::string selection = SelectionDescription(options);
    g_GeneratedSeed = options.Seed;
    g_GeneratedReplay = options.ReplayTrace;
    g_GeneratedFailureDirectory = options.FailureDirectory;
    g_TestExecutable = argv[0];
    Spiral::Tests::PrivateTempFolder temporary;
    Engine::Log::Init();
    StderrCapture capturedStderr;

    const auto suiteStart = std::chrono::steady_clock::now();
    std::vector<TestResult> results;
    results.reserve(selected.size());
    size_t failures = 0;
    size_t skipped = 0;
    for (const TestCase* test : selected)
    {
        std::cout << "[ RUN      ] " << test->Name << " [" << ToString(test->Tier) << "]\n";
        const auto start = std::chrono::steady_clock::now();
        bool passed = false;
        g_SkipReason.clear();
        capturedStderr.Take();
        try
        {
            passed = test->Function();
        }
        catch (const std::exception& exception)
        {
            std::cerr << "  Unhandled test exception: " << exception.what() << '\n';
        }
        catch (...)
        {
            std::cerr << "  Unhandled non-standard test exception\n";
        }
        const double durationMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        results.push_back({ test, passed, durationMs, g_SkipReason });
        if (passed && !g_SkipReason.empty())
        {
            std::cout << "[  SKIPPED ] " << test->Name << ": " << g_SkipReason << '\n';
            ++skipped;
        }
        else if (passed)
            std::cout << "[       OK ] " << test->Name << " (" << std::fixed << std::setprecision(3) << durationMs << " ms)\n";
        else
        {
            std::cout << "[  FAILED  ] " << test->Name << " (" << std::fixed << std::setprecision(3) << durationMs << " ms)\n";
            PrintFailureReason(capturedStderr.Take());
            std::cerr << "  Rerun: \"" << argv[0] << "\" --test \"" << test->Name << "\"\n";
            ++failures;
        }
    }

    const double totalMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - suiteStart).count();
    const bool budgetExceeded = totalMs > static_cast<double>(budgetMs);
    std::string reportError;
    bool reportWritten = true;
    if (options.ReportPath)
    {
        reportWritten = WriteJsonReport(*options.ReportPath, selection, budgetMs, options.Seed, totalMs,
            results, failures, budgetExceeded, reportError);
        if (!reportWritten)
            std::cerr << "EngineTests report error: " << reportError << '\n';
    }

    Engine::JobSystem::Get().Shutdown();
    Engine::Log::Shutdown();
    if (failures != 0)
    {
        temporary.Keep();
        std::cout << "The temporary files of this run are kept in " << std::filesystem::temp_directory_path().string() << '\n';
    }
    std::cout << selected.size() - failures - skipped << "/" << selected.size() << " selected tests passed, "
        << skipped << " skipped\n";
    std::cout << "EngineTestSummaryV1 selection=\"" << selection
        << "\" selected=" << selected.size()
        << " failures=" << failures
        << " seed=" << options.Seed
        << " budgetMs=" << budgetMs
        << " totalMs=" << std::fixed << std::setprecision(3) << totalMs
        << " budgetExceeded=" << (budgetExceeded ? "yes" : "no")
        << " report=" << (options.ReportPath ? (reportWritten ? "written" : "failed") : "not-requested")
        << " skipped=" << skipped << '\n';
    // The default budget is what a quiet computer keeps. A slow run is reported, not failed; only a
    // budget that the caller asks for is a limit.
    if (budgetExceeded)
        std::cout << "The run took longer than its budget; that says nothing about a test on a busy computer.\n";
    return failures == 0 && !(options.BudgetMs && budgetExceeded) && reportWritten ? 0 : 1;
}
