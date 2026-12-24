#pragma once

#include "Engine/Core/Base.h"

#include <string>
#include <string_view>

namespace Engine
{
    namespace RHI
    {
        struct DeviceCapabilities;
    }

    // Edge cleanup that runs on the tone-mapped image, after multisampling.
    enum class SceneEdgeCleanup : u8
    {
        None,
        Cmaa2,
        Fxaa
    };

    const char* ToString(SceneEdgeCleanup cleanup);
    // Accepts exactly none, cmaa2 or fxaa.
    bool ParseSceneEdgeCleanup(std::string_view text, SceneEdgeCleanup& outCleanup);

    // Image quality and cost of the scene view. The defaults are the project's
    // approved baseline: multisampling and CMAA2 together.
    struct SceneRenderingSettings
    {
        u32 SampleCount = 4;
        SceneEdgeCleanup Cleanup = SceneEdgeCleanup::Cmaa2;
        bool Shadows = true;
        u32 ShadowResolution = 1024;
        // Width in texels of the square of depth comparisons averaged per pixel.
        u32 ShadowFilterTexels = 3;

        bool operator==(const SceneRenderingSettings&) const = default;
    };

    bool IsValidSceneRenderingSettings(const SceneRenderingSettings& settings);

    // What the renderer runs. Fallback is empty when that is what was requested.
    struct SceneRenderingStatus
    {
        SceneRenderingSettings Active;
        std::string Fallback;
    };

    // The empty override means the setting decides. Overrides exist for tests
    // and captures; an invalid one is ignored.
    SceneRenderingStatus ResolveSceneRenderingSettings(const SceneRenderingSettings& requested,
        const RHI::DeviceCapabilities& capabilities, std::string_view sampleCountOverride = {},
        std::string_view cleanupOverride = {});
    // Resolves the published settings with this process's command line.
    SceneRenderingStatus ResolveSceneRenderingSettings(const RHI::DeviceCapabilities& capabilities);
}
