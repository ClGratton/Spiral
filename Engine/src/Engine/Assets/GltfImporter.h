#pragma once

#include "Engine/Assets/AssetFileSystem.h"
#include "Engine/Assets/AssetHandle.h"
#include "Engine/Assets/LocalImports.h"
#include "Engine/Assets/MaterialAsset.h"

#include <filesystem>
#include <string>
#include <vector>

namespace Engine
{
    class AssetRegistry;

    struct GltfImportResult
    {
        bool Succeeded = false;
        AssetHandle MeshAsset = kInvalidAssetHandle;
        // The registry path of the mesh: the file, or "<file>/2" beside a model that an earlier
        // converter imported from the same file and that is left as it was.
        std::string SourcePath;
        std::filesystem::path CookedPath;
        u32 PartCount = 0;
        u32 VertexCount = 0;
        u32 TriangleCount = 0;
        // Materials[i] dresses mesh material slot i, with its textures already registered and
        // cooked. The caller owns where they are stored, so an existing edited material is never
        // overwritten here.
        std::vector<MaterialAsset> Materials;
        // What the user should know: what was left out or approximated, and what a reimport did.
        std::string Note;
        std::string Error;
    };

    // The conversion is ConvertLocalGltf, the one Fab imports use; this puts its result in the
    // project: registry entries under the file's path, and cooked files beside the registry
    // (LocalImports.h). A failure changes neither the registry nor the folder.
    class GltfImporter
    {
    public:
        // `resolver` maps the (normalized, possibly project-relative) source path to the file to
        // read. Unset, the legacy working-directory/executable-ancestor search is used; a project
        // rooted elsewhere must pass its own root-relative resolver.
        // The registry must have its cooked artifact base set.
        static GltfImportResult Import(const std::filesystem::path& sourcePath, AssetRegistry& registry,
            const AssetPathResolver& resolver = {}, const LocalImportHook& hook = {});

        // Earlier versions cooked every project's models into one folder of the Editor, output/imports.
        // Copies what this project uses from there into the project and leaves the folder as it is. A
        // model whose files are gone is imported again from its source. What can be done neither way
        // stays as it was, with a note. True when the registry changed and is to be saved.
        static bool AdoptSharedImports(AssetRegistry& registry, const AssetPathResolver& resolver,
            std::vector<std::string>& outNotes);
    };
}
