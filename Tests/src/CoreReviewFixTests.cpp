#include "CoreReviewFixTests.h"
#include "ThreadCpuTime.h"
#include "TestSupport.h"

#include "Engine/Core/Application.h"
#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/FloatText.h"
#include "Engine/Core/Layer.h"
#include "Engine/Core/LayerStack.h"
#include "Engine/Core/LongPaths.h"
#include "Engine/Assets/NativeFile.h"
#include "Engine/Diagnostics/Profiler.h"
#include "Engine/Jobs/FrameTaskGraph.h"
#include "Engine/Jobs/JobSystem.h"
#include "Engine/Renderer/PortableShaderContract.h"
#include "Engine/Renderer/SceneExposurePass.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Platform/Headless/HeadlessWindow.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #define WIN32_LEAN_AND_MEAN
    #include <Windows.h>
#endif

#if defined(GE_PLATFORM_LINUX) || defined(GE_PLATFORM_MACOS)
    #include <sys/stat.h>
#endif

namespace Engine
{
    // Friend of Application (see Application.h): the only way a test can drive
    // the private main loop of a headless Application.
    struct ApplicationTestAccess
    {
        static void Run(Application& application) { application.Run(); }
    };
}

namespace
{
    using namespace Engine;
    using Clock = std::chrono::steady_clock;

    bool Check(bool condition, std::string_view message)
    {
        if (!condition)
            std::cerr << "Core review-fix test failed: " << message << '\n';
        return condition;
    }

    // Records the phase order of every loop iteration as one letter each: U for
    // OnUpdate (a frame was rendered), I for OnUiRender, B for
    // OnBackgroundUpdate. It scripts the resize events the headless window
    // delivers inside the loop's own poll, which is where GLFW delivers them.
    class PhaseProbeLayer final : public Layer
    {
    public:
        explicit PhaseProbeLayer(std::chrono::milliseconds minimizedFor)
            : Layer("PhaseProbe"), m_MinimizedFor(minimizedFor)
        {
        }

        void OnUpdate(Timestep timestep) override
        {
            (void)timestep;
            Phases.push_back('U');
            if (m_UpdateCount++ == 0)
            {
                // Delivered by the poll inside the next iteration's rendered
                // branch: the window minimizes in the middle of a frame.
                Window().QueueResize(0, 0);
            }
            else if (m_RestoreQueued)
            {
                Application::Get().Close();
            }
        }

        void OnUiRender() override { Phases.push_back('I'); }

        void OnBackgroundUpdate() override
        {
            Phases.push_back('B');
            if (!m_MinimizedAt)
                m_MinimizedAt = Clock::now();
            // At least three iterations, however late a loaded machine schedules them.
            if (!m_RestoreQueued && Clock::now() - *m_MinimizedAt >= m_MinimizedFor
                && std::count(Phases.begin(), Phases.end(), 'B') >= 3)
            {
                // Delivered by the wait inside the next minimized iteration: the
                // window is restored in the middle of an iteration that rendered
                // no frame.
                Window().QueueResize(1280, 720);
                m_RestoreQueued = true;
            }
        }

        std::string Phases;

    private:
        static HeadlessWindow& Window()
        {
            return static_cast<HeadlessWindow&>(Application::Get().GetWindow());
        }

        std::chrono::milliseconds m_MinimizedFor;
        std::optional<Clock::time_point> m_MinimizedAt;
        size_t m_UpdateCount = 0;
        bool m_RestoreQueued = false;
    };

    class HeadlessTestApplication final : public Application
    {
    public:
        explicit HeadlessTestApplication(ApplicationSpecification specification)
            : Application(std::move(specification))
        {
        }
    };

    ApplicationSpecification MakeHeadlessSpecification(std::string name)
    {
        ApplicationSpecification specification;
        specification.Name = std::move(name);
        specification.Window.Headless = true;
        // Zero means unbounded; the probe layers close the application.
        specification.MaxFrames = 0;
        return specification;
    }

    // The job system the suite shares: make sure it runs for the test and leave
    // it as it was found.
    class ScopedJobSystem
    {
    public:
        explicit ScopedJobSystem(u32 workers)
        {
            JobSystem& jobs = JobSystem::Get();
            m_WasRunning = jobs.IsRunning();
            if (!m_WasRunning)
                jobs.Initialize(workers);
        }

        ~ScopedJobSystem()
        {
            JobSystem& jobs = JobSystem::Get();
            if (m_WasRunning && !jobs.IsRunning())
                jobs.Initialize();
            else if (!m_WasRunning && jobs.IsRunning())
                jobs.Shutdown();
        }

    private:
        bool m_WasRunning = false;
    };

    class OnDetachRaisesFlagLayer final : public Layer
    {
    public:
        explicit OnDetachRaisesFlagLayer(std::shared_ptr<std::atomic<bool>> cancel)
            : Layer("OnDetachRaisesFlag"), m_Cancel(std::move(cancel))
        {
        }

        void OnDetach() override { m_Cancel->store(true, std::memory_order_release); }

    private:
        std::shared_ptr<std::atomic<bool>> m_Cancel;
    };

    class ThrowingAttachLayer final : public Layer
    {
    public:
        explicit ThrowingAttachLayer(int& detachCount)
            : Layer("ThrowingAttach"), m_DetachCount(detachCount)
        {
        }

        void OnAttach() override { throw std::runtime_error("attach failed"); }
        void OnDetach() override { ++m_DetachCount; }

    private:
        int& m_DetachCount;
    };

    class NamedLayer final : public Layer
    {
    public:
        explicit NamedLayer(std::string name)
            : Layer(std::move(name))
        {
        }
    };

    std::string LayerOrder(LayerStack& layers)
    {
        std::string order;
        for (const Scope<Layer>& layer : layers)
            order += layer->GetName() + ";";
        return order;
    }

    // Occupies workers until released, with a safety timeout so a failed
    // assertion cannot hang the suite.
    struct WorkerBlockers
    {
        std::atomic<bool> Release { false };
        std::atomic<u32> Started { 0 };
        std::atomic<u32> Ended { 0 };
    };
}

namespace SpiralTests
{
    // Behavior: a minimized window runs no UI phase (layers' OnUiRender draws
    // ImGui and is only legal inside an open UI frame), runs the background hook
    // instead, makes one decision per iteration even when a resize is delivered
    // by the loop's own poll in either direction, and does not spin: the loop
    // waits for events with a bounded timeout.
    // Oracle: the exact per-iteration phase string of a scripted minimize and
    // restore, and a wall-clock bound on the iterations a 150 ms minimize takes.
    bool TestApplicationMinimizeLatchesOneUiDecisionAndBacksOff()
    {
        ScopedJobSystem jobs(1);
        auto application = std::make_unique<HeadlessTestApplication>(MakeHeadlessSpecification("MinimizeProbe"));
        PhaseProbeLayer* probe = static_cast<PhaseProbeLayer*>(
            application->PushLayer(CreateScope<PhaseProbeLayer>(std::chrono::milliseconds(150))));

        const auto start = Clock::now();
        ApplicationTestAccess::Run(*application);
        const double elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const std::string phases = probe->Phases;
        application.reset();

        // Iteration 0 renders with its UI. Iteration 1 minimizes inside its own
        // poll: it rendered a frame but the window is no longer drawable, so the
        // UI phase must not run. Every minimized iteration is background only,
        // including the one whose wait delivers the restore (no frame was
        // rendered, so no UI frame). The next iteration renders and ends the run.
        const bool shape = phases.size() >= 8 && phases.rfind("UIUB", 0) == 0
            && phases.compare(phases.size() - 2, 2, "UI") == 0;
        bool middleIsBackground = shape;
        for (size_t index = 4; shape && index + 2 < phases.size(); ++index)
            middleIsBackground = middleIsBackground && phases[index] == 'B';
        const size_t backgroundIterations = static_cast<size_t>(std::count(phases.begin(), phases.end(), 'B'));
        const bool uiOnlyWhenRendered = std::count(phases.begin(), phases.end(), 'I') == 2
            && std::count(phases.begin(), phases.end(), 'U') == 3;

        return Check(shape && middleIsBackground,
                "minimized iterations run only the background hook (phases: " + phases + ")")
            && Check(uiOnlyWhenRendered, "OnUiRender runs only in the two iterations that rendered a UI frame")
            // A 150 ms minimize with a 16 ms bounded wait is about ten iterations; a spinning loop
            // runs millions. The bound is per elapsed time, so a stalled machine cannot exceed it.
            && Check(backgroundIterations >= 3 && static_cast<double>(backgroundIterations) * 2.5 <= elapsedMs,
                "the minimized loop waits instead of spinning (" + std::to_string(backgroundIterations)
                    + " iterations in " + std::to_string(elapsedMs) + " ms)")
            && Check(elapsedMs >= 100.0, "the minimized interval was actually waited out");
    }

    // Behavior: process teardown destroys the Application (detaching layers,
    // which raise their jobs' cancellation) before the job system joins its
    // workers, so a long cancellable job is cancelled instead of being awaited.
    // Oracle: a job that only finishes on cancel or after a long safety timeout;
    // the job must have observed the cancel, not its timeout.
    bool TestApplicationShutdownCancelsLayerJobsBeforeJoiningWorkers()
    {
        ScopedJobSystem jobs(2);
        auto application = std::make_unique<HeadlessTestApplication>(MakeHeadlessSpecification("ShutdownOrderProbe"));
        const auto cancel = std::make_shared<std::atomic<bool>>(false);
        application->PushLayer(CreateScope<OnDetachRaisesFlagLayer>(cancel));

        const auto started = std::make_shared<std::atomic<bool>>(false);
        const auto outcome = std::make_shared<std::atomic<int>>(0);
        JobSystem::Get().Submit([cancel, started, outcome]
        {
            started->store(true, std::memory_order_release);
            const auto deadline = Clock::now() + SpiralTests::kHangGuard;
            while (!cancel->load(std::memory_order_acquire) && Clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            outcome->store(cancel->load(std::memory_order_acquire) ? 1 : 2, std::memory_order_release);
        }, "CancellableLongJob");
        for (const auto deadline = Clock::now() + kHangGuard; !started->load(std::memory_order_acquire) && Clock::now() < deadline;)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!Check(started->load(), "the long job started"))
        {
            cancel->store(true);
            return false;
        }

        DestroyApplicationThenShutdownJobs(application.release());

        // Joining before cancelling would leave the job running until its own timeout (outcome 2).
        return Check(outcome->load() == 1, "the job observed the layer's cancellation instead of timing out")
            && Check(!JobSystem::Get().IsRunning(), "the job system is shut down after teardown");
    }

    // Behavior: a layer whose OnAttach throws is not registered and is never
    // detached; the stack keeps its other layers and its layer/overlay split.
    // Oracle: detach counter, layer count and iteration order.
    bool TestLayerStackRollsBackALayerWhoseAttachThrows()
    {
        int detachCount = 0;
        LayerStack layers;
        layers.PushLayer(CreateScope<NamedLayer>("A"));
        layers.PushOverlay(CreateScope<NamedLayer>("Overlay"));

        bool threwLayer = false;
        try
        {
            layers.PushLayer(CreateScope<ThrowingAttachLayer>(detachCount));
        }
        catch (const std::runtime_error&)
        {
            threwLayer = true;
        }
        bool threwOverlay = false;
        try
        {
            layers.PushOverlay(CreateScope<ThrowingAttachLayer>(detachCount));
        }
        catch (const std::runtime_error&)
        {
            threwOverlay = true;
        }
        // The insertion index must have been restored: a new layer still lands
        // before the overlay.
        layers.PushLayer(CreateScope<NamedLayer>("B"));
        const std::string order = LayerOrder(layers);
        layers.Clear();

        return Check(threwLayer && threwOverlay, "OnAttach failures propagate")
            && Check(detachCount == 0, "a layer whose attach failed is never detached")
            && Check(order == "A;B;Overlay;", "the stack keeps its layers and layer/overlay boundary (" + order + ")");
    }

    // Behavior (POSIX): replacing a file keeps its permission bits, a new file is
    // private, a symlinked destination directory is followed, and a very long
    // target name still gets a temporary name inside NAME_MAX.
    bool TestAtomicFilePreservesModeFollowsSymlinkedParentAndBoundsTemporaryNames()
    {
#if defined(GE_PLATFORM_LINUX) || defined(GE_PLATFORM_MACOS)
        std::error_code error;
        const std::filesystem::path root = std::filesystem::temp_directory_path()
            / ("CoreReviewFixAtomic-" + std::to_string(static_cast<u64>(Clock::now().time_since_epoch().count())));
        std::filesystem::create_directories(root / "real", error);
        if (!Check(!error, "fixture directory"))
            return false;

        const auto readFile = [](const std::filesystem::path& path)
        {
            std::ifstream input(path, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        };
        const auto modeOf = [](const std::filesystem::path& path)
        {
            struct stat info {};
            return ::stat(path.c_str(), &info) == 0 ? static_cast<int>(info.st_mode & 07777) : -1;
        };

        bool ok = true;
        std::string writeError;

        // Mode preservation.
        const std::filesystem::path shared = root / "shared.txt";
        { std::ofstream(shared) << "old"; }
        ::chmod(shared.c_str(), 0664);
        ok &= Check(WriteFileAtomically(shared, "new contents", writeError), "replace an existing file: " + writeError);
        ok &= Check(readFile(shared) == "new contents", "the replacement content is published");
        ok &= Check(modeOf(shared) == 0664, "the replacement keeps the target's mode (got " + std::to_string(modeOf(shared)) + ")");

        const std::filesystem::path fresh = root / "fresh.txt";
        ok &= Check(WriteFileAtomically(fresh, "x", writeError), "create a new file: " + writeError);
        ok &= Check(modeOf(fresh) == 0600, "a new file is owner-only");

        // Symlinked destination directory.
        std::filesystem::create_directory_symlink(root / "real", root / "link", error);
        ok &= Check(!error, "fixture symlink");
        ok &= Check(WriteFileAtomically(root / "link" / "through.txt", "linked", writeError),
            "a symlinked destination directory is followed: " + writeError);
        ok &= Check(readFile(root / "real" / "through.txt") == "linked", "the file lands in the link target");

        // Long target name: the temporary name must stay under NAME_MAX.
        const std::filesystem::path longName = root / (std::string(240, 'n') + ".txt");
        ok &= Check(WriteFileAtomically(longName, "long", writeError), "a 244-byte file name is writable: " + writeError);
        ok &= Check(readFile(longName) == "long", "the long-named file has its content");

        size_t leftovers = 0;
        for (const auto& entry : std::filesystem::directory_iterator(root))
        {
            const std::string name = entry.path().filename().string();
            leftovers += name.find(".tmp.") != std::string::npos ? 1 : 0;
        }
        ok &= Check(leftovers == 0, "no temporary file is left behind");

        std::filesystem::remove_all(root, error);
        return ok;
#else
        SpiralTests::ReportSkipped("the NAME_MAX temporary-name case is POSIX-only");
        return true;
#endif
    }

    // Behavior (Windows): during a replacement the file's name can be missing, so a reader waits
    // for it instead of reporting a lost file. A save blocked by another program or by the
    // read-only mark keeps the old bytes, leaves no temporary file and says why.
    bool TestAtomicFileReadersWaitForReplacementAndBlockedSavesSayWhy()
    {
#if defined(_WIN32)
        std::error_code error;
        const std::filesystem::path root = std::filesystem::temp_directory_path()
            / ("CoreReviewFixReplace-" + std::to_string(static_cast<u64>(Clock::now().time_since_epoch().count())));
        std::filesystem::create_directories(root, error);
        if (!Check(!error, "fixture directory"))
            return false;
        const auto readFile = [](const std::filesystem::path& path)
        {
            std::ifstream input = OpenAtomicallyReplacedFile(path, std::ios::in | std::ios::binary);
            return input ? std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>())
                : std::string("<not opened>");
        };

        bool ok = true;
        const std::filesystem::path target = root / "work.txt";
        // The same event the writer holds while it renames, with the name still missing.
        const HANDLE replacing = ::CreateEventW(nullptr, TRUE, FALSE, L"Local\\SpiralReplacingFile");
        ok &= Check(replacing != nullptr, "fixture event");
        std::string lateError;
        std::thread writer([&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            (void)WriteFileAtomically(target, "old", lateError);
            ::CloseHandle(replacing);
        });
        const std::string waited = readFile(target);
        writer.join();
        ok &= Check(waited == "old", "a reader waits for a replacement in flight, it read: " + waited + " " + lateError);
        ok &= Check(readFile(root / "absent.txt") == "<not opened>", "a file that does not exist does not open");

        std::string writeError;
        const HANDLE holder = ::CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, 0, nullptr);
        ok &= Check(holder != INVALID_HANDLE_VALUE, "another program holds the file");
        ok &= Check(!WriteFileAtomically(target, "new", writeError)
                && writeError.find("another program is using it") != std::string::npos,
            "a save blocked by a holder names the reason, it said: " + writeError);
        ok &= Check(readFile(target) == "old", "the blocked save keeps the old bytes");
        ::CloseHandle(holder);

        ::SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_READONLY);
        ok &= Check(!WriteFileAtomically(target, "new", writeError)
                && writeError.find("read-only") != std::string::npos,
            "a save over a read-only file names the reason, it said: " + writeError);
        ::SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);
        ok &= Check(readFile(target) == "old", "the refused save keeps the old bytes");
        ok &= Check(WriteFileAtomically(target, "new", writeError) && readFile(target) == "new",
            "the save works once the file is free: " + writeError);
        ok &= Check(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator()) == 1,
            "no temporary file is left behind");
        std::filesystem::remove_all(root, error);
        return ok;
#else
        SpiralTests::ReportSkipped("a POSIX rename is one step for readers and no reader blocks it");
        return true;
#endif
    }

    // Behavior: a worker-lane frame task completes even when every worker is
    // occupied by long background jobs (the calling thread runs it), and the
    // task still runs on a worker when workers are free.
    // Oracle: Execute returns while every blocker is still running (they only end on
    // release or a safety timeout); the profile hook reports which thread ran
    // the task.
    bool TestFrameTaskGraphRunsWorkerTasksWhenEveryWorkerIsBusy()
    {
        ScopedJobSystem jobs(2);
        JobSystem& system = JobSystem::Get();
        const u32 workers = system.GetWorkerCount();
        auto blockers = std::make_shared<WorkerBlockers>();
        for (u32 index = 0; index < workers; ++index)
        {
            system.Submit([blockers]
            {
                blockers->Started.fetch_add(1, std::memory_order_acq_rel);
                const auto deadline = Clock::now() + SpiralTests::kHangGuard;
                while (!blockers->Release.load(std::memory_order_acquire) && Clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                blockers->Ended.fetch_add(1, std::memory_order_acq_rel);
            }, "Blocker");
        }
        for (const auto deadline = Clock::now() + kHangGuard;
            blockers->Started.load(std::memory_order_acquire) < workers && Clock::now() < deadline;)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!Check(blockers->Started.load() == workers, "every worker is occupied"))
        {
            blockers->Release.store(true);
            system.WaitIdle();
            return false;
        }

        const std::thread::id caller = std::this_thread::get_id();
        std::atomic<bool> workerTaskRan { false };
        std::atomic<bool> workerTaskOnCaller { false };
        FrameTaskGraph busyGraph;
        FrameTaskDescription workerTask;
        workerTask.Name = "BusyWorkerTask";
        workerTask.Lane = FrameTaskLane::Worker;
        workerTask.Execute = [&]
        {
            workerTaskOnCaller.store(std::this_thread::get_id() == caller);
            workerTaskRan.store(true);
        };
        const FrameTaskId first = busyGraph.AddTask(std::move(workerTask));
        FrameTaskDescription followUp;
        followUp.Name = "AfterWorkerTask";
        followUp.Lane = FrameTaskLane::CallingThread;
        followUp.Dependencies = { first };
        followUp.Execute = [] {};
        busyGraph.AddTask(std::move(followUp));

        bool reportedFallback = false;
        FrameTaskExecutionOptions busyOptions;
        busyOptions.ProfileHook = [&](const FrameTaskProfileEvent& event)
        {
            if (event.Phase == FrameTaskProfilePhase::End && event.Task == first)
                reportedFallback = event.CallerFallback && event.WorkerIndex == kInvalidJobWorkerIndex;
        };
        const FrameTaskGraphResult busyResult = busyGraph.Execute(system, busyOptions);
        const u32 endedBlockers = blockers->Ended.load(std::memory_order_acquire);

        blockers->Release.store(true, std::memory_order_release);
        system.WaitIdle();

        bool ok = Check(busyResult.Succeeded() && workerTaskRan.load(), "the graph completes while every worker is busy")
            && Check(endedBlockers == 0, "Execute did not queue behind the blockers")
            && Check(workerTaskOnCaller.load(), "the starved worker task ran on the calling thread")
            && Check(reportedFallback, "the profile event reports the caller fallback");

        // With free workers the task still goes to a worker.
        size_t onWorker = 0;
        constexpr size_t iterations = 20;
        for (size_t iteration = 0; iteration < iterations; ++iteration)
        {
            FrameTaskGraph freeGraph;
            FrameTaskDescription task;
            task.Name = "FreeWorkerTask";
            task.Lane = FrameTaskLane::Worker;
            task.Execute = [] {};
            freeGraph.AddTask(std::move(task));
            FrameTaskExecutionOptions options;
            options.ProfileHook = [&](const FrameTaskProfileEvent& event)
            {
                if (event.Phase == FrameTaskProfilePhase::End && event.WorkerIndex != kInvalidJobWorkerIndex
                    && !event.CallerFallback)
                    ++onWorker;
            };
            ok &= Check(freeGraph.Execute(system, options).Succeeded(), "free-worker graph succeeds");
            // A worker still accounting for this job counts as busy to the next graph.
            system.WaitIdle();
        }
        ok &= Check(onWorker == iterations, "with idle workers every worker-lane task runs on a worker ("
            + std::to_string(onWorker) + "/" + std::to_string(iterations) + ")");
        return ok;
    }

    // Behavior: WaitIdle returns only after the job and everything it captured
    // has been destroyed.
    // Oracle: a capture whose destructor takes 30 ms and then raises a flag.
    bool TestJobSystemWaitIdleOutlastsJobCaptureDestruction()
    {
        struct SlowDestroy
        {
            explicit SlowDestroy(std::atomic<bool>& flag) : Flag(flag) {}
            ~SlowDestroy()
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                Flag.store(true, std::memory_order_release);
            }
            std::atomic<bool>& Flag;
        };

        ScopedJobSystem jobs(1);
        bool ok = true;
        for (int round = 0; round < 3; ++round)
        {
            std::atomic<bool> destroyed { false };
            std::atomic<bool> ran { false };
            {
                auto capture = std::make_shared<SlowDestroy>(destroyed);
                JobSystem::Get().Submit([capture, &ran] { ran.store(true); }, "CaptureDestruction");
            }
            JobSystem::Get().WaitIdle();
            ok &= Check(ran.load() && destroyed.load(std::memory_order_acquire),
                "WaitIdle returned before the job's captured state was destroyed");
        }
        return ok;
    }

    // Behavior: a job's work can be finished and visible to another thread while
    // the job is still pending and not yet counted as completed; WaitIdle closes
    // that window. Callers must not read completion statistics before it.
    // Oracle: the worker is held between the two points by a capture whose
    // destructor blocks until the test releases it.
    bool TestJobSystemAccountsForJobAfterItsWorkFinished()
    {
        struct Gate
        {
            std::atomic<bool> Finished { false };
            std::atomic<bool> Release { false };
        };
        struct BlockingDestroy
        {
            explicit BlockingDestroy(std::shared_ptr<Gate> gate) : State(std::move(gate)) {}
            ~BlockingDestroy()
            {
                State->Finished.store(true, std::memory_order_release);
                const auto deadline = Clock::now() + SpiralTests::kHangGuard;
                while (!State->Release.load(std::memory_order_acquire) && Clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::shared_ptr<Gate> State;
        };

        ScopedJobSystem jobs(1);
        JobSystem& system = JobSystem::Get();
        system.WaitIdle();
        const JobSystemStatistics before = system.GetStatistics();

        const auto gate = std::make_shared<Gate>();
        std::atomic<bool> ran { false };
        {
            auto capture = std::make_shared<BlockingDestroy>(gate);
            system.Submit([capture = std::move(capture), &ran] { ran.store(true); }, "AccountingWindow");
        }
        for (const auto deadline = Clock::now() + SpiralTests::kHangGuard;
            !gate->Finished.load(std::memory_order_acquire) && Clock::now() < deadline;)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

        const bool workFinished = gate->Finished.load(std::memory_order_acquire) && ran.load();
        const JobSystemStatistics during = system.GetStatistics();
        const size_t pendingDuring = system.GetPendingJobCount();
        gate->Release.store(true, std::memory_order_release);
        system.WaitIdle();
        const JobSystemStatistics after = system.GetStatistics();

        return Check(workFinished, "the job's work finished while its worker was held")
            && Check(during.SubmittedJobs == before.SubmittedJobs + 1 && during.CompletedJobs == before.CompletedJobs
                    && pendingDuring == 1,
                "a finished job stays pending and uncounted until its worker accounts for it")
            && Check(after.CompletedJobs == before.CompletedJobs + 1 && system.GetPendingJobCount() == 0,
                "WaitIdle returns only after the job is counted");
    }

    // Behavior: several profile scopes (and a function scope) can share one
    // block, and the scope name may be a temporary string. Pre-fix this did not
    // compile because ## pasted the token __LINE__ instead of its value.
    bool TestProfileScopesCanShareABlock()
    {
        GE_PROFILE_SCOPE("first");
        GE_PROFILE_SCOPE(std::string("Job:") + "second");
        GE_PROFILE_FUNCTION();
        return true;
    }

    bool TestLongPathsWorkWithoutTheRegistrySetting()
    {
#if !defined(_WIN32)
        return true;
#else
        namespace fs = std::filesystem;
        std::vector<std::string> failures;
        const auto check = [&failures](bool passed, const char* what) { if (!passed) failures.push_back(what); };
        std::error_code error;
        std::string why;
        const fs::path top = fs::temp_directory_path() / ("spiral-long-path-"
            + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::path deep = top;
        while (deep.native().size() < 300)
            deep /= std::string(60, 'd');

        // Without the process flag Windows refuses, whatever LongPathsEnabled says: this program has no
        // longPathAware manifest, so only EnableLongPaths can have set it.
        check(!EnableLongPaths(false), "the flag can be cleared");
        check(!fs::create_directories(deep, error) && error, "a long path is refused without the flag");
        check(EnableLongPaths(), "long paths are turned on");

        const auto exercise = [&check](const fs::path& directory)
        {
            std::error_code error;
            std::string why;
            fs::create_directories(directory, error);
            check(!error, "long directories are created");
            const fs::path file = directory / "value.txt";
            check(WriteFileAtomically(file, "first", why) && WriteFileAtomically(file, "second", why),
                "a long path is written and replaced atomically");
            std::ifstream input = OpenAtomicallyReplacedFile(file, std::ios::binary);
            std::string text;
            check(static_cast<bool>(input >> text) && text == "second", "a long path is read back");
            input.close();
            fs::create_directories(directory / "staged", error);
            const DirectoryPublishStatus published = PublishDirectoryNoReplace(directory / "staged", directory / "final", why);
            check(published == DirectoryPublishStatus::Published
                    || published == DirectoryPublishStatus::PublishedDurabilityUnconfirmed,
                "a long directory is published");
            const NativeFile owned = CreateOwnerOnlyDirectoryPath(directory / "private");
            check(owned.IsOpen() && owned.IsOwnerOnlyDirectory(), "a long directory is created owner-only");
            const NativeFile parent = OpenDirectoryPath(directory, false, NativeShare::Pinned);
            check(parent.IsOpen(), "a long directory is pinned");
            for (const char* name : { "CON", "nul.txt", "x:stream", "trailing.", "trailing ", "..", "a\\b" })
                check(!CreateFileAt(parent, name).IsOpen(), "a device, stream or reinterpreted name is refused");
        };
        exercise(deep);

        // Shaders of a project there: the source is read from it and both compilers write their cache into it.
        const ShaderSourceFile shipped = ShaderLibrary::LoadSource("Engine/Shaders/ExposureHistogram.hlsl", "Long path test");
        const fs::path sourcePath = deep / "Shaders" / "ExposureHistogram.hlsl";
        fs::create_directories(sourcePath.parent_path(), error);
        std::ofstream(sourcePath, std::ios::binary) << shipped.Source;
        const ShaderSourceFile source = ShaderLibrary::LoadSource(sourcePath.string(), "Long path test");
        check(source.Status == ShaderSourceStatus::Loaded && source.Source == shipped.Source, "a long shader path loads");
        const PortableShaderRequest request = MakeSceneExposureShaderRequest(source, "MeterCS", 1);
        const PortableShaderPackage package = SlangShaderCompiler(deep / "cache").Compile(request);
        check(PortableShaderContract::ValidatePackage(request, package, why), "a shader compiles in a long path");
        check(fs::exists(deep / "cache", error) && !fs::is_empty(deep / "cache", error), "its cache is in the long path");

        // The same through a network path. The drive's administrative share needs no configuration, but
        // Windows only offers it to an elevated account.
        const std::wstring drive = top.root_name().native();
        const fs::path share = L"\\\\localhost\\" + drive.substr(0, 1) + L"$";
        if (drive.size() == 2 && fs::is_directory(share, error))
            exercise(share / deep.relative_path().parent_path() / "network" / deep.filename());
        else
            std::cout << "  network share not reachable from this account; UNC not exercised\n";

        // Windows itself looks for the temp folder without end when the flag is on and the folder is past
        // MAX_PATH. The search reads TMP again on every turn, so giving TMP back ends it.
        const fs::path usual = fs::temp_directory_path();
        const fs::path deepTemp = deep / "temp";
        fs::create_directories(deepTemp, error);
        _wputenv_s(L"TMP", deepTemp.c_str());
        EnableLongPaths();
        size_t shortFormSize = 0;
        _wgetenv_s(&shortFormSize, nullptr, 0, L"TMP");
        std::promise<fs::path> found;
        std::future<fs::path> answer = found.get_future();
        std::thread search([found = std::move(found)]() mutable
        {
            std::error_code ignored;
            found.set_value(fs::temp_directory_path(ignored));
        });
        const bool answered = answer.wait_for(std::chrono::seconds(60)) == std::future_status::ready;
        _wputenv_s(L"TMP", usual.c_str());
        search.join();
        check(answered, "Windows finds a temp folder when TMP is past MAX_PATH");
        if (shortFormSize == 0)
            std::cout << "  this volume has no short names; a long TMP is passed over\n";
        else
            check(answered && fs::equivalent(answer.get(), deepTemp, error), "a TMP past MAX_PATH is the temp folder");

        fs::remove_all(top, error);
        check(!error, "long trees are removed");
        for (const std::string& failure : failures)
            std::cerr << "  Long path test failed: " << failure << '\n';
        return failures.empty();
#endif
    }

    // Behavior: ParseFloatingPoint and a stream with TextLocale read every finite value back bit for
    // bit, subnormals included, whatever the process locale, and refuse all that is not a number.
    // Oracle: the value the text was written from, and std::from_chars where the library has it.
    bool TestDecimalTextReadsTheSameOnEverySystem()
    {
        const ForeignStreamLocale foreign;
        const auto holds = [](auto value)
        {
            using Float = decltype(value);
            std::ostringstream text;
            text.imbue(std::locale::classic());
            text << std::setprecision(std::numeric_limits<Float>::max_digits10) << value;
            std::istringstream stream(text.str());
            stream.imbue(TextLocale());
            Float parsed {};
            Float streamed {};
            return Check(ParseFloatingPoint(text.str(), parsed) && parsed == value
                && stream >> streamed && streamed == value && stream.eof(), text.str() + " reads back exactly");
        };

        std::mt19937_64 random(20261224);
        bool ok = true;
        for (int index = 0; ok && index < 20000; ++index)
        {
            const std::uint64_t bits = random();
            const float narrow = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
            const double wide = std::bit_cast<double>(bits);
            ok = (!std::isfinite(narrow) || holds(narrow)) && (!std::isfinite(wide) || holds(wide))
                && holds(std::bit_cast<float>(static_cast<std::uint32_t>(bits) & 0x807fffffu))
                && holds(std::bit_cast<double>(bits & 0x800fffffffffffffull));
#if defined(__cpp_lib_to_chars)
            const std::string text = std::to_string(random()) + "e" + std::to_string(static_cast<int>(random() % 700) - 360);
            const auto agrees = [&](auto expected)
            {
                decltype(expected) parsed {};
                return std::from_chars(text.data(), text.data() + text.size(), expected).ec != std::errc {}
                    || Check(ParseFloatingPoint(text, parsed) && parsed == expected, text + " rounds like from_chars");
            };
            ok = ok && agrees(0.0f) && agrees(0.0);
#endif
        }

        for (const char* text : { "", "+1", " 1", "1 ", "1,5", "0x10", "inf", "nan", "1e400", "-1e400", "--1", "1.5f", "e5", "." })
        {
            double value = 7.0;
            ok &= Check(!ParseFloatingPoint(text, value) && value == 7.0, std::string("refused: '") + text + "'");
        }
        std::istringstream stream("+5 1e-39;1e-400 inf");
        stream.imbue(TextLocale());
        float first = 0.0f;
        float second = 0.0f;
        char separator = 0;
        double third = 1.0;
        ok &= Check(stream >> first >> second >> separator >> third && first == 5.0f && second == 1e-39f
            && separator == ';' && third == 0.0, "a stream reads a plus, a subnormal, and a value too small to hold as zero");
        ok &= Check(!(stream >> third), "a stream refuses infinity");
        return ok;
    }
}
