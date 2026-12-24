#pragma once

#include "Engine/Math/Math.h"

namespace Engine
{
    // Look of the clear sky and its distance haze. The defaults are a clear day
    // on Earth; the renderer reads the current value for every frame.
    struct SceneSkySettings
    {
        // Air clarity as Preetham's turbidity, 1 to 10: 1 is pure air, 3 a clear
        // day, 10 thick haze. A change costs one atmosphere solve on the CPU.
        float Turbidity = 3.0f;
        // Diffuse reflectance of the ground below the horizon, linear Rec.709, 0
        // to 1 per channel. It also lights surfaces from below and the sky itself.
        Math::Vec3 GroundColor { 0.1f, 0.1f, 0.1f };
        // Angular radius of the solar disk, 0.1 to 5 degrees. The sun's lux do not change.
        float SunAngularRadiusDegrees = 0.266f;
        bool HazeEnabled = true;
        // Multiplier on the physical haze density, 0 to 20. The sky does not change.
        float HazeStrength = 1.0f;
    };

    inline bool IsValidSceneSkySettings(const SceneSkySettings& settings)
    {
        // NaN fails every comparison.
        const auto within = [](float value, float low, float high)
        { return value >= low && value <= high; };
        return within(settings.Turbidity, 1.0f, 10.0f)
            && within(settings.GroundColor.X, 0.0f, 1.0f)
            && within(settings.GroundColor.Y, 0.0f, 1.0f)
            && within(settings.GroundColor.Z, 0.0f, 1.0f)
            && within(settings.SunAngularRadiusDegrees, 0.1f, 5.0f)
            && within(settings.HazeStrength, 0.0f, 20.0f);
    }
}
