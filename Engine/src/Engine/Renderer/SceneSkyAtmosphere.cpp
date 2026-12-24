#include "Engine/Renderer/SceneSkyAtmosphere.h"

#include "Engine/Renderer/Renderer.h"
#include "Engine/Scene/Components.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <numbers>

namespace Engine
{
    namespace
    {
        constexpr size_t kSkyIrradianceSampleCount = 512;
        std::mutex s_SkySettingsMutex;
        SceneSkySettings s_SkySettings;

        SkyAir AirOf(const SceneSkySettings& settings)
        {
            return { settings.Turbidity,
                { settings.GroundColor.X, settings.GroundColor.Y, settings.GroundColor.Z } };
        }

        bool Finite(const Math::Vec3& value)
        {
            return std::isfinite(value.X) && std::isfinite(value.Y)
                && std::isfinite(value.Z);
        }

        bool NonnegativeFinite(const Math::Vec3& value)
        {
            return Finite(value) && value.X >= 0.0f && value.Y >= 0.0f
                && value.Z >= 0.0f;
        }

        double Dot(const Math::Vec3& left, const Math::Vec3& right)
        {
            return static_cast<double>(left.X) * right.X
                + static_cast<double>(left.Y) * right.Y
                + static_cast<double>(left.Z) * right.Z;
        }

        bool Normalize(const Math::Vec3& value, Math::Vec3& out)
        {
            if (!Finite(value))
                return false;
            const double lengthSquared = Dot(value, value);
            if (!std::isfinite(lengthSquared) || !(lengthSquared > 0.0))
                return false;
            const double reciprocalLength = 1.0 / std::sqrt(lengthSquared);
            out = {
                static_cast<float>(value.X * reciprocalLength),
                static_cast<float>(value.Y * reciprocalLength),
                static_cast<float>(value.Z * reciprocalLength)
            };
            return Finite(out);
        }

        Math::Vec3 TransformDirection(const Math::Vec3& direction,
            const Math::Mat4& matrix)
        {
            return {
                direction.X * matrix.Values[0] + direction.Y * matrix.Values[4]
                    + direction.Z * matrix.Values[8],
                direction.X * matrix.Values[1] + direction.Y * matrix.Values[5]
                    + direction.Z * matrix.Values[9],
                direction.X * matrix.Values[2] + direction.Y * matrix.Values[6]
                    + direction.Z * matrix.Values[10]
            };
        }

        Math::Vec3 LightEmissionDirection(const Math::Vec3& rotationDegrees)
        {
            const float yaw = Math::DegreesToRadians(rotationDegrees.Y);
            const float pitch = Math::DegreesToRadians(rotationDegrees.X);
            return {
                std::sin(yaw) * std::cos(pitch),
                -std::sin(pitch),
                std::cos(yaw) * std::cos(pitch)
            };
        }

        // Diffuse irradiance on flat ground, per lux above the atmosphere.
        SkyRgb IntegrateSkyIrradiance(const SkyScatteringTable& table, double sunHeight)
        {
            // Equal-solid-angle Fibonacci samples keep the integral stable and deterministic.
            constexpr double goldenAngle = std::numbers::pi
                * (3.0 - 2.2360679774997896964);
            const double sunAcross = std::sqrt(std::max(0.0, 1.0 - sunHeight * sunHeight));
            std::array<double, 3> sum {};
            for (size_t index = 0; index < kSkyIrradianceSampleCount; ++index)
            {
                const double y = (static_cast<double>(index) + 0.5)
                    / static_cast<double>(kSkyIrradianceSampleCount);
                const double toSun = y * sunHeight + std::sqrt(1.0 - y * y) * sunAcross
                    * std::cos(goldenAngle * static_cast<double>(index));
                const SkyRgb radiance = EvaluateSkyScattering(table, sunHeight, y, toSun);
                for (size_t c = 0; c < 3; ++c)
                    sum[c] += radiance[c] * y;
            }
            constexpr double solidAngle = 2.0 * std::numbers::pi
                / static_cast<double>(kSkyIrradianceSampleCount);
            return { static_cast<float>(sum[0] * solidAngle),
                static_cast<float>(sum[1] * solidAngle),
                static_cast<float>(sum[2] * solidAngle) };
        }

        struct SkySolution
        {
            double AltitudeMeters = -1.0;
            double SunHeight = -1.0;
            SkyAir Air;
            SkyScatteringTable Scattering;
            SkyRgb Irradiance {};
            double SunTransmittance = 0.0;
        };

        // The sky changes only when the sun moves, the camera climbs a metre or the air is edited.
        const SkySolution& SolveSky(double altitudeMeters, double sunHeight, const SkyAir& air)
        {
            thread_local SkySolution solution;
            if (solution.AltitudeMeters != altitudeMeters || solution.SunHeight != sunHeight
                || solution.Air != air)
            {
                solution.Scattering = ComputeSkyScatteringTable(altitudeMeters, sunHeight, air);
                solution.Irradiance = IntegrateSkyIrradiance(solution.Scattering, sunHeight);
                solution.SunTransmittance = ComputeSunLuminousTransmittance(sunHeight, air);
                solution.AltitudeMeters = altitudeMeters;
                solution.SunHeight = sunHeight;
                solution.Air = air;
            }
            return solution;
        }

        bool ValidProjection(const CameraView& view, float& outTanHalfFov,
            float& outAspect)
        {
            const float xScale = view.Projection.Values[0];
            const float yScale = view.Projection.Values[5];
            if (!std::isfinite(xScale) || !std::isfinite(yScale)
                || !(xScale > 0.0f) || !(yScale > 0.0f))
                return false;
            outTanHalfFov = 1.0f / yScale;
            outAspect = yScale / xScale;
            return std::isfinite(outTanHalfFov) && outTanHalfFov > 0.0f
                && std::isfinite(outAspect) && outAspect > 0.0f;
        }
    }

    bool Renderer::SetSceneSkySettings(const SceneSkySettings& settings)
    {
        if (!IsValidSceneSkySettings(settings))
            return false;
        const std::scoped_lock lock(s_SkySettingsMutex);
        s_SkySettings = settings;
        return true;
    }

    SceneSkySettings Renderer::GetSceneSkySettings()
    {
        const std::scoped_lock lock(s_SkySettingsMutex);
        return s_SkySettings;
    }

    bool TryPrepareSceneSkyAtmosphere(const SceneRenderSnapshot& snapshot,
        size_t viewIndex, SceneSkyAtmosphereFrame& outFrame,
        std::string& outError, const SceneSkySettings& settings)
    {
        const auto fail = [&outError](const char* message)
        {
            outError = message;
            return false;
        };
        if (!IsValidSceneSkySettings(settings))
            return fail("sky atmosphere settings are out of range");
        if (viewIndex >= snapshot.Views.size()
            || !snapshot.Views[viewIndex].Camera.Valid)
            return fail("sky atmosphere requires a valid snapshot view");

        const CameraView& view = snapshot.Views[viewIndex].Camera;
        SceneSkyAtmosphereFrame candidate;
        candidate.Settings = settings;
        candidate.SunAngularRadiusRadians = Math::DegreesToRadians(settings.SunAngularRadiusDegrees);
        size_t lightIndex = 0;
        for (; lightIndex < snapshot.Lights.size(); ++lightIndex)
            if (snapshot.Lights[lightIndex].Type == LightType::Directional)
                break;
        if (lightIndex == snapshot.Lights.size())
        {
            outError.clear();
            outFrame = candidate;
            return true;
        }

        const SceneRenderLight& sun = snapshot.Lights[lightIndex];
        if (sun.SourceEntity == kInvalidEntityId
            || sun.PhotometricUnit != LightPhotometricUnit::Lux
            || !IsValidLightPhotometricValue(sun.Type, sun.PhotometricUnit,
                sun.PhotometricValue)
            || !NonnegativeFinite(sun.Color)
            || !Finite(sun.Transform.RotationDegrees))
            return fail("sky atmosphere found an invalid first directional light");

        Math::Vec3 emission;
        if (!Normalize(LightEmissionDirection(sun.Transform.RotationDegrees), emission))
            return fail("sky atmosphere could not normalize its sun direction");
        const Math::Vec3 surfaceToSunWorld { -emission.X, -emission.Y, -emission.Z };
        const double sunHeight = surfaceToSunWorld.Y;
        if (!(sunHeight > 0.0) || !(sun.PhotometricValue > 0.0))
        {
            outError.clear();
            outFrame = candidate;
            return true;
        }

        Math::Vec3 surfaceToSunView;
        if (!Normalize(TransformDirection(surfaceToSunWorld, view.View),
            surfaceToSunView))
            return fail("sky atmosphere could not transform its sun direction");

        constexpr double rec709R = 0.2126;
        constexpr double rec709G = 0.7152;
        constexpr double rec709B = 0.0722;
        const double tintLuminance = sun.Color.X * rec709R
            + sun.Color.Y * rec709G + sun.Color.Z * rec709B;
        if (!std::isfinite(tintLuminance) || !(tintLuminance > 0.0))
        {
            outError.clear();
            outFrame = candidate;
            return true;
        }

        if (!ValidProjection(view, candidate.TanHalfVerticalFov,
            candidate.AspectRatio))
            return fail("sky atmosphere requires finite positive projection scales");
        Math::Vec3 viewUp;
        if (!Normalize(TransformDirection({ 0.0f, 1.0f, 0.0f }, view.View),
            viewUp))
            return fail("sky atmosphere could not transform world up into the view");
        candidate.ViewUp = viewUp;

        candidate.Enabled = true;
        candidate.SunEntity = sun.SourceEntity;
        candidate.SunLightIndex = static_cast<u32>(lightIndex);
        candidate.SurfaceToSunWorld = surfaceToSunWorld;
        candidate.SurfaceToSunView = surfaceToSunView;
        candidate.SunZenithRadians = static_cast<float>(std::acos(
            std::clamp(sunHeight, 0.0, 1.0)));
        if (!std::isfinite(view.WorldPosition.Y))
            return fail("sky atmosphere requires a finite camera altitude");
        candidate.CameraAltitudeMeters = static_cast<float>(
            std::clamp(view.WorldPosition.Y, 1.0, 99999.0));
        const SkySolution& sky = SolveSky(std::round(candidate.CameraAltitudeMeters), sunHeight,
            AirOf(settings));
        candidate.Scattering = sky.Scattering;
        candidate.SunIlluminanceAboveAtmosphere = static_cast<float>(sun.PhotometricValue
            / std::max(sky.SunTransmittance, kMinimumSunTransmittance));
        candidate.UpperDiffuseIrradiance = {
            sky.Irradiance[0] * candidate.SunIlluminanceAboveAtmosphere,
            sky.Irradiance[1] * candidate.SunIlluminanceAboveAtmosphere,
            sky.Irradiance[2] * candidate.SunIlluminanceAboveAtmosphere
        };

        const double sunSolidAngle = 2.0 * std::numbers::pi
            * (1.0 - std::cos(static_cast<double>(candidate.SunAngularRadiusRadians)));
        if (!std::isfinite(sunSolidAngle) || !(sunSolidAngle > 0.0))
            return fail("sky atmosphere has an invalid solar solid angle");
        const double sunRadianceScale = sun.PhotometricValue
            / (tintLuminance * sunSolidAngle);
        candidate.SunRadiance = {
            static_cast<float>(sun.Color.X * sunRadianceScale),
            static_cast<float>(sun.Color.Y * sunRadianceScale),
            static_cast<float>(sun.Color.Z * sunRadianceScale)
        };
        if (!NonnegativeFinite(candidate.SunRadiance)
            || !NonnegativeFinite(candidate.UpperDiffuseIrradiance))
            return fail("sky atmosphere could not produce finite radiance or irradiance");

        // The ground is lit by the whole sky and by the sun itself.
        const double sunOnGround = sun.PhotometricValue / tintLuminance * sunHeight;
        const auto bounce = [&](float albedo, float sky, float tint)
        {
            return static_cast<float>(albedo * (sky + tint * sunOnGround));
        };
        candidate.LowerDiffuseIrradiance = {
            bounce(settings.GroundColor.X, candidate.UpperDiffuseIrradiance.X, sun.Color.X),
            bounce(settings.GroundColor.Y, candidate.UpperDiffuseIrradiance.Y, sun.Color.Y),
            bounce(settings.GroundColor.Z, candidate.UpperDiffuseIrradiance.Z, sun.Color.Z)
        };
        constexpr float inversePi = 0.31830988618379067154f;
        candidate.GroundRadiance = {
            candidate.LowerDiffuseIrradiance.X * inversePi,
            candidate.LowerDiffuseIrradiance.Y * inversePi,
            candidate.LowerDiffuseIrradiance.Z * inversePi
        };
        if (!IsValidSceneSkyAtmosphereFrame(candidate))
            return fail("sky atmosphere preparation produced an invalid frame");
        outError.clear();
        outFrame = candidate;
        return true;
    }

    bool IsValidSceneSkyAtmosphereFrame(const SceneSkyAtmosphereFrame& frame)
    {
        if (!IsValidSceneSkySettings(frame.Settings))
            return false;
        if (!frame.Enabled)
            return frame.SunEntity == kInvalidEntityId
                && frame.SunLightIndex == std::numeric_limits<u32>::max();
        return frame.SunEntity != kInvalidEntityId
            && frame.SunLightIndex != std::numeric_limits<u32>::max()
            && std::isfinite(frame.TanHalfVerticalFov)
            && frame.TanHalfVerticalFov > 0.0f
            && std::isfinite(frame.SunAngularRadiusRadians)
            && frame.SunAngularRadiusRadians > 0.0f
            && std::isfinite(frame.AspectRatio) && frame.AspectRatio > 0.0f
            && Finite(frame.ViewUp)
            && std::isfinite(frame.SunZenithRadians)
            && frame.SunZenithRadians >= 0.0f
            && frame.SunZenithRadians < std::numbers::pi_v<float> * 0.5f
            && Finite(frame.SurfaceToSunWorld)
            && Finite(frame.SurfaceToSunView)
            && NonnegativeFinite(frame.SunRadiance)
            && NonnegativeFinite(frame.GroundRadiance)
            && NonnegativeFinite(frame.UpperDiffuseIrradiance)
            && NonnegativeFinite(frame.LowerDiffuseIrradiance)
            && std::isfinite(frame.CameraAltitudeMeters)
            && frame.CameraAltitudeMeters >= 1.0f
            && std::isfinite(frame.SunIlluminanceAboveAtmosphere)
            && frame.SunIlluminanceAboveAtmosphere > 0.0f;
    }

    bool TryBuildSceneSkyAtmosphereGpuConstants(
        const SceneSkyAtmosphereFrame& frame, float preExposure,
        SceneSkyAtmosphereGpuConstants& outConstants, std::string& outError)
    {
        if (!IsValidSceneSkyAtmosphereFrame(frame) || !std::isfinite(preExposure)
            || !(preExposure > 0.0f))
        {
            outError = "sky atmosphere GPU constants require a valid frame and pre-exposure";
            return false;
        }
        SceneSkyAtmosphereGpuConstants candidate;
        candidate.ProjectionAndExposure[0] = frame.TanHalfVerticalFov;
        candidate.ProjectionAndExposure[1] = frame.AspectRatio;
        candidate.ProjectionAndExposure[2] = preExposure;
        candidate.ProjectionAndExposure[3] = frame.CameraAltitudeMeters;
        candidate.SunDirectionAndCosRadius[0] = frame.SurfaceToSunView.X;
        candidate.SunDirectionAndCosRadius[1] = frame.SurfaceToSunView.Y;
        candidate.SunDirectionAndCosRadius[2] = frame.SurfaceToSunView.Z;
        candidate.SunDirectionAndCosRadius[3] = std::cos(
            frame.SunAngularRadiusRadians);
        candidate.ViewUpAndEnabled[0] = frame.ViewUp.X;
        candidate.ViewUpAndEnabled[1] = frame.ViewUp.Y;
        candidate.ViewUpAndEnabled[2] = frame.ViewUp.Z;
        candidate.ViewUpAndEnabled[3] = frame.Enabled ? 1.0f : 0.0f;
        candidate.SunRadiance[0] = frame.SunRadiance.X;
        candidate.SunRadiance[1] = frame.SunRadiance.Y;
        candidate.SunRadiance[2] = frame.SunRadiance.Z;
        candidate.GroundRadiance[0] = frame.GroundRadiance.X;
        candidate.GroundRadiance[1] = frame.GroundRadiance.Y;
        candidate.GroundRadiance[2] = frame.GroundRadiance.Z;
        const SkyExtinction extinction = GetSkyExtinction(AirOf(frame.Settings));
        const float haze = frame.Settings.HazeEnabled ? frame.Settings.HazeStrength : 0.0f;
        constexpr size_t entries = kSkyElevationCount * kSkyAzimuthCount;
        for (size_t c = 0; c < 3; ++c)
        {
            candidate.RayleighExtinction[c] = extinction.Rayleigh[c] * haze;
            candidate.MieExtinction[c] = extinction.Mie[c] * haze;
            for (size_t index = 0; index < entries; ++index)
            {
                const float scale = frame.SunIlluminanceAboveAtmosphere;
                candidate.SkyTable[index][c] = frame.Scattering.Rayleigh[index][c] * scale;
                candidate.SkyTable[entries + index][c] = frame.Scattering.Mie[index][c] * scale;
                candidate.SkyTable[2 * entries + index][c] = frame.Scattering.Multiple[index][c] * scale;
            }
        }
        candidate.RayleighExtinction[3] = static_cast<float>(1.0 / kSkyRayleighScaleHeightMeters);
        candidate.MieExtinction[3] = static_cast<float>(1.0 / kSkyMieScaleHeightMeters);
        outError.clear();
        outConstants = candidate;
        return true;
    }
}
