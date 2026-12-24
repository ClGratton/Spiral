#pragma once

#include <string_view>

namespace Engine
{
    namespace RHI { class Device; }

    // Draws small scenes through the ambient occlusion passes on the GPU and compares every quality
    // level with a reference traced on the CPU, then moves the camera and measures how much the
    // darkness of fixed points changes.
    bool RunSceneAmbientOcclusionSmoke(RHI::Device& device, std::string_view backendName);
}
