#pragma once

#include "Engine/Renderer/Renderer.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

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

        // More than the first frames of a Debug Editor need (90 ms at 5 fps), so that an idle computer
        // delivers on time; the fourth frame takes longer than the cadence in force.
        double NextFrameMilliseconds(double targetFramesPerSecond)
        {
            m_FrameMilliseconds = 600.0 / FirstTargetFramesPerSecond
                + (m_Frames == 3 ? 1000.0 / targetFramesPerSecond : 0.0);
            return m_FrameMilliseconds;
        }

        // Empty when the frame was paced as it had to be; otherwise what was wrong.
        std::string Check(const RendererFrameTiming& timing, double targetFramesPerSecond, double gpuMilliseconds)
        {
            const bool interFrame = timing.FramePacingPolicy.Candidate == SmoothFrametimeCandidate::InterFrame;
            const double cadence = 1000.0 / targetFramesPerSecond;
            const Interval previous = m_Previous;
            const std::optional<RendererFrameTiming> previousTiming = std::exchange(m_PreviousTiming, timing);
            m_Previous = { false, cadence, m_FrameMilliseconds, PhaseOffset(timing, RendererFrameLifecyclePhase::PresentEnd) };

            // The first record of every frame only says that Responsive does not wait.
            const auto isPacing = [](const RendererFrameWaitTiming& wait) { return wait.Kind == RendererFrameWaitKind::IntentionalPacing; };
            const auto begin = timing.Waits.empty() ? timing.Waits.end() : timing.Waits.begin() + 1;
            const auto records = std::count_if(begin, timing.Waits.end(), isPacing);
            if (records == 0 && !interFrame)
                return {}; // Nothing was submitted, so no gate was passed.
            if (records != 1)
                return "it has " + std::to_string(records) + " pacing records instead of one";
            const RendererFrameWaitTiming& wait = *std::find_if(begin, timing.Waits.end(), isPacing);

            m_Previous.Released = wait.ReleasedMillisecondsFromFrameStart;

            const bool first = m_Frames++ == 0;
            const double expected = first ? 0.0 : std::max(0.0, cadence - m_FrameMilliseconds);
            const bool waited = expected > 0.0;
            m_Previous.Waited = waited;
            m_Previous.Milliseconds += expected;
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
            // the previous one.
            const double requested = interFrame ? cadence : previous.Cadence;
            const bool intervalWaited = interFrame ? waited : previous.Waited;
            const u64 source = interFrame ? timing.FrameIndex : timing.FrameIndex - 1;
            // The live records of both frames, with the times that were scripted instead of what this
            // computer needed: the limiter must be the target exactly when there was a wait.
            if (previousTiming && previousTiming->FrameIndex + 1 == timing.FrameIndex)
            {
                RendererFrameTiming scripted = timing;
                RendererFrameTiming work = *previousTiming;
                scripted.StartToStartMilliseconds = interFrame ? m_Previous.Milliseconds : previous.Milliseconds;
                work.CpuActiveMilliseconds = work.GpuMilliseconds = 0.0;
                const auto limiter = ClassifyEffectiveLimitingSource(scripted, &work, RendererBackend::NVRHID3D12);
                const bool named = limiter.Source == RendererEffectiveLimitingSource::RequestedTargetCadence;
                if (named != intervalWaited || (named && limiter.SourceFrameIndex != source))
                    return "a delivery without delay would have made the limiter " + std::string(ToString(limiter.Source));
            }
            // What this computer delivered. If that was late, the target must not be named.
            const bool target = timing.EffectiveLimitingSource == RendererEffectiveLimitingSource::RequestedTargetCadence;
            const bool onTime = intervalWaited && gpuMilliseconds < 0.5 * requested
                && std::abs(timing.StartToStartMilliseconds - requested) <= 0.05 * requested;
            m_OnTimeFrames += onTime ? 1 : 0;
            if (m_Frames <= kScriptedFrames)
                m_Deliveries += (m_Deliveries.empty() ? "" : ",") + std::to_string(static_cast<int>(
                    timing.StartToStartMilliseconds - previous.Released + wait.BeganMillisecondsFromFrameStart)) + "/"
                    + std::to_string(static_cast<int>(m_FrameMilliseconds)) + ">" + std::to_string(static_cast<int>(timing.StartToStartMilliseconds));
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
                + " onTime=" + std::to_string(m_OnTimeFrames) + " workMs/scriptedMs>startToStartMs=" + m_Deliveries;
        }

        const double FirstTargetFramesPerSecond;

    private:
        // Times that are compared come from one clock; only their conversion to double differs.
        static constexpr double kRoundingMilliseconds = 0.001;

        struct Interval
        {
            bool Waited = false;
            double Cadence = 0.0;
            double Milliseconds = 0.0; // Scripted: the frame and its wait.
            std::optional<double> PresentEnd;
            double Released = 0.0;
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
        std::string m_Deliveries;
        Interval m_Previous;
        std::optional<RendererFrameTiming> m_PreviousTiming;
    };
}
