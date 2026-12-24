#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Math/Math.h"
#include "Engine/Renderer/SceneSkyScattering.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneRenderSnapshot.h"

#include <cstddef>
#include <limits>
#include <string>

namespace Engine
{
    // Below about 10 degrees the ground receives less than this share of the
    // sun's light. The sky then stops following an authored illuminance that a
    // real sun could not deliver, and dims towards sunset instead.
    inline constexpr double kMinimumSunTransmittance = 0.15;

    // Immutable per-view inputs for the clear daytime sky. The sun's authored lux and colour describe its light as it arrives
    // at the ground, so direct lighting and the solar disk use them unchanged. The
    // sky is lit by the white sun above the atmosphere that delivers those lux.
    struct SceneSkyAtmosphereFrame
    {
        bool Enabled = false;
        EntityId SunEntity = kInvalidEntityId;
        u32 SunLightIndex = std::numeric_limits<u32>::max();
        SceneEnvironmentComponent Settings;
        float SunAngularRadiusRadians = 0.0f;
        float SunZenithRadians = 0.0f;
        float TanHalfVerticalFov = 0.0f;
        float AspectRatio = 0.0f;
        Math::Vec3 SurfaceToSunWorld;
        Math::Vec3 SurfaceToSunView;
        Math::Vec3 ViewUp;
        Math::Vec3 SunRadiance;
        Math::Vec3 GroundRadiance;
        Math::Vec3 UpperDiffuseIrradiance;
        Math::Vec3 LowerDiffuseIrradiance;
        float CameraAltitudeMeters = 0.0f;
        // Illuminance of the sun above the atmosphere, in lux.
        float SunIlluminanceAboveAtmosphere = 0.0f;
        // Per lux of SunIlluminanceAboveAtmosphere.
        SkyScatteringTable Scattering;
    };

    // Exact b0/space0 payload consumed by SkyAtmosphere.hlsl.
    struct SceneSkyAtmosphereGpuConstants
    {
        float ProjectionAndExposure[4] {};
        float SunDirectionAndCosRadius[4] {};
        float ViewUpAndEnabled[4] {};
        float SunRadiance[4] {};
        float GroundRadiance[4] {};
        float RayleighExtinction[4] {};
        float MieExtinction[4] {};
        float SkyTable[3 * kSkyElevationCount * kSkyAzimuthCount][4] {};
    };

    static_assert(sizeof(SceneSkyAtmosphereGpuConstants) == 3952);

    bool TryPrepareSceneSkyAtmosphere(const SceneRenderSnapshot& snapshot,
        size_t viewIndex, SceneSkyAtmosphereFrame& outFrame,
        std::string& outError);
    // CPU cost of the most recent atmosphere solve, 0 before the first one.
    float GetLastSkySolveMilliseconds();
    bool IsValidSceneSkyAtmosphereFrame(const SceneSkyAtmosphereFrame& frame);
    bool TryBuildSceneSkyAtmosphereGpuConstants(
        const SceneSkyAtmosphereFrame& frame, float preExposure,
        SceneSkyAtmosphereGpuConstants& outConstants, std::string& outError);
}
