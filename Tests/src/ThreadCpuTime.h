#pragma once

#include <algorithm>
#include <chrono>
#include <limits>

namespace SpiralTests
{
    // Ends a wait that only a broken build leaves open. It never judges speed: a correct build
    // leaves the wait as soon as the awaited event happens, however slow the machine is.
    inline constexpr std::chrono::seconds kHangGuard { 60 };

    // CPU time this thread consumed. Other processes and preemption add nothing to it, so a cost
    // check decides the same on an idle and on an overloaded machine; a wall clock does not.
    double ThreadCpuMilliseconds();

    template<typename Body>
    double CpuMillisecondsOf(Body&& body)
    {
        const double start = ThreadCpuMilliseconds();
        body();
        return ThreadCpuMilliseconds() - start;
    }

    // How many times more CPU `large` needs than `small`, from the best of five interleaved runs.
    // For inputs that differ by a factor k, linear work gives about k and quadratic work k * k.
    template<typename Small, typename Large>
    double CpuGrowth(Small&& small, Large&& large)
    {
        double bestSmall = std::numeric_limits<double>::max();
        double bestLarge = std::numeric_limits<double>::max();
        for (int run = 0; run < 5; ++run)
        {
            bestSmall = std::min(bestSmall, CpuMillisecondsOf(small));
            bestLarge = std::min(bestLarge, CpuMillisecondsOf(large));
        }
        return bestLarge / std::max(bestSmall, 1e-6);
    }
}
