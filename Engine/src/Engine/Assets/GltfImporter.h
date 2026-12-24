#pragma once

#include "Engine/Assets/AssetFileSystem.h"
#include "Engine/Assets/AssetHandle.h"
#include "Engine/Assets/MaterialAsset.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Engine
{
    class AssetRegistry;

    struct GltfMeshImportInfo
    {
        std::string Name;
        std::size_t PrimitiveCount = 0;
        std::size_t TrianglePrimitiveCount = 0;
        std::size_t UnsupportedPrimitiveCount = 0;
        std::size_t VertexCount = 0;
        std::size_t TriangleCount = 0;
    };

    struct GltfImportResult
    {
        bool Succeeded = false;
        AssetHandle MeshAsset = kInvalidAssetHandle;
        std::string SourcePath;
        std::filesystem::path CookedPath;
        std::vector<GltfMeshImportInfo> Meshes;
        // The one material shared by every imported primitive, with its textures already
        // registered and cooked. Empty when the file has none or several. The caller owns
        // where it is stored, so an existing edited material is never overwritten here.
        std::optional<MaterialAsset> Material;
        // What could not be brought over from the material; the mesh is imported regardless.
        std::string MaterialNote;
        std::string Error;
    };

    class GltfImporter
    {
    public:
        // `resolver` maps the (normalized, possibly project-relative) source path to the file to
        // read. Unset, the legacy working-directory/executable-ancestor search is used; a project
        // rooted elsewhere must pass its own root-relative resolver.
        static GltfImportResult Import(const std::filesystem::path& sourcePath, AssetRegistry& registry,
            const AssetPathResolver& resolver = {});
    };
}
