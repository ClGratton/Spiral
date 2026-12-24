#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/ColorPipelineSettings.h"

#include <array>
#include <optional>

namespace Engine
{
    // Written by Shaders/ExposureHistogram.hlsl, which holds the same constants.
    // Bin i is centred on 2^(-24 + i / 6.4) of the stored, pre-exposed luminance.
    struct SceneExposureHistogram
    {
        static constexpr u32 BinCount = 256;
        static constexpr double MinimumLog2 = -24.0;
        static constexpr double BinsPerStop = 6.4;

        std::array<u32, BinCount> Bins {};
        u32 Black = 0;
    };

    // What the meter found in one frame. Pixels that are not scene light (the
    // picked background with the sky off, invalid values) are not in the histogram.
    struct SceneExposureMeasurement
    {
        enum class Kind { Nothing, Black, Light } Result = Kind::Nothing;
        // For Light: the EV100 that shows the metered luminance as 18% grey.
        double EV100 = 0.0;
    };

    // `frameEV100` is the exposure the metered frame was stored with. It cancels
    // out, so the result depends on the light in the scene only.
    SceneExposureMeasurement MeterSceneExposure(
        const SceneExposureHistogram& histogram, double frameEV100);

    // Exposure state of one renderer output. It never reads a clock or the GPU.
    class AutomaticExposure final
    {
    public:
        // The exposure for the next frame. A cut drops the past: the next
        // measurement of a frame after it is taken over at once.
        double Advance(const RendererColorPipelineSettings& settings, bool cut, double elapsedSeconds);
        // `cut` is GetCut() at the time the metered frame was advanced.
        // True when it is the first light seen since the cut.
        bool Observe(const SceneExposureMeasurement& measurement, u64 cut);
        // The exposure for a frame that must not adapt.
        double Hold(const RendererColorPipelineSettings& settings);
        // Goes to the metered value without fading, for a frame that is not shown yet.
        double Settle(const RendererColorPipelineSettings& settings);
        // No light was metered since the last cut, so the right exposure is unknown.
        bool AwaitsFirst() const { return !m_Started || m_AwaitingFirst; }
        u64 GetCut() const { return m_Cut; }
        // Late measurements of earlier frames stay ignored.
        void Reset()
        {
            const u64 cut = m_Cut + 1;
            *this = {};
            m_Cut = cut;
        }

    private:
        u64 m_Cut = 0;
        bool m_Started = false;
        bool m_AwaitingFirst = false;
        bool m_TakeOver = false;
        double m_Metered = 0.0;
        double m_Adapted = 0.0;
    };
}
