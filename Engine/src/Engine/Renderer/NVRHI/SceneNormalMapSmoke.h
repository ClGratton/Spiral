#pragma once

#include <string_view>

namespace Engine
{
    namespace RHI { class Device; }

    // Draws quads through the production VSMain/PSMain with one known tilted normal texel under
    // the shader's fixed preview light, reads them back and compares each with a value computed
    // on the CPU from the transformed positions and UVs alone (never from the stored tangents).
    // Also draws a dome as geometry and as a normal map on flat quads, which must look alike.
    bool RunSceneNormalMapSmoke(RHI::Device& device, std::string_view backendName);
}
