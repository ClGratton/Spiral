#pragma once

#include "Engine/Assets/NativeFile.h"
#include "Engine/Assets/ProjectCommit.h"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
    class AssetRegistry;

    // The cooked files of a model imported from a file belong to the project that imported it. They
    // lie beside its asset registry in imports/<id>, laid out like a Fab package and named the same
    // way (AssetMetadata::CookedRoot), so whatever copies or moves the project takes them along.
    //
    // A folder appears complete, in one rename, and never changes afterwards: a reimport adds another
    // one, and only the registry that names it makes it part of the project. The id is a hash of the
    // contents, so importing the same thing again reuses the folder.

    // Test-facing. Called before each step of an import; production code passes none.
    using LocalImportHook = std::function<ProjectCommitHookAction(std::string_view step)>;
    // What the writer calls before each file; false means stop and return false.
    using LocalImportStep = std::function<bool(std::string_view step)>;
    using LocalImportWriter = std::function<bool(const std::filesystem::path& folder,
        const LocalImportStep& step, std::string& error)>;

    // Lets `write` fill a private folder below `base`, the folder of the asset registry, then moves it
    // into place. A failure leaves nothing behind.
    bool PublishLocalImport(const std::filesystem::path& base, const LocalImportWriter& write,
        const LocalImportHook& hook, std::string& outCookedRoot, std::string& outError);

    enum class LocalImportLeftovers
    {
        Interrupted, // of an import that a dying process cut short; nothing can name them
        Unnamed      // also complete ones that `registry`, which must be the saved one, does not name
    };
    // Skips everything while another process imports into the project, and a folder that is held.
    void RemoveLocalImportLeftovers(const AssetRegistry& registry, LocalImportLeftovers what);

    // Keeps the folders that `registry` names on disk while the result lives, also against another
    // Editor that has the same project open.
    std::vector<NativeFile> HoldLocalImports(const AssetRegistry& registry);
    // The same for every import below `base`, named or not: undo can go back to any that Save As took along.
    std::vector<NativeFile> HoldAllLocalImports(const std::filesystem::path& base);
}
