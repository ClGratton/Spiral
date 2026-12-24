#pragma once

#include <string_view>

namespace Engine
{
    namespace RHI { class Device; }

    // Meters images of known luminance on the GPU, single sampled and multisampled,
    // and compares the exposure with one computed by hand from the luminance.
    bool RunSceneExposureSmoke(RHI::Device& device, std::string_view backendName);
}
