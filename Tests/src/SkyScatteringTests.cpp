#include "SkyScatteringTests.h"

#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneSkyAtmosphere.h"
#include "Engine/Scene/Components.h"
#include "Engine/Scene/Scene.h"
#include "TestSupport.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <string>

namespace SpiralTests
{
    using namespace Engine;

    namespace
    {
        bool Check(bool condition, const char* message)
        {
            if (!condition)
                std::cerr << "    " << message << '\n';
            return condition;
        }

        struct ReferenceRadiance
        {
            double SunElevation;
            double ViewElevation;
            double AzimuthFromSun;
            // Zero is the open sky; otherwise the haze in front of a black object there.
            double DistanceMeters;
            // Diffuse illuminance on flat ground instead of a radiance.
            bool Irradiance;
            SkyRgb Rgb;
        };

        // Output of Tests/Reference/SkyPathTracer.cpp, which shares no code with the
        // engine: every scattering order, 20 wavelengths, 60000 paths each. Its noise
        // is below 1 percent. Linear Rec.709 per lux of sunlight above the atmosphere.
        constexpr ReferenceRadiance kReference[] {
            { 5, 0, 0, 0, true, {{ 0.029903f, 0.033716f, 0.040465f }} },
            { 5, 0, 45, 0, false, {{ 0.019805f, 0.013954f, 0.0085355f }} },
            { 5, 0, 90, 0, false, {{ 0.0061373f, 0.006259f, 0.0064439f }} },
            { 5, 0, 135, 0, false, {{ 0.0059038f, 0.0064817f, 0.0068293f }} },
            { 5, 0, 180, 0, false, {{ 0.0066507f, 0.0072089f, 0.0072168f }} },
            { 5, 2, 90, 0, false, {{ 0.0081983f, 0.0080813f, 0.0078857f }} },
            { 5, 5, 60, 0, false, {{ 0.018566f, 0.016323f, 0.012136f }} },
            { 5, 10, 90, 0, false, {{ 0.010208f, 0.012607f, 0.013558f }} },
            { 5, 20, 120, 0, false, {{ 0.0073338f, 0.011059f, 0.015275f }} },
            { 5, 30, 180, 0, false, {{ 0.0070204f, 0.01098f, 0.016273f }} },
            { 5, 50, 45, 0, false, {{ 0.0052507f, 0.0074452f, 0.011172f }} },
            { 5, 90, 0, 0, false, {{ 0.0025609f, 0.0042468f, 0.0075175f }} },
            { 10, 0, 0, 0, true, {{ 0.058094f, 0.066889f, 0.079038f }} },
            { 10, 0, 45, 0, false, {{ 0.045782f, 0.037353f, 0.024519f }} },
            { 10, 0, 90, 0, false, {{ 0.012211f, 0.013186f, 0.013467f }} },
            { 10, 0, 135, 0, false, {{ 0.011532f, 0.01321f, 0.013901f }} },
            { 10, 0, 180, 0, false, {{ 0.013096f, 0.014883f, 0.015303f }} },
            { 10, 2, 90, 0, false, {{ 0.015268f, 0.016509f, 0.016606f }} },
            { 10, 5, 60, 0, false, {{ 0.032609f, 0.032557f, 0.027711f }} },
            { 10, 10, 90, 0, false, {{ 0.015618f, 0.02115f, 0.025673f }} },
            { 10, 20, 120, 0, false, {{ 0.010393f, 0.017022f, 0.025981f }} },
            { 10, 30, 180, 0, false, {{ 0.0093506f, 0.016075f, 0.026393f }} },
            { 10, 50, 45, 0, false, {{ 0.0091171f, 0.013064f, 0.02014f }} },
            { 10, 90, 0, 0, false, {{ 0.0039051f, 0.0066144f, 0.012438f }} },
            { 10, 0, 90, 1000, false, {{ 0.001616f, 0.0022678f, 0.0029825f }} },
            { 10, 0, 90, 5000, false, {{ 0.006137f, 0.0078524f, 0.0097124f }} },
            { 10, 0, 90, 20000, false, {{ 0.01156f, 0.012853f, 0.013375f }} },
            { 20, 0, 0, 0, true, {{ 0.094994f, 0.11757f, 0.14628f }} },
            { 20, 0, 45, 0, false, {{ 0.066614f, 0.06326f, 0.053717f }} },
            { 20, 0, 90, 0, false, {{ 0.020042f, 0.022892f, 0.026074f }} },
            { 20, 0, 135, 0, false, {{ 0.018126f, 0.022274f, 0.026415f }} },
            { 20, 0, 180, 0, false, {{ 0.020488f, 0.024698f, 0.028805f }} },
            { 20, 2, 90, 0, false, {{ 0.022936f, 0.026622f, 0.030583f }} },
            { 20, 5, 60, 0, false, {{ 0.043611f, 0.049439f, 0.0509f }} },
            { 20, 10, 90, 0, false, {{ 0.02056f, 0.03f, 0.040917f }} },
            { 20, 20, 120, 0, false, {{ 0.012772f, 0.021753f, 0.037622f }} },
            { 20, 30, 180, 0, false, {{ 0.010553f, 0.019108f, 0.035804f }} },
            { 20, 50, 45, 0, false, {{ 0.015265f, 0.021615f, 0.034464f }} },
            { 20, 90, 0, 0, false, {{ 0.0056615f, 0.009642f, 0.019141f }} },
            { 30, 0, 0, 0, true, {{ 0.11638f, 0.14798f, 0.19104f }} },
            { 30, 0, 45, 0, false, {{ 0.064989f, 0.065897f, 0.063404f }} },
            { 30, 0, 90, 0, false, {{ 0.024185f, 0.028112f, 0.033371f }} },
            { 30, 0, 135, 0, false, {{ 0.022043f, 0.026708f, 0.033409f }} },
            { 30, 0, 180, 0, false, {{ 0.023851f, 0.029164f, 0.036156f }} },
            { 30, 2, 90, 0, false, {{ 0.026356f, 0.031743f, 0.038615f }} },
            { 30, 5, 60, 0, false, {{ 0.04548f, 0.054041f, 0.061473f }} },
            { 30, 10, 90, 0, false, {{ 0.022906f, 0.03345f, 0.04876f }} },
            { 30, 20, 120, 0, false, {{ 0.013711f, 0.023429f, 0.042464f }} },
            { 30, 30, 180, 0, false, {{ 0.010543f, 0.019309f, 0.038216f }} },
            { 30, 50, 45, 0, false, {{ 0.023106f, 0.032212f, 0.049136f }} },
            { 30, 90, 0, 0, false, {{ 0.0078014f, 0.012803f, 0.024317f }} },
            { 45, 0, 0, 0, true, {{ 0.13417f, 0.1713f, 0.23143f }} },
            { 45, 0, 45, 0, false, {{ 0.0529f, 0.057531f, 0.062425f }} },
            { 45, 0, 90, 0, false, {{ 0.028524f, 0.033361f, 0.040806f }} },
            { 45, 0, 135, 0, false, {{ 0.025964f, 0.031021f, 0.039289f }} },
            { 45, 0, 180, 0, false, {{ 0.02701f, 0.032514f, 0.041133f }} },
            { 45, 2, 90, 0, false, {{ 0.030491f, 0.036376f, 0.045533f }} },
            { 45, 5, 60, 0, false, {{ 0.043327f, 0.053319f, 0.065023f }} },
            { 45, 10, 90, 0, false, {{ 0.025034f, 0.03697f, 0.055263f }} },
            { 45, 20, 120, 0, false, {{ 0.014185f, 0.024691f, 0.045954f }} },
            { 45, 30, 180, 0, false, {{ 0.010305f, 0.018599f, 0.038271f }} },
            { 45, 50, 45, 0, false, {{ 0.042304f, 0.054752f, 0.077361f }} },
            { 45, 90, 0, 0, false, {{ 0.014196f, 0.020673f, 0.035682f }} },
            { 45, 0, 90, 1000, false, {{ 0.0038524f, 0.0055876f, 0.0090724f }} },
            { 45, 0, 90, 5000, false, {{ 0.014577f, 0.019852f, 0.029219f }} },
            { 45, 0, 90, 20000, false, {{ 0.027055f, 0.032492f, 0.039997f }} },
            { 60, 0, 0, 0, true, {{ 0.1438f, 0.18282f, 0.2562f }} },
            { 60, 0, 45, 0, false, {{ 0.043609f, 0.048747f, 0.05673f }} },
            { 60, 0, 90, 0, false, {{ 0.031516f, 0.036532f, 0.044982f }} },
            { 60, 0, 135, 0, false, {{ 0.028877f, 0.034053f, 0.042787f }} },
            { 60, 0, 180, 0, false, {{ 0.029136f, 0.034329f, 0.043329f }} },
            { 60, 2, 90, 0, false, {{ 0.032932f, 0.039113f, 0.049551f }} },
            { 60, 5, 60, 0, false, {{ 0.03985f, 0.050056f, 0.063434f }} },
            { 60, 10, 90, 0, false, {{ 0.026415f, 0.038898f, 0.058768f }} },
            { 60, 20, 120, 0, false, {{ 0.015713f, 0.026164f, 0.048839f }} },
            { 60, 30, 180, 0, false, {{ 0.010634f, 0.019159f, 0.039113f }} },
            { 60, 50, 45, 0, false, {{ 0.055422f, 0.070759f, 0.096256f }} },
            { 60, 90, 0, 0, false, {{ 0.034319f, 0.044525f, 0.064494f }} },
            { 75, 0, 0, 0, true, {{ 0.14635f, 0.19109f, 0.26666f }} },
            { 75, 0, 45, 0, false, {{ 0.037985f, 0.042998f, 0.051372f }} },
            { 75, 0, 90, 0, false, {{ 0.03355f, 0.038482f, 0.047301f }} },
            { 75, 0, 135, 0, false, {{ 0.031384f, 0.036163f, 0.045182f }} },
            { 75, 0, 180, 0, false, {{ 0.031019f, 0.036073f, 0.04511f }} },
            { 75, 2, 90, 0, false, {{ 0.034531f, 0.040834f, 0.051895f }} },
            { 75, 5, 60, 0, false, {{ 0.036816f, 0.046502f, 0.06053f }} },
            { 75, 10, 90, 0, false, {{ 0.02777f, 0.040168f, 0.060602f }} },
            { 75, 20, 120, 0, false, {{ 0.017267f, 0.028447f, 0.052167f }} },
            { 75, 30, 180, 0, false, {{ 0.012599f, 0.021577f, 0.042709f }} },
            { 75, 50, 45, 0, false, {{ 0.041857f, 0.055246f, 0.080216f }} },
            { 75, 90, 0, 0, false, {{ 0.13798f, 0.16169f, 0.19777f }} },
        };

        double Luminance(const SkyRgb& rgb)
        {
            return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
        }

        double Degrees(double value)
        {
            return value * std::numbers::pi / 180.0;
        }

        SkyRgb Model(const ReferenceRadiance& row, const SkyAir& air = {})
        {
            const double sun = std::sin(Degrees(row.SunElevation));
            const SkyScatteringTable table = ComputeSkyScatteringTable(2.0, sun, air);
            const auto evaluate = [&](double height, double azimuth)
            {
                return EvaluateSkyScattering(table, sun, height,
                    height * sun + std::sqrt((1.0 - height * height) * (1.0 - sun * sun)) * std::cos(azimuth));
            };
            if (!row.Irradiance)
            {
                SkyRgb rgb = evaluate(std::sin(Degrees(row.ViewElevation)), Degrees(row.AzimuthFromSun));
                const SkyExtinction extinction = GetSkyExtinction(air);
                for (size_t c = 0; row.DistanceMeters > 0.0 && c < 3; ++c)
                    rgb[c] *= static_cast<float>(1.0 - std::exp(-row.DistanceMeters
                        * (extinction.Rayleigh[c] + extinction.Mie[c])));
                return rgb;
            }
            SkyRgb sum {};
            constexpr int heights = 64;
            constexpr int azimuths = 128;
            for (int i = 0; i < heights; ++i)
                for (int j = 0; j < azimuths; ++j)
                {
                    const double height = (i + 0.5) / heights;
                    const SkyRgb rgb = evaluate(height, 2.0 * std::numbers::pi * (j + 0.5) / azimuths);
                    for (size_t c = 0; c < 3; ++c)
                        sum[c] += static_cast<float>(rgb[c] * height * 2.0 * std::numbers::pi / (heights * azimuths));
                }
            return sum;
        }
    }

    bool TestSkyScatteringMatchesThePathTracedReference()
    {
        bool passed = true;
        double worstLuminance = 0.0;
        double worstColour = 0.0;
        double worstHorizonColour = 0.0;
        for (const ReferenceRadiance& row : kReference)
        {
            const SkyRgb model = Model(row);
            const double luminance = Luminance(model) / Luminance(row.Rgb) - 1.0;
            const double modelSum = static_cast<double>(model[0]) + model[1] + model[2];
            const double referenceSum = static_cast<double>(row.Rgb[0]) + row.Rgb[1] + row.Rgb[2];
            double colour = 0.0;
            for (size_t c = 0; c < 3; ++c)
                colour = std::max(colour, std::abs(model[c] / modelSum - row.Rgb[c] / referenceSum));
            // The higher orders are isotropic in the model, which loses part of the
            // glow beside the sun, and a sun at 5 degrees is its hardest case. The
            // limits state the model's measured accuracy, not a target.
            const bool glow = !row.Irradiance && row.AzimuthFromSun < 90.0 && row.ViewElevation < 90.0;
            const double luminanceLimit = glow ? 0.35 : row.SunElevation < 10.0 ? 0.26 : 0.16;
            const double colourLimit = row.SunElevation < 10.0 ? 0.06 : 0.035;
            if (!glow && row.SunElevation >= 10.0)
            {
                worstLuminance = std::max(worstLuminance, std::abs(luminance));
                worstColour = std::max(worstColour, colour);
                if (row.ViewElevation == 0.0 && !row.Irradiance)
                    worstHorizonColour = std::max(worstHorizonColour, colour);
            }
            if (std::abs(luminance) > luminanceLimit || colour > colourLimit)
            {
                std::cout << "SkyScatteringReference sun=" << row.SunElevation << " view=" << row.ViewElevation
                    << " azimuth=" << row.AzimuthFromSun << " distance=" << row.DistanceMeters
                    << " irradiance=" << row.Irradiance << " luminanceError=" << luminance << " colourError=" << colour << '\n';
                passed = false;
            }
        }
        std::cout << "SkyScatteringReference rows=" << std::size(kReference) << " awayFromSun>=10deg worstLuminance="
            << worstLuminance << " worstColourShare=" << worstColour << " worstHorizonColourShare=" << worstHorizonColour << '\n';
        return Check(passed, "the sky, its horizon, its illuminance and the haze must match the path-traced reference");
    }

    bool TestSkySunTransmittanceMatchesTheReference()
    {
        // Direct sunlight at sea level from the same reference: Beer-Lambert over 20
        // wavelengths, weighted by the solar spectrum and the CIE observer.
        constexpr double reference[][2] { { 10.0, 0.15738 }, { 20.0, 0.38156 }, { 30.0, 0.51534 },
            { 45.0, 0.62479 }, { 60.0, 0.68075 }, { 75.0, 0.70823 } };
        bool passed = true;
        for (const auto& [elevation, expected] : reference)
            passed = passed && std::abs(ComputeSunLuminousTransmittance(std::sin(Degrees(elevation))) / expected - 1.0) < 0.015;
        return Check(passed, "the share of sunlight that reaches the ground must match the spectral reference");
    }

    bool TestSkyIlluminanceFollowsTheSunFromNoonToTheHorizon()
    {
        SceneRenderSnapshot snapshot;
        SceneRenderView view;
        view.Camera = BuildCameraView({}, {}, {}, 16.0f / 9.0f, {});
        snapshot.Views.push_back(view);
        SceneRenderLight sun;
        sun.SourceEntity = 41;
        sun.Type = LightType::Directional;
        sun.PhotometricUnit = LightPhotometricUnit::Lux;
        sun.PhotometricValue = 30000.0;
        snapshot.Lights = { sun };
        std::string error;
        const auto prepare = [&](float elevation, SceneSkyAtmosphereFrame& frame)
        {
            snapshot.Lights[0].Transform.RotationDegrees = { elevation, 30.0f, 0.0f };
            return TryPrepareSceneSkyAtmosphere(snapshot, 0, frame, error);
        };

        bool steady = true;
        float previous = 0.0f;
        for (float elevation = 90.0f; elevation > 0.01f; elevation -= 0.25f)
        {
            SceneSkyAtmosphereFrame frame;
            if (!prepare(elevation, frame) || !frame.Enabled || !IsValidSceneSkyAtmosphereFrame(frame))
                return Check(false, "every sun above the horizon must light a valid sky");
            const float illuminance = frame.UpperDiffuseIrradiance.Y;
            // 30000 lux at the ground needs at most 30000 / 0.15 above the atmosphere.
            steady = steady && illuminance > 0.0f && frame.SunIlluminanceAboveAtmosphere <= 200001.0f
                && (previous == 0.0f || std::abs(illuminance / previous - 1.0f) < 0.12f || elevation < 1.0f);
            previous = illuminance;
        }

        // The sun's colour describes its light at the ground; it never tints the sky.
        SceneSkyAtmosphereFrame white;
        SceneSkyAtmosphereFrame red;
        SceneSkyAtmosphereFrame high;
        bool colour = prepare(30.0f, white);
        snapshot.Lights[0].Color = { 1.0f, 0.2f, 0.1f };
        colour = colour && prepare(30.0f, red) && red.UpperDiffuseIrradiance.Z == white.UpperDiffuseIrradiance.Z
            && red.SunRadiance.X > white.SunRadiance.X;
        snapshot.Lights[0].Color = { 1.0f, 1.0f, 1.0f };

        // Two kilometres up most of the aerosol is below the camera.
        snapshot.Views[0].Camera = BuildCameraView({ 0.0, 2000.0, 0.0 }, {}, {}, 16.0f / 9.0f, {});
        const bool altitude = prepare(30.0f, high) && high.CameraAltitudeMeters == 2000.0f
            && high.UpperDiffuseIrradiance.X < white.UpperDiffuseIrradiance.X * 0.8f;

        SceneSkyAtmosphereFrame dark;
        snapshot.Lights[0].PhotometricValue = 0.0;
        bool disabled = prepare(30.0f, dark) && !dark.Enabled;
        snapshot.Lights[0].PhotometricValue = 30000.0;
        snapshot.Lights[0].Color = { 0.0f, 0.0f, 0.0f };
        disabled = disabled && prepare(30.0f, dark) && !dark.Enabled;
        snapshot.Lights[0].Color = { 1.0f, 1.0f, 1.0f };
        disabled = disabled && prepare(0.0f, dark) && !dark.Enabled && prepare(-5.0f, dark) && !dark.Enabled;
        snapshot.Lights.clear();
        disabled = disabled && TryPrepareSceneSkyAtmosphere(snapshot, 0, dark, error) && !dark.Enabled;

        return Check(steady, "the sky must change smoothly and stay bounded from noon to the horizon")
            && Check(colour, "the authored sun colour must reach the solar disk but not the sky")
            && Check(altitude, "a higher camera must see a clearer sky")
            && Check(disabled, "no sun, a black sun, zero lux and a sun at or below the horizon must disable the sky");
    }

    bool TestSkySettings()
    {
        // The same path tracer with other air and ground:
        // SkyPathTracer 12000 1.5 0.1, 12000 6 0.1 and 12000 3 0.6.
        struct AirReference
        {
            float Turbidity;
            float Albedo;
            ReferenceRadiance Row;
        };
        constexpr AirReference reference[] {
            { 1.5f, 0.1f, { 45, 0, 0, 0, true, {{ 0.056144f, 0.08812f, 0.1524f }} } },
            { 1.5f, 0.1f, { 45, 0, 90, 0, false, {{ 0.034375f, 0.042214f, 0.053008f }} } },
            { 1.5f, 0.1f, { 45, 0, 180, 0, false, {{ 0.038984f, 0.048755f, 0.061273f }} } },
            { 1.5f, 0.1f, { 45, 10, 90, 0, false, {{ 0.020927f, 0.03619f, 0.063269f }} } },
            { 1.5f, 0.1f, { 45, 20, 120, 0, false, {{ 0.011758f, 0.022612f, 0.046453f }} } },
            { 1.5f, 0.1f, { 45, 90, 0, 0, false, {{ 0.0077437f, 0.01328f, 0.027616f }} } },
            { 6.0f, 0.1f, { 45, 0, 0, 0, true, {{ 0.241f, 0.27505f, 0.32379f }} } },
            { 6.0f, 0.1f, { 45, 0, 90, 0, false, {{ 0.029183f, 0.032231f, 0.035491f }} } },
            { 6.0f, 0.1f, { 45, 0, 180, 0, false, {{ 0.023889f, 0.027246f, 0.031568f }} } },
            { 6.0f, 0.1f, { 45, 10, 90, 0, false, {{ 0.030453f, 0.038759f, 0.049114f }} } },
            { 6.0f, 0.1f, { 45, 20, 120, 0, false, {{ 0.018852f, 0.027896f, 0.043824f }} } },
            { 6.0f, 0.1f, { 45, 90, 0, 0, false, {{ 0.02632f, 0.033926f, 0.050055f }} } },
            { 3.0f, 0.6f, { 45, 0, 0, 0, true, {{ 0.1519f, 0.20864f, 0.29302f }} } },
            { 3.0f, 0.6f, { 45, 0, 90, 0, false, {{ 0.086462f, 0.093768f, 0.10434f }} } },
            { 3.0f, 0.6f, { 45, 0, 180, 0, false, {{ 0.085283f, 0.092323f, 0.10561f }} } },
            { 3.0f, 0.6f, { 45, 10, 90, 0, false, {{ 0.049546f, 0.068599f, 0.09726f }} } },
            { 3.0f, 0.6f, { 45, 20, 120, 0, false, {{ 0.025712f, 0.042873f, 0.073874f }} } },
            { 3.0f, 0.6f, { 45, 90, 0, 0, false, {{ 0.017106f, 0.02618f, 0.047039f }} } },
        };
        bool air = true;
        for (const AirReference& entry : reference)
        {
            const SkyRgb model = Model(entry.Row, { entry.Turbidity, { entry.Albedo, entry.Albedo, entry.Albedo } });
            const double error = Luminance(model) / Luminance(entry.Row.Rgb) - 1.0;
            // Measured accuracy: thick air loses up to a fifth near the zenith and pure
            // air gains as much at the horizon.
            if (std::abs(error) > 0.21)
            {
                std::cout << "SkySettings turbidity=" << entry.Turbidity << " albedo=" << entry.Albedo << " view="
                    << entry.Row.ViewElevation << " azimuth=" << entry.Row.AzimuthFromSun << " luminanceError=" << error << '\n';
                air = false;
            }
        }

        SceneRenderSnapshot snapshot;
        SceneRenderView view;
        view.Camera = BuildCameraView({}, {}, {}, 16.0f / 9.0f, {});
        snapshot.Views.push_back(view);
        SceneRenderLight sun;
        sun.SourceEntity = 41;
        sun.Type = LightType::Directional;
        sun.PhotometricUnit = LightPhotometricUnit::Lux;
        sun.PhotometricValue = 50000.0;
        sun.Transform.RotationDegrees = { 45.0f, 0.0f, 0.0f };
        snapshot.Lights = { sun };
        std::string error;
        const auto build = [&](const SceneEnvironmentComponent& settings, SceneSkyAtmosphereFrame& frame, SceneSkyAtmosphereGpuConstants& gpu)
        {
            snapshot.Environment = settings;
            return TryPrepareSceneSkyAtmosphere(snapshot, 0, frame, error)
                && TryBuildSceneSkyAtmosphereGpuConstants(frame, 1.0f, gpu, error);
        };
        SceneSkyAtmosphereFrame plain;
        SceneSkyAtmosphereFrame changed;
        SceneSkyAtmosphereGpuConstants plainGpu;
        SceneSkyAtmosphereGpuConstants gpu;
        SceneEnvironmentComponent settings;
        bool applied = build(settings, plain, plainGpu);
        settings.GroundColor = { 0.4f, 0.2f, 0.0f };
        settings.SunAngularRadiusDegrees = 0.532f;
        settings.HazeStrength = 2.0f;
        applied = applied && build(settings, changed, gpu)
            && changed.LowerDiffuseIrradiance.X > plain.LowerDiffuseIrradiance.X * 3.9f
            && changed.LowerDiffuseIrradiance.Z == 0.0f
            // Twice the radius is four times the solid angle for the same lux.
            && std::abs(changed.SunRadiance.X * 4.0f / plain.SunRadiance.X - 1.0f) < 0.001f
            && gpu.MieExtinction[1] == plainGpu.MieExtinction[1] * 2.0f
            && gpu.RayleighExtinction[2] == plainGpu.RayleighExtinction[2] * 2.0f;
        settings.HazeEnabled = false;
        applied = applied && build(settings, changed, gpu) && gpu.MieExtinction[1] == 0.0f && gpu.RayleighExtinction[2] == 0.0f;

        std::cout << "SkySettings last atmosphere solve ms=" << GetLastSkySolveMilliseconds() << '\n';

        SceneEnvironmentComponent off;
        off.SkyEnabled = false;
        applied = applied && build(off, changed, gpu) && !changed.Enabled
            && changed.UpperDiffuseIrradiance.X == 0.0f && changed.LowerDiffuseIrradiance.X == 0.0f;

        Scene scene;
        const Entity owner = scene.CreateEntity("Environment");
        SceneEnvironmentComponent kept;
        kept.GroundColor = { 0.4f, 0.3f, 0.2f };
        bool guarded = scene.AddEnvironmentComponent(owner, kept) != nullptr;
        for (int field = 0; field < 5; ++field)
        {
            SceneEnvironmentComponent bad = kept;
            float* values[] { &bad.Turbidity, &bad.GroundColor.X, &bad.GroundColor.Z, &bad.SunAngularRadiusDegrees, &bad.HazeStrength };
            for (const float value : { -1.0f, 21.0f, std::numeric_limits<float>::quiet_NaN() })
            {
                *values[field] = value;
                snapshot.Environment = bad;
                guarded = guarded && !scene.AddEnvironmentComponent(owner, bad)
                    && !TryPrepareSceneSkyAtmosphere(snapshot, 0, changed, error);
            }
        }
        guarded = guarded && scene.TryGetEntity(owner)->Environment->GroundColor.X == 0.4f
            && scene.TryGetEntity(owner)->Environment->Turbidity == 3.0f;

        return Check(air, "other air and ground must still match the path-traced reference")
            && Check(applied, "ground colour, sun size, haze and sky off must reach the prepared frame")
            && Check(guarded, "out-of-range environment values must be rejected and the current ones kept");
    }

    bool TestSceneEnvironment()
    {
        Scene bare("Bare");
        const bool defaults = !bare.GetEnvironmentEntity()
            && bare.ExtractRenderSnapshot(1, {}).Environment.SkyEnabled
            && bare.ExtractRenderSnapshot(1, {}).Environment.Turbidity == 3.0f;

        Scene scene("Sky");
        const Entity first = scene.CreateEntity("First");
        const Entity second = scene.CreateEntity("Second");
        SceneEnvironmentComponent mine { false, 7.5f, { 0.25f, 0.5f, 0.75f }, 1.5f, false, 12.5f };
        bool isolated = scene.AddEnvironmentComponent(second, {}) && scene.AddEnvironmentComponent(first, mine);
        const SceneRenderSnapshot before = scene.ExtractRenderSnapshot(1, {});
        // The earlier entity wins, and another scene is untouched.
        isolated = isolated && scene.GetEnvironmentEntity() == first && before.Environment.Turbidity == 7.5f
            && bare.ExtractRenderSnapshot(2, {}).Environment.Turbidity == 3.0f;
        SceneEnvironmentComponent edited = mine;
        edited.Turbidity = 2.0f;
        isolated = isolated && scene.AddEnvironmentComponent(first, edited) && before.Environment.Turbidity == 7.5f
            && scene.ExtractRenderSnapshot(3, {}).Environment.Turbidity == 2.0f;
        const Entity clone = scene.CloneEntity(first, "Clone");
        isolated = isolated && scene.TryGetEntity(clone)->Environment->GroundColor.Z == 0.75f;

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "spiral-scene-environment.scene";
        Scene loaded;
        bool roundTrip = scene.SaveToFile(path) && Scene::LoadFromFile(path, loaded);
        if (roundTrip)
        {
            const SceneEnvironmentComponent value = loaded.ExtractRenderSnapshot(4, {}).Environment;
            roundTrip = !value.SkyEnabled && !value.HazeEnabled && value.Turbidity == 2.0f
                && value.GroundColor.X == 0.25f && value.GroundColor.Y == 0.5f && value.GroundColor.Z == 0.75f
                && value.SunAngularRadiusDegrees == 1.5f && value.HazeStrength == 12.5f;
        }

        const auto loadText = [&path](const std::string& header, const std::string& records, Scene& out)
        {
            std::ofstream(path, std::ios::binary | std::ios::trunc) << header
                << "[WorldGrid]\nVersion 1\nSectorExtent 8192\nOriginHysteresis 128\nOriginMode SectorSnapped\n"
                   "[Entities]\nNextEntityId 3\nMainCameraEntity 0\nEntity 2 \"E\"\n" << records;
            return Scene::LoadFromFile(path, out);
        };
        Scene old;
        const bool oldUnchanged = loadText("SpiralScene 5\n", "", old) && !old.GetEnvironmentEntity();
        Scene untouched("Untouched");
        bool rejected = loadText("SpiralScene 7\n", "Environment 2 true 3 0.1 0.1 0.1 0.266 true 1\n", loaded);
        for (const char* record : { "Environment 2 true 11 0.1 0.1 0.1 0.266 true 1\n",
                 "Environment 2 maybe 3 0.1 0.1 0.1 0.266 true 1\n", "Environment 2 true 3 0.1 0.1\n",
                 "Environment 9 true 3 0.1 0.1 0.1 0.266 true 1\n",
                 "Environment 2 true 3 0.1 0.1 0.1 0.266 true 1\nEnvironment 2 true 3 0.1 0.1 0.1 0.266 true 1\n" })
            rejected = rejected && !loadText("SpiralScene 7\n", record, untouched);
        rejected = rejected && !loadText("SpiralScene 5\n", "Environment 2 true 3 0.1 0.1 0.1 0.266 true 1\n", untouched)
            && untouched.GetName() == "Untouched";
        std::filesystem::remove(path);

        return Check(defaults, "a scene without an environment must show the default clear day")
            && Check(isolated, "the first environment in scene order must reach its own snapshot only")
            && Check(roundTrip, "every environment value must survive save and load")
            && Check(oldUnchanged, "an older scene must open without an environment")
            && Check(rejected, "invalid environment records must fail the load and leave the target scene unchanged");
    }
}
