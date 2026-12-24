#include "Engine/Diagnostics/CrashHandler.h"

#include "Engine/Core/Log.h"

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#if defined(GE_PLATFORM_WINDOWS)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
    #if defined(_MSC_VER)
        #include <DbgHelp.h>
        #pragma comment(lib, "dbghelp.lib")
    #endif
#else
    #include <execinfo.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace Engine
{
    namespace
    {
        std::mutex s_ReportMutex;
        std::string s_ApplicationName = "Spiral";
        std::atomic_bool s_Installed = false;
        std::uint32_t s_ReportSequence = 0;
        // Resolved once at Install, before the Application constructor can change
        // the working directory, so receipts and reports always share one tree.
        std::filesystem::path s_CrashDirectory = std::filesystem::path("output") / "crashes";

#if !defined(GE_PLATFORM_WINDOWS)
        std::atomic<int> s_SignalReceiptFile = -1;
        std::atomic_flag s_SignalReceiptClaimed = ATOMIC_FLAG_INIT;
        std::filesystem::path s_SignalReceiptPath;
        static_assert(std::atomic<int>::is_always_lock_free,
            "The POSIX fatal-signal callback requires a lock-free descriptor publication.");

        constexpr char s_AbortReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=SIGABRT disposition=reset-reraise enrichment=none\n";
        constexpr char s_FloatingPointReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=SIGFPE disposition=reset-reraise enrichment=none\n";
        constexpr char s_IllegalInstructionReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=SIGILL disposition=reset-reraise enrichment=none\n";
        constexpr char s_SegmentationViolationReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=SIGSEGV disposition=reset-reraise enrichment=none\n";
        constexpr char s_BusErrorReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=SIGBUS disposition=reset-reraise enrichment=none\n";
        constexpr char s_UnknownSignalReceipt[] =
            "SpiralFatalSignalReceiptV1 signal=UNKNOWN disposition=reset-reraise enrichment=none\n";
        constexpr std::array<int, 5> s_PosixFatalSignals { SIGABRT, SIGFPE, SIGILL, SIGSEGV, SIGBUS };

        // A stack-overflow SIGSEGV has no stack to push the handler frame on, so
        // the handler runs on this alternate stack (SA_ONSTACK). sigaltstack is
        // per thread: only the thread that calls Install, normally main(), is
        // covered; an overflow on a worker thread still dies by the default
        // action and leaves its armed empty receipt.
        constexpr std::size_t s_AlternateStackSize = 64 * 1024;
        alignas(16) char s_AlternateStack[s_AlternateStackSize];

        struct SignalReceipt
        {
            const char* Data;
            std::size_t Size;
        };

        SignalReceipt GetSignalReceipt(int signal) noexcept
        {
            switch (signal)
            {
                case SIGABRT: return { s_AbortReceipt, sizeof(s_AbortReceipt) - 1 };
                case SIGFPE: return { s_FloatingPointReceipt, sizeof(s_FloatingPointReceipt) - 1 };
                case SIGILL: return { s_IllegalInstructionReceipt, sizeof(s_IllegalInstructionReceipt) - 1 };
                case SIGSEGV: return { s_SegmentationViolationReceipt, sizeof(s_SegmentationViolationReceipt) - 1 };
                case SIGBUS: return { s_BusErrorReceipt, sizeof(s_BusErrorReceipt) - 1 };
                default: return { s_UnknownSignalReceipt, sizeof(s_UnknownSignalReceipt) - 1 };
            }
        }

        void HandlePosixFatalSignal(int signal) noexcept
        {
            if (!s_SignalReceiptClaimed.test_and_set(std::memory_order_relaxed))
            {
                const int receiptFile = s_SignalReceiptFile.load(std::memory_order_relaxed);
                if (receiptFile >= 0)
                {
                    const SignalReceipt receipt = GetSignalReceipt(signal);
                    std::size_t written = 0;
                    for (int attempt = 0; attempt < 4 && written < receipt.Size; ++attempt)
                    {
                        const ssize_t result = ::write(receiptFile, receipt.Data + written, receipt.Size - written);
                        if (result <= 0)
                            break;
                        written += static_cast<std::size_t>(result);
                    }
                }
            }

            if (::kill(::getpid(), signal) != 0)
                ::_exit(128 + signal);
        }
#endif

        std::string SanitizeFilePart(std::string_view value)
        {
            std::string sanitized;
            sanitized.reserve(value.size());

            for (char character : value)
            {
                const bool isAlphaNumeric = (character >= 'a' && character <= 'z') ||
                    (character >= 'A' && character <= 'Z') ||
                    (character >= '0' && character <= '9');

                sanitized.push_back(isAlphaNumeric ? character : '-');
            }

            while (!sanitized.empty() && sanitized.back() == '-')
                sanitized.pop_back();

            return sanitized.empty() ? "Spiral" : sanitized;
        }

        std::string FormatTimestampForFile(std::chrono::system_clock::time_point timePoint)
        {
            const std::time_t time = std::chrono::system_clock::to_time_t(timePoint);
            std::tm localTime = {};

#if defined(_WIN32)
            localtime_s(&localTime, &time);
#else
            localtime_r(&time, &localTime);
#endif

            std::ostringstream stream;
            stream << std::put_time(&localTime, "%Y%m%d-%H%M%S");
            return stream.str();
        }

        std::string FormatTimestampForReport(std::chrono::system_clock::time_point timePoint)
        {
            const std::time_t time = std::chrono::system_clock::to_time_t(timePoint);
            std::tm localTime = {};

#if defined(_WIN32)
            localtime_s(&localTime, &time);
#else
            localtime_r(&time, &localTime);
#endif

            std::ostringstream stream;
            stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S %Z");
            return stream.str();
        }

        // Part of the file name: two processes that end in one second keep both reports.
        unsigned long CurrentProcessId()
        {
#if defined(GE_PLATFORM_WINDOWS)
            return GetCurrentProcessId();
#else
            return static_cast<unsigned long>(getpid());
#endif
        }

        std::filesystem::path BuildReportPath()
        {
            const auto now = std::chrono::system_clock::now();
            const std::string fileName = SanitizeFilePart(s_ApplicationName) + "-" + FormatTimestampForFile(now) + "-" +
                std::to_string(CurrentProcessId()) + "-" + std::to_string(++s_ReportSequence) + ".txt";
            return s_CrashDirectory / fileName;
        }

#if defined(GE_PLATFORM_WINDOWS)
        const char* SignalName(int signal)
        {
            switch (signal)
            {
                case SIGABRT: return "SIGABRT";
                case SIGFPE: return "SIGFPE";
                case SIGILL: return "SIGILL";
                case SIGINT: return "SIGINT";
                case SIGSEGV: return "SIGSEGV";
                case SIGTERM: return "SIGTERM";
            }

            return "Unknown signal";
        }
#endif

#if defined(_MSC_VER)
        void WriteSymbol(std::ostream& stream, const void* frame)
        {
            const HANDLE process = GetCurrentProcess();
            // The search path is the current folder, so a symbol server named in the
            // environment is never asked. The program itself names its symbol file.
            static const bool ready = (SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS),
                SymInitialize(process, ".", TRUE) != FALSE);
            if (!ready)
                return;

            constexpr ULONG nameCapacity = 512;
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + nameCapacity] = {};
            SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = nameCapacity;
            // One byte back: a frame holds the address after its call.
            const DWORD64 address = reinterpret_cast<DWORD64>(frame) - 1;
            DWORD64 symbolOffset = 0;
            if (SymFromAddr(process, address, &symbolOffset, symbol))
                stream << " " << symbol->Name;
            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD lineOffset = 0;
            if (SymGetLineFromAddr64(process, address, &lineOffset, &line))
                stream << " (" << line.FileName << ":" << line.LineNumber << ")";
        }
#endif

        std::string CaptureStackTrace()
        {
            std::ostringstream stream;
            stream << "Stack trace:" << '\n';

#if defined(GE_PLATFORM_WINDOWS)
            std::array<void*, 64> frames = {};
            const USHORT frameCount = CaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);

            if (frameCount == 0)
            {
                stream << "  <unavailable>" << '\n';
                return stream.str();
            }

            for (USHORT index = 0; index < frameCount; ++index)
            {
                stream << "  #" << index << " " << frames[index];
#if defined(_MSC_VER)
                WriteSymbol(stream, frames[index]);
#endif
                stream << '\n';
            }
#else
            std::array<void*, 64> frames = {};
            const int frameCount = backtrace(frames.data(), static_cast<int>(frames.size()));
            char** symbols = backtrace_symbols(frames.data(), frameCount);

            if (!symbols)
            {
                stream << "  <unavailable>" << '\n';
                return stream.str();
            }

            for (int index = 0; index < frameCount; ++index)
                stream << "  #" << index << " " << symbols[index] << '\n';

            std::free(symbols);
#endif

            return stream.str();
        }

        std::string CurrentThreadId()
        {
            std::ostringstream stream;
            stream << std::this_thread::get_id();
            return stream.str();
        }

        void HandleTerminate()
        {
            // A second terminate while reporting (bad_alloc is a plausible first
            // cause) skips straight to termination instead of recursing.
            static std::atomic_flag reporting = ATOMIC_FLAG_INIT;
            if (!reporting.test_and_set())
            {
                try
                {
                    std::string details = "std::terminate called";

                    if (std::exception_ptr exception = std::current_exception())
                    {
                        try
                        {
                            std::rethrow_exception(exception);
                        }
                        catch (const std::exception& caught)
                        {
                            details = caught.what();
                        }
                        catch (...)
                        {
                            details = "Non-standard exception active during std::terminate";
                        }
                    }

                    const auto path = CrashHandler::WriteReport("Fatal terminate", details);
                    Log::Error("Fatal terminate. Crash report: ", path.string());
                }
                catch (...)
                {
                }
            }

#if defined(GE_PLATFORM_WINDOWS)
            std::_Exit(1);
#else
            // Terminate through SIGABRT like the default handler: the POSIX fatal
            // signal handler publishes the receipt and re-raises with the default
            // action, so the host core-dump policy and the signal exit status
            // survive. _Exit(1) would bypass both.
            std::abort();
#endif
        }

#if defined(GE_PLATFORM_WINDOWS)
        void HandleSignal(int signal)
        {
            std::ostringstream details;
            details << SignalName(signal) << " (" << signal << ")";

            const auto path = CrashHandler::WriteReport("Fatal signal", details.str());
            Log::Error("Fatal signal. Crash report: ", path.string());

            _exit(128 + signal);
        }
#endif

#if defined(GE_PLATFORM_WINDOWS)
        LONG WINAPI HandleWindowsException(EXCEPTION_POINTERS* exceptionPointers)
        {
            std::ostringstream details;
            details << "Exception code: 0x" << std::hex << exceptionPointers->ExceptionRecord->ExceptionCode << '\n';
            details << "Exception address: " << exceptionPointers->ExceptionRecord->ExceptionAddress;

            const auto path = CrashHandler::WriteReport("Unhandled Windows exception", details.str());
            Log::Error("Unhandled Windows exception. Crash report: ", path.string());
            return EXCEPTION_EXECUTE_HANDLER;
        }
#endif
    }

    void CrashHandler::Install()
    {
        bool expected = false;
        if (!s_Installed.compare_exchange_strong(expected, true))
            return;

        {
            std::error_code absoluteError;
            std::filesystem::path absoluteDirectory = std::filesystem::absolute(s_CrashDirectory, absoluteError);
            if (!absoluteError)
                s_CrashDirectory = std::move(absoluteDirectory);
        }

        std::set_terminate(HandleTerminate);

#if defined(GE_PLATFORM_WINDOWS)
        std::signal(SIGABRT, HandleSignal);
        std::signal(SIGFPE, HandleSignal);
        std::signal(SIGILL, HandleSignal);
        std::signal(SIGSEGV, HandleSignal);
        std::signal(SIGTERM, HandleSignal);
        SetUnhandledExceptionFilter(HandleWindowsException);
#else
        std::error_code directoryError;
        const std::filesystem::path receiptDirectory = s_CrashDirectory;
        std::filesystem::create_directories(receiptDirectory, directoryError);

        if (!directoryError)
        {
            const auto now = std::chrono::system_clock::now();
            for (std::uint32_t attempt = 1; attempt <= 32; ++attempt)
            {
                const std::string fileName = "Spiral-" + FormatTimestampForFile(now) + "-" +
                    std::to_string(getpid()) + "-" + std::to_string(attempt) + ".receipt";
                const std::filesystem::path path = receiptDirectory / fileName;
                const std::string nativePath = path.string();
                const int receiptFile = ::open(nativePath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                    S_IRUSR | S_IWUSR);
                if (receiptFile < 0)
                    continue;

                if (::fchmod(receiptFile, S_IRUSR | S_IWUSR) != 0)
                {
                    ::close(receiptFile);
                    std::error_code removeError;
                    std::filesystem::remove(path, removeError);
                    continue;
                }

                s_SignalReceiptPath = path;
                s_SignalReceiptFile.store(receiptFile, std::memory_order_release);
                break;
            }
        }

        struct sigaction action = {};
        action.sa_handler = HandlePosixFatalSignal;
        sigemptyset(&action.sa_mask);
        sigaddset(&action.sa_mask, SIGABRT);
        sigaddset(&action.sa_mask, SIGFPE);
        sigaddset(&action.sa_mask, SIGILL);
        sigaddset(&action.sa_mask, SIGSEGV);
        sigaddset(&action.sa_mask, SIGBUS);
        action.sa_flags = SA_RESETHAND | SA_NODEFER;

        stack_t alternateStack = {};
        alternateStack.ss_sp = s_AlternateStack;
        alternateStack.ss_size = s_AlternateStackSize;
        if (::sigaltstack(&alternateStack, nullptr) == 0)
            action.sa_flags |= SA_ONSTACK;
        else
            Log::Warn("POSIX fatal-signal alternate stack could not be installed; stack overflow cannot publish a receipt");

        bool handlersInstalled = true;
        for (const int signal : s_PosixFatalSignals)
            handlersInstalled = sigaction(signal, &action, nullptr) == 0 && handlersInstalled;

        if (s_SignalReceiptFile.load(std::memory_order_acquire) < 0)
            Log::Warn("POSIX fatal-signal receipt could not be armed; default signal termination remains available");
        if (!handlersInstalled)
            Log::Warn("One or more POSIX fatal-signal handlers could not be installed");
#endif

        Log::Info("Crash handler installed");
    }

    void CrashHandler::Shutdown()
    {
#if !defined(GE_PLATFORM_WINDOWS)
        struct sigaction defaultAction = {};
        defaultAction.sa_handler = SIG_DFL;
        sigemptyset(&defaultAction.sa_mask);

        bool handlersRestored = true;
        for (const int signal : s_PosixFatalSignals)
            handlersRestored = sigaction(signal, &defaultAction, nullptr) == 0 && handlersRestored;
        if (!handlersRestored)
        {
            Log::Warn("One or more POSIX fatal-signal dispositions could not be restored; receipt remains armed");
            return;
        }

        stack_t disabledStack = {};
        disabledStack.ss_flags = SS_DISABLE;
        ::sigaltstack(&disabledStack, nullptr);

        const int receiptFile = s_SignalReceiptFile.exchange(-1, std::memory_order_acq_rel);
        if (receiptFile >= 0)
            ::close(receiptFile);

        if (!s_SignalReceiptPath.empty())
        {
            std::error_code error;
            std::filesystem::remove(s_SignalReceiptPath, error);
            s_SignalReceiptPath.clear();
        }
#endif
    }

    void CrashHandler::SetApplicationName(std::string_view applicationName)
    {
        std::scoped_lock lock(s_ReportMutex);
        s_ApplicationName = applicationName.empty() ? "Spiral" : std::string(applicationName);
    }

    std::filesystem::path CrashHandler::WriteReport(std::string_view reason, std::string_view details)
    {
        std::scoped_lock lock(s_ReportMutex);

        const std::filesystem::path path = BuildReportPath();
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);

        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output)
            return {};

        output << BuildReport(reason, details);
        return path;
    }

    std::string CrashHandler::BuildReport(std::string_view reason, std::string_view details)
    {
        const auto now = std::chrono::system_clock::now();

        std::ostringstream stream;
        stream << "Spiral crash report" << '\n';
        stream << "===================" << '\n';
        stream << "Application: " << s_ApplicationName << '\n';
        stream << "Reason: " << reason << '\n';
        stream << "Time: " << FormatTimestampForReport(now) << '\n';
        stream << "Thread: " << CurrentThreadId() << '\n';

#if defined(GE_PLATFORM_WINDOWS)
        stream << "Platform: Windows" << '\n';
        stream << "Process ID: " << GetCurrentProcessId() << '\n';
        stream << "Thread ID: " << GetCurrentThreadId() << '\n';
#elif defined(GE_PLATFORM_MACOS)
        stream << "Platform: macOS" << '\n';
        stream << "Process ID: " << getpid() << '\n';
#elif defined(GE_PLATFORM_LINUX)
        stream << "Platform: Linux" << '\n';
        stream << "Process ID: " << getpid() << '\n';
#else
        stream << "Platform: Unknown" << '\n';
#endif

#if defined(GE_DEBUG)
        stream << "Configuration: Debug" << '\n';
#elif defined(GE_RELEASE)
        stream << "Configuration: Release" << '\n';
#elif defined(GE_DIST)
        stream << "Configuration: Dist" << '\n';
#else
        stream << "Configuration: Unknown" << '\n';
#endif

        if (!details.empty())
            stream << '\n' << "Details:" << '\n' << details << '\n';

        stream << '\n' << CaptureStackTrace();
        return stream.str();
    }
}
