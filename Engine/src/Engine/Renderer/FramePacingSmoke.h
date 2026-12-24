#pragma once

#include "Engine/Renderer/Renderer.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Engine
{
    // The oracle of --smooth-frametime-candidate-smoke. It decides how long every frame took
    // (ScriptedFramePacingClock), so it knows the exact wait of each one on an idle and on a busy
    // computer alike. Where the wait ran is read from the order of real recorded times.
    class FramePacingSmoke
    {
    public:
        static constexpr size_t kScriptedFrames = 6;

        explicit FramePacingSmoke(double firstTargetFramesPerSecond)
            : FirstTargetFramesPerSecond(firstTargetFramesPerSecond) {}

        // A quarter of the first cadence; the fourth frame takes longer than the cadence in force.
        double NextFrameMilliseconds(double targetFramesPerSecond)
        {
            m_FrameMilliseconds = 250.0 / FirstTargetFramesPerSecond
                + (m_Frames == 3 ? 1000.0 / targetFramesPerSecond : 0.0);
            return m_FrameMilliseconds;
        }

        // Empty when the frame was paced as it had to be; otherwise what was wrong.
        std::string Check(const RendererFrameTiming& timing, double targetFramesPerSecond, double gpuMilliseconds)
        {
            const bool interFrame = timing.FramePacingPolicy.Candidate == SmoothFrametimeCandidate::InterFrame;
            const double cadence = 1000.0 / targetFramesPerSecond;
            const Interval previous = m_Previous;
            m_Previous = { false, cadence, PhaseOffset(timing, RendererFrameLifecyclePhase::PresentEnd) };

            // The first record of every frame only says that Responsive does not wait.
            const auto isPacing = [](const RendererFrameWaitTiming& wait) { return wait.Kind == RendererFrameWaitKind::IntentionalPacing; };
            const auto begin = timing.Waits.empty() ? timing.Waits.end() : timing.Waits.begin() + 1;
            const auto records = std::count_if(begin, timing.Waits.end(), isPacing);
            if (records == 0 && !interFrame)
                return {}; // Nothing was submitted, so no gate was passed.
            if (records != 1)
                return "it has " + std::to_string(records) + " pacing records instead of one";
            const RendererFrameWaitTiming& wait = *std::find_if(begin, timing.Waits.end(), isPacing);

            const bool first = m_Frames++ == 0;
            const double expected = first ? 0.0 : std::max(0.0, cadence - m_FrameMilliseconds);
            const bool waited = expected > 0.0;
            m_Previous.Waited = waited;
            if (m_Frames <= kScriptedFrames && !first)
                ++(waited ? m_WaitedFrames : m_LateFrames);

            if (wait.Applied != waited || wait.DeadlineMissed != (!waited && !first)
                || std::abs(wait.Milliseconds - expected) > kRoundingMilliseconds)
                return "it took " + std::to_string(m_FrameMilliseconds) + " ms at " + std::to_string(targetFramesPerSecond)
                    + " fps and waited " + std::to_string(wait.Milliseconds) + " ms instead of " + std::to_string(expected);

            // The place: after the previous Present and before the frame starts, or between the
            // simulation and the submission.
            const std::optional<double> after = !interFrame ? PhaseOffset(timing, RendererFrameLifecyclePhase::InputSimulation)
                : previous.PresentEnd ? std::optional<double>(*previous.PresentEnd - timing.StartToStartMilliseconds) : std::nullopt;
            const double before = interFrame ? 0.0
                : PhaseOffset(timing, RendererFrameLifecyclePhase::RenderSubmission).value_or(0.0);
            if ((after && wait.BeganMillisecondsFromFrameStart < *after - kRoundingMilliseconds)
                || wait.ReleasedMillisecondsFromFrameStart > before + kRoundingMilliseconds)
                return "its wait ran from " + std::to_string(wait.BeganMillisecondsFromFrameStart) + " to "
                    + std::to_string(wait.ReleasedMillisecondsFromFrameStart) + " ms after the frame start, outside "
                    + (after ? std::to_string(*after) : "any") + " to " + std::to_string(before);
            if (wait.ReleasedMillisecondsFromFrameStart - wait.BeganMillisecondsFromFrameStart < expected - kRoundingMilliseconds)
                return "its wait of " + std::to_string(expected) + " ms did not really pass";

            // What limited the interval that ends here. Its wait is this frame's, or the gate wait of
            // the previous one. A busy computer may deliver late, and then the target must not be named.
            const double requested = interFrame ? cadence : previous.Cadence;
            const bool intervalWaited = interFrame ? waited : previous.Waited;
            const u64 source = interFrame ? timing.FrameIndex : timing.FrameIndex - 1;
            const bool target = timing.EffectiveLimitingSource == RendererEffectiveLimitingSource::RequestedTargetCadence;
            const bool onTime = intervalWaited && gpuMilliseconds < 0.5 * requested
                && std::abs(timing.StartToStartMilliseconds - requested) <= 0.05 * requested;
            m_OnTimeFrames += onTime ? 1 : 0;
            if ((onTime && (!target || timing.EffectiveLimitingSourceFrameIndex != source))
                || (target && (!intervalWaited || timing.StartToStartMilliseconds > 1.5 * requested)))
                return "it started " + std::to_string(timing.StartToStartMilliseconds) + " ms after the previous one, "
                    + std::to_string(requested) + " ms were requested, and the limiter is "
                    + ToString(timing.EffectiveLimitingSource);
            return {};
        }

        bool IsComplete() const { return m_Frames >= kScriptedFrames; }

        std::string Describe() const
        {
            return "waited=" + std::to_string(m_WaitedFrames) + " late=" + std::to_string(m_LateFrames)
                + " onTime=" + std::to_string(m_OnTimeFrames);
        }

        const double FirstTargetFramesPerSecond;

    private:
        // Times that are compared come from one clock; only their conversion to double differs.
        static constexpr double kRoundingMilliseconds = 0.001;

        struct Interval
        {
            bool Waited = false;
            double Cadence = 0.0;
            std::optional<double> PresentEnd;
        };

        static std::optional<double> PhaseOffset(const RendererFrameTiming& timing, RendererFrameLifecyclePhase phase)
        {
            for (const RendererFrameLifecycleEvent& event : timing.Lifecycle)
            {
                if (event.Phase == phase)
                    return event.MillisecondsFromFrameStart;
            }
            return std::nullopt;
        }

        double m_FrameMilliseconds = 0.0;
        size_t m_Frames = 0;
        size_t m_WaitedFrames = 0;
        size_t m_LateFrames = 0;
        size_t m_OnTimeFrames = 0;
        Interval m_Previous;
    };
}
