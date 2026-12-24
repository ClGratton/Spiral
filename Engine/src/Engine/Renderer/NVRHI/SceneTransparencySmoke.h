#pragma once

#include <string_view>

namespace Engine
{
    namespace RHI { class Device; }

    // Renders small scenes with see-through parts through the production viewport renderer and
    // compares display pixels with values that never come from the blending under test: worked out
    // by hand from the glTF rules, or mixed from separate renders in which the part is opaque.
    bool RunSceneTransparencySmoke(RHI::Device& device, std::string_view backendName);
}
