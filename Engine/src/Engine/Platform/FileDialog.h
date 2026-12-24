#pragma once

#include <filesystem>

namespace Engine
{
    // The system's "Open" window for a .gltf or .glb. Blocks until the user chooses or cancels;
    // empty on cancel and where the platform has none. Only a user's own click may call it.
    std::filesystem::path ChooseGltfFile();
}
