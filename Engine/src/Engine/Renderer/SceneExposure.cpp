#include "Engine/Renderer/SceneExposure.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        // Share of the lit pixels left out at each end: deep shadow below, the sun,
        // glints and lamps above.
        constexpr double kLowFraction = 0.10;
        constexpr double kHighFraction = 0.90;
        constexpr double kMiddleGrey = 0.18;
        // Darker scene luminance counts as black. A half float can store it up to EV100 13.
        constexpr double kBlackLog2Luminance = -10.0;
        constexpr double kBlackVisibleEV100 = 13.0;
        // Fewer lit pixels than this say nothing about the scene.
        constexpr double kMinimumLitFraction = 0.001;
        constexpr double kSettledStops = 0.001;
    }

    SceneExposureMeasurement MeterSceneExposure(
        const SceneExposureHistogram& histogram, double frameEV100)
    {
        SceneExposureMeasurement result;
        const auto sceneLog2 = [frameEV100](u32 bin)
        {
            return SceneExposureHistogram::MinimumLog2
                + bin / SceneExposureHistogram::BinsPerStop + frameEV100;
        };
        double lit = 0.0;
        double black = histogram.Black;
        for (u32 bin = 0; bin < SceneExposureHistogram::BinCount; ++bin)
            (sceneLog2(bin) < kBlackLog2Luminance ? black : lit) += histogram.Bins[bin];
        if (!std::isfinite(frameEV100) || lit + black <= 0.0)
            return result;
        if (lit < (lit + black) * kMinimumLitFraction)
        {
            result.Result = SceneExposureMeasurement::Kind::Black;
            return result;
        }

        double below = 0.0;
        double sum = 0.0;
        for (u32 bin = 0; bin < SceneExposureHistogram::BinCount; ++bin)
        {
            if (sceneLog2(bin) < kBlackLog2Luminance)
                continue;
            const double above = below + histogram.Bins[bin];
            const double used = std::min(above, lit * kHighFraction) - std::max(below, lit * kLowFraction);
            if (used > 0.0)
                sum += used * sceneLog2(bin);
            below = above;
        }
        result.Result = SceneExposureMeasurement::Kind::Light;
        result.EV100 = sum / (lit * (kHighFraction - kLowFraction)) - std::log2(kMiddleGrey);
        return result;
    }

    double AutomaticExposure::Hold(const RendererColorPipelineSettings& settings)
    {
        if (!m_Started)
        {
            // Nothing is known before the first measurement. The project's manual
            // value is the best guess there is.
            m_Started = true;
            m_AwaitingFirst = true;
            m_Metered = settings.ManualExposureEV100;
            m_Adapted = std::clamp(m_Metered,
                settings.AutomaticMinimumEV100, settings.AutomaticMaximumEV100);
        }
        // Outside the adaptation, so an edit shows at once.
        return std::clamp(m_Adapted - settings.ExposureCompensation,
            kMinimumManualExposureEV100, kMaximumManualExposureEV100);
    }

    double AutomaticExposure::Advance(
        const RendererColorPipelineSettings& settings, bool cut, double elapsedSeconds)
    {
        Hold(settings);
        if (cut)
        {
            ++m_Cut;
            m_AwaitingFirst = true;
            m_TakeOver = false;
        }
        const double target = std::clamp(m_Metered,
            settings.AutomaticMinimumEV100, settings.AutomaticMaximumEV100);
        const double speed = target > m_Adapted
            ? settings.AdaptationSpeedBrighter : settings.AdaptationSpeedDarker;
        // Exact for any split of the same time into frames.
        const double remaining = m_TakeOver ? 0.0
            : std::exp(-speed * std::max(elapsedSeconds, 0.0));
        m_Adapted = target + (m_Adapted - target) * remaining;
        if (std::abs(m_Adapted - target) < kSettledStops)
            m_Adapted = target;
        m_TakeOver = false;
        return Hold(settings);
    }

    double AutomaticExposure::Settle(const RendererColorPipelineSettings& settings)
    {
        Hold(settings);
        m_Adapted = std::clamp(m_Metered,
            settings.AutomaticMinimumEV100, settings.AutomaticMaximumEV100);
        m_TakeOver = false;
        return Hold(settings);
    }

    bool AutomaticExposure::Observe(const SceneExposureMeasurement& measurement, u64 cut)
    {
        using Kind = SceneExposureMeasurement::Kind;
        if (!m_Started || cut != m_Cut)
            return false;
        // A black frame keeps the exposure. It only comes down to where the
        // darkest metered light would no longer be stored as zero.
        if (measurement.Result == Kind::Black)
            m_Metered = std::min(m_Metered, kBlackVisibleEV100);
        if (measurement.Result != Kind::Light || !std::isfinite(measurement.EV100))
            return false;
        m_Metered = measurement.EV100;
        const bool first = m_AwaitingFirst;
        m_TakeOver = m_TakeOver || first;
        m_AwaitingFirst = false;
        return first;
    }
}
