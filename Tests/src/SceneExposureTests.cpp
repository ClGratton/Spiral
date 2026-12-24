#include "SceneExposureTests.h"

#include "Engine/Renderer/SceneExposure.h"
#include "Engine/Renderer/SceneExposurePass.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <filesystem>
#include <iostream>
#include <limits>
#include <vector>

namespace SpiralTests
{
    using namespace Engine;

    namespace
    {
        using Kind = SceneExposureMeasurement::Kind;

        bool Check(bool condition, const char* message)
        {
            if (!condition)
                std::cerr << "    " << message << '\n';
            return condition;
        }

        bool Near(double actual, double expected, double tolerance, const char* message)
        {
            if (std::abs(actual - expected) <= tolerance)
                return true;
            std::cerr << "    " << message << ": got " << actual << ", expected " << expected << '\n';
            return false;
        }

        struct Patch
        {
            double Luminance;
            u32 Pixels;
        };

        // The image a renderer stores at `ev100`, as the shader counts it:
        // 32 per pixel, split between the two nearest of 256 bins from 2^-24 to 2^15.8.
        SceneExposureHistogram Photograph(const std::vector<Patch>& scene, double ev100)
        {
            SceneExposureHistogram histogram;
            for (const Patch& patch : scene)
            {
                const double position = (std::log2(patch.Luminance) - ev100 + 24.0) * 6.4;
                if (!(position >= 0.0))
                {
                    histogram.Black += 32 * patch.Pixels;
                    continue;
                }
                const double bounded = std::min(position, 255.0);
                const u32 low = static_cast<u32>(bounded);
                const u32 high = static_cast<u32>(std::lround((bounded - low) * 32.0));
                histogram.Bins[low] += (32 - high) * patch.Pixels;
                if (high != 0)
                    histogram.Bins[low + 1] += high * patch.Pixels;
            }
            return histogram;
        }

        double Metered(const std::vector<Patch>& scene, double ev100)
        {
            const SceneExposureMeasurement result = MeterSceneExposure(Photograph(scene, ev100), ev100);
            return result.Result == Kind::Light ? result.EV100 : std::numeric_limits<double>::quiet_NaN();
        }

        struct Run
        {
            std::vector<double> Exposure;
            // Largest step against the direction of travel.
            double Backwards = 0.0;
        };

        // A constant scene seen through the whole loop: each frame is stored with
        // the exposure in use and its histogram arrives three frames later.
        constexpr int kLatencyFrames = 3;
        Run Simulate(AutomaticExposure& exposure, const RendererColorPipelineSettings& settings,
            const std::vector<Patch>& scene, int framesPerSecond, double seconds)
        {
            struct InFlight { SceneExposureHistogram Histogram; double EV100; u64 Cut; };
            std::deque<InFlight> inFlight;
            Run run;
            const int frames = static_cast<int>(seconds * framesPerSecond);
            for (int frame = 0; frame < frames; ++frame)
            {
                if (inFlight.size() == kLatencyFrames)
                {
                    const InFlight& done = inFlight.front();
                    exposure.Observe(MeterSceneExposure(done.Histogram, done.EV100), done.Cut);
                    inFlight.pop_front();
                }
                const double ev100 = exposure.Advance(settings, false, 1.0 / framesPerSecond);
                run.Exposure.push_back(ev100);
                inFlight.push_back({ Photograph(scene, ev100), ev100, exposure.GetCut() });
            }
            const double direction = run.Exposure.back() >= run.Exposure.front() ? 1.0 : -1.0;
            for (size_t frame = 1; frame < run.Exposure.size(); ++frame)
                run.Backwards = std::max(run.Backwards,
                    (run.Exposure[frame - 1] - run.Exposure[frame]) * direction);
            return run;
        }

        RendererColorPipelineSettings Automatic(double start)
        {
            RendererColorPipelineSettings settings;
            settings.ExposureMode = RendererExposureMode::Automatic;
            settings.ManualExposureEV100 = start;
            settings.ExposureCompensation = 0.0;
            return settings;
        }
    }

    bool TestExposureMeterReadsKnownLuminancePatterns()
    {
        bool passed = true;
        // 18% grey at EV100 e is a luminance of 0.18 * 2^e, whatever exposure the frame used.
        for (const double scene : { -1.0, 4.3, 13.0 })
            for (const double frame : { -4.0, 0.0, 7.7, 13.0, 16.0 })
                passed &= Near(Metered({ { 0.18 * std::exp2(scene), 1000 } }, frame), scene, 0.02,
                    "a flat grey scene meters at its own EV100");
        // Halves at 1 and 4 average to 2 in stops: log2(2 / 0.18).
        passed &= Near(Metered({ { 1.0, 500 }, { 4.0, 500 } }, 0.0), 3.474, 0.02, "two equal halves");
        // 30% at 1 and 70% at 16: the middle 80% holds 20% and 60%, so 4 * 60 / 80 = 3 stops.
        passed &= Near(Metered({ { 1.0, 300 }, { 16.0, 700 } }, 5.0), 3.0 - std::log2(0.18), 0.03, "uneven halves");
        return passed;
    }

    bool TestExposureMeterIgnoresWhatIsNotTheScene()
    {
        const double grey = 0.18 * std::exp2(10.0);
        const auto kind = [](const SceneExposureHistogram& histogram, double ev100)
        {
            return MeterSceneExposure(histogram, ev100).Result;
        };
        bool passed = Near(Metered({ { grey, 9700 }, { 1.6e9, 300 } }, 10.0), 10.0, 0.02,
            "a sun disk over 3% of the image changes nothing");
        passed &= Near(Metered({ { grey, 99990 }, { 1.0e7, 10 } }, 10.0), 10.0, 0.02, "a few bright pixels change nothing");
        passed &= Near(Metered({ { 0.0, 9500 }, { grey, 500 } }, 10.0), 10.0, 0.02,
            "a mostly black frame is exposed for its lit part");
        passed &= Check(kind({}, 10.0) == Kind::Nothing, "an empty scene measures nothing");
        passed &= Check(kind(Photograph({ { 0.0, 1000 } }, 10.0), 10.0) == Kind::Black, "an all black frame is black");
        passed &= Check(kind(Photograph({ { 0.0, 100000 }, { grey, 5 } }, 10.0), 10.0) == Kind::Black,
            "five lit pixels in a black frame are not a scene");
        passed &= Check(kind(Photograph({ { grey, 1000 } }, 0.0), std::numeric_limits<double>::quiet_NaN()) == Kind::Nothing,
            "an invalid exposure measures nothing");
        return passed;
    }

    bool TestAutomaticExposureConvergesAlikeAtAnyFrameRate()
    {
        bool passed = true;
        for (const int framesPerSecond : { 30, 240 })
        {
            const RendererColorPipelineSettings settings = Automatic(5.0);
            const std::vector<Patch> room { { 0.18 * std::exp2(5.0), 700 }, { 0.18 * std::exp2(7.0), 300 } };
            const std::vector<Patch> street { { 0.18 * std::exp2(12.0), 1000 } };
            AutomaticExposure exposure;
            // The trimmed room: 60 of 80 parts at 5 and 20 at 7.
            const double roomEV100 = Simulate(exposure, settings, room, framesPerSecond, 1.0).Exposure.back();
            passed &= Near(roomEV100, 5.5, 0.03, "the room is reached");

            const double latency = static_cast<double>(kLatencyFrames) / framesPerSecond;
            const auto remaining = [&](double speed, double seconds) { return std::exp(-speed * (seconds - latency)); };
            const Run brighter = Simulate(exposure, settings, street, framesPerSecond, 12.0);
            passed &= Near(brighter.Exposure[framesPerSecond / 2 - 1],
                12.0 + (roomEV100 - 12.0) * remaining(3.0, 0.5), 0.05, "half a second towards brighter");
            passed &= Near(brighter.Exposure.back(), 12.0, 0.02, "the street is reached");
            passed &= Check(brighter.Backwards < 0.02, "going brighter never overshoots");

            const Run darker = Simulate(exposure, settings, room, framesPerSecond, 20.0);
            passed &= Near(darker.Exposure[framesPerSecond - 1],
                5.5 + (12.0 - 5.5) * remaining(1.0, 1.0), 0.05, "one second towards darker");
            passed &= Check(darker.Backwards < 0.02, "going darker never overshoots");
            const auto settled = darker.Exposure.end() - 10 * framesPerSecond;
            const auto [lowest, highest] = std::minmax_element(settled, darker.Exposure.end());
            passed &= Check(*highest - *lowest < 0.02, "a settled exposure does not pump");
        }
        return passed;
    }

    bool TestAutomaticExposureCutsHoldsAndLimits()
    {
        const RendererColorPipelineSettings settings = Automatic(13.0);
        const auto light = [](double ev100) { return SceneExposureMeasurement { Kind::Light, ev100 }; };
        const SceneExposureMeasurement black { Kind::Black, 0.0 };
        const double nan = std::numeric_limits<double>::quiet_NaN();
        bool passed = true;

        AutomaticExposure exposure;
        passed &= Check(exposure.Advance(settings, true, 0.0) == 13.0, "the first frame shows the project's start value");
        exposure.Observe({}, exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 0.01) == 13.0, "an empty scene keeps the start value");
        exposure.Observe(light(4.0), exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 0.001) == 4.0, "the first measurement is taken over at once");

        const u64 before = exposure.GetCut();
        exposure.Advance(settings, true, 0.01);
        exposure.Observe(light(9.0), before);
        passed &= Check(exposure.Advance(settings, false, 5.0) == 4.0, "a frame from before a cut is ignored");
        exposure.Observe(light(12.0), exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 0.001) == 12.0, "a cut does not fade");
        exposure.Observe(light(4.0), exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 0.001) > 11.9, "without a cut the exposure adapts");

        exposure.Observe(light(12.0), exposure.GetCut());
        exposure.Advance(settings, false, 100.0);
        exposure.Observe(black, exposure.GetCut());
        exposure.Observe(light(nan), exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 100.0) == 12.0, "black and invalid frames keep the exposure");
        exposure.Observe(light(16.0), exposure.GetCut());
        exposure.Advance(settings, false, 100.0);
        exposure.Observe(black, exposure.GetCut());
        passed &= Check(exposure.Advance(settings, false, 100.0) == 13.0,
            "a black frame at a high exposure opens until dim light can be stored");
        exposure.Observe(light(2.0), exposure.GetCut());
        passed &= Check(exposure.Hold(settings) == 13.0, "holding does not adapt");

        RendererColorPipelineSettings limited = settings;
        limited.AutomaticMinimumEV100 = 5.0;
        limited.AutomaticMaximumEV100 = 11.0;
        passed &= Check(exposure.Advance(limited, false, 100.0) == 5.0, "the lowest EV100 limits a dark scene");
        limited.ExposureCompensation = 1.5;
        passed &= Check(exposure.Advance(limited, false, 0.0) == 3.5, "compensation brightens at once, past the limit");
        exposure.Observe(light(15.0), exposure.GetCut());
        limited.ExposureCompensation = 0.0;
        passed &= Check(exposure.Advance(limited, false, 100.0) == 11.0, "the highest EV100 limits a bright scene");

        AutomaticExposure other;
        other.Advance(settings, true, 0.0);
        other.Observe(light(1.0), other.GetCut());
        other.Advance(settings, false, 0.0);
        passed &= Check(exposure.Hold(limited) == 11.0 && other.Hold(settings) == 1.0, "outputs do not share state");

        AutomaticExposure hidden;
        hidden.Advance(settings, true, 0.0);
        passed &= Check(hidden.AwaitsFirst() && hidden.Settle(settings) == 13.0, "an unmetered view settles at the start value");
        hidden.Observe(light(2.0), hidden.GetCut());
        passed &= Check(!hidden.AwaitsFirst() && hidden.Settle(settings) == 2.0, "a frame that is not shown yet settles at once");
        hidden.Observe(light(2.5), hidden.GetCut());
        passed &= Check(hidden.Settle(settings) == 2.5, "a second render settles again");
        hidden.Advance(settings, true, 0.01);
        hidden.Observe(black, hidden.GetCut());
        passed &= Check(hidden.AwaitsFirst(), "a black view still waits for its first light");

        const u64 old = exposure.GetCut();
        exposure.Reset();
        exposure.Advance(settings, false, 0.0);
        exposure.Observe(light(3.0), old);
        passed &= Check(exposure.Advance(settings, false, 100.0) == 13.0, "a reset ignores the frames before it");
        return passed;
    }

    bool TestAutomaticExposureSettings()
    {
        const RendererColorPipelineSettings project = NewProjectColorPipelineSettings();
        RendererExposureMode mode {};
        bool passed = Check(project.ExposureMode == RendererExposureMode::Automatic, "new projects expose automatically")
            && Check(RendererColorPipelineSettings {}.ExposureMode == RendererExposureMode::ManualEV100,
                "projects without a mode stay manual")
            && Check(ParseRendererExposureMode(ToString(RendererExposureMode::Automatic), mode)
                && mode == RendererExposureMode::Automatic, "the mode name round trips")
            && Check(IsValidRendererColorPipelineSettings(project), "the defaults are valid");
        const auto rejects = [&](auto edit, const char* message)
        {
            RendererColorPipelineSettings edited = project;
            edit(edited);
            passed &= Check(!IsValidRendererColorPipelineSettings(edited), message);
        };
        using Settings = RendererColorPipelineSettings;
        for (double Settings::* field : { &Settings::ExposureCompensation, &Settings::AutomaticMinimumEV100,
                 &Settings::AutomaticMaximumEV100, &Settings::AdaptationSpeedBrighter, &Settings::AdaptationSpeedDarker })
            for (const double value : { std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity(), -1000.0, 1000.0 })
                rejects([&](Settings& edited) { edited.*field = value; }, "values out of range are rejected");
        rejects([](Settings& edited) { edited.AutomaticMinimumEV100 = 5.0; edited.AutomaticMaximumEV100 = 4.0; },
            "limits the wrong way round are rejected");
        const Settings fixed = ColorPipelineSettingsAtEV100(project, 6.0);
        return passed && Check(EffectiveExposureEV100(fixed) == 6.0
            && ManualExposureScale(fixed) == std::exp2(-6.0f), "a frame renders with the exposure it was given");
    }

    bool TestSceneExposureShadersCompileWithTheirLayout()
    {
        const ShaderSourceFile source = ShaderLibrary::LoadSource(
            "Engine/Shaders/ExposureHistogram.hlsl", "Scene exposure test");
        if (!Check(source.Status == ShaderSourceStatus::Loaded, "the shader source loads"))
            return false;
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        for (const u32 samples : { 1u, 4u })
            for (const char* entryPoint : kSceneExposureEntryPoints)
            {
                const PortableShaderRequest request = MakeSceneExposureShaderRequest(source, entryPoint, samples);
                const PortableShaderPackage package = compiler.Compile(request);
                std::string error;
                const bool valid = PortableShaderContract::ValidatePackage(request, package, error);
                for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                    if (!valid)
                        std::cerr << "    " << diagnostic.Target << ": " << diagnostic.Message << '\n';
                if (!Check(valid, (std::string(entryPoint) + ": " + error).c_str()))
                    return false;
            }
        return true;
    }
}
