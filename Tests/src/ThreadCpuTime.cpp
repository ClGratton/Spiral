#include "ThreadCpuTime.h"

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <Windows.h>
#else
    #include <time.h>
#endif

namespace SpiralTests
{
    double ThreadCpuMilliseconds()
    {
#if defined(_WIN32)
        // GetThreadTimes advances in 15.6 ms ticks. Cycles are exact; one busy loop finds their rate.
        const auto cycles = []
        {
            ULONG64 value = 0;
            ::QueryThreadCycleTime(::GetCurrentThread(), &value);
            return static_cast<double>(value);
        };
        const auto cpuTicks = []
        {
            FILETIME created {}, exited {}, kernel {}, user {};
            ::GetThreadTimes(::GetCurrentThread(), &created, &exited, &kernel, &user);
            const auto ticks = [](const FILETIME& time)
            {
                return (static_cast<ULONG64>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            };
            return static_cast<double>(ticks(kernel) + ticks(user));
        };
        static const double cyclesPerMillisecond = [&]
        {
            const auto nextTick = [&]
            {
                const double before = cpuTicks();
                double now = before;
                while (now == before)
                    now = cpuTicks();
                return now;
            };
            const double startTicks = nextTick();
            const double startCycles = cycles();
            double endTicks = startTicks;
            while (endTicks - startTicks < 1'000'000.0) // 100 ms
                endTicks = nextTick();
            return (cycles() - startCycles) / ((endTicks - startTicks) / 10'000.0);
        }();
        return cycles() / cyclesPerMillisecond;
#else
        timespec time {};
        ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time);
        return static_cast<double>(time.tv_sec) * 1000.0 + static_cast<double>(time.tv_nsec) / 1'000'000.0;
#endif
    }
}
