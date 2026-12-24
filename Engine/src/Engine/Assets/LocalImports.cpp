#include "Engine/Assets/LocalImports.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/PathText.h"
#include "Engine/Core/Sha256.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <system_error>
#include <thread>

namespace Engine
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr std::string_view kImportsFolder = "imports";
        constexpr std::string_view kStagingPrefix = ".staging-";
        constexpr size_t kIdLength = 32;

        // One import or cleanup at a time per project. The lock ends with both handles.
        bool LockImports(const fs::path& imports, std::chrono::milliseconds patience, NativeFile& directory, NativeFile& lock)
        {
            if (!HasNativeFileSupport())
                return true;
            directory = OpenDirectoryPath(imports, false, NativeShare::AllowRename);
            const auto end = std::chrono::steady_clock::now() + patience;
            while (directory.IsOpen())
            {
                if (TryLockDirectory(directory, lock))
                    return true;
                if (std::chrono::steady_clock::now() >= end)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        }

        // The name of a folder is a hash of every file's path and bytes.
        bool HashFolder(const fs::path& folder, std::string& outId)
        {
            std::map<std::string, std::string> files;
            std::error_code error;
            fs::recursive_directory_iterator entry(folder, error);
            for (; !error && entry != fs::recursive_directory_iterator(); entry.increment(error))
            {
                std::error_code typeError;
                if (!entry->is_regular_file(typeError))
                    continue;
                std::ifstream input(entry->path(), std::ios::binary);
                Sha256Builder hash;
                std::array<char, 64 * 1024> block;
                while (input.read(block.data(), block.size()) || input.gcount() > 0)
                    hash.Update(std::string_view(block.data(), static_cast<size_t>(input.gcount())));
                if (!input.eof())
                    return false;
                files.emplace(PathToUtf8(entry->path().lexically_relative(folder)), hash.FinalizeHex());
            }
            Sha256Builder all;
            all.Update("SpiralLocalImportV1\n");
            for (const auto& [path, hash] : files)
                all.Update(path + ' ' + hash + '\n');
            outId = all.FinalizeHex().substr(0, kIdLength);
            return !error;
        }

        std::string RandomStagingName()
        {
            std::random_device random;
            return std::string(kStagingPrefix) + std::to_string(random()) + std::to_string(random());
        }

        // A name this module gives; anything else in the folder is the user's.
        [[maybe_unused]] bool IsImportId(std::string_view name)
        {
            return name.size() >= kIdLength && (name.size() == kIdLength || name[kIdLength] == '-')
                && std::all_of(name.begin(), name.begin() + kIdLength, [](char character)
                {
                    return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
                });
        }

        // Takes away what an import made unless it was finished.
        struct Undo
        {
            fs::path Staging;
            std::vector<fs::path> Folders; // deepest first
            bool Keep = false;

            ~Undo()
            {
                if (Keep)
                    return;
                std::error_code ignored;
                if (!Staging.empty())
                    fs::remove_all(Staging, ignored);
                for (const fs::path& folder : Folders)
                    fs::remove(folder, ignored); // only while empty
            }
        };
    }

    bool PublishLocalImport(const fs::path& base, const LocalImportWriter& write, const LocalImportHook& hook,
        std::string& outCookedRoot, std::string& outError)
    {
        const auto fail = [&outError](std::string message)
        {
            outError = std::move(message);
            return false;
        };
        if (!base.is_absolute())
            return fail("the project has no folder yet");

        Undo undo;
        std::error_code error;
        const fs::path imports = base / kImportsFolder;
        for (fs::path folder = imports; folder.has_relative_path() && !fs::exists(folder, error); folder = folder.parent_path())
            undo.Folders.push_back(folder);
        fs::create_directories(imports, error);
        if (error)
            return fail("the folder " + PathToUtf8(imports) + " could not be made: " + error.message());

        // Declared after the undo, which needs them closed.
        NativeFile directory;
        NativeFile lock;
        if (!LockImports(imports, std::chrono::seconds(5), directory, lock))
            return fail("another Editor is importing into this project; try again when it is done");

        const auto step = [&](std::string_view name)
        {
            const ProjectCommitHookAction action = hook ? hook(name) : ProjectCommitHookAction::Continue;
            undo.Keep = action == ProjectCommitHookAction::SimulateCrash;
            return action == ProjectCommitHookAction::Continue || fail("stopped before " + std::string(name));
        };

        const fs::path staging = imports / RandomStagingName();
        if (!step("folder"))
            return false;
        if (!fs::create_directory(staging, error))
            return fail("the folder " + PathToUtf8(staging) + " could not be made");
        undo.Staging = staging;
        std::string id;
        if (!write(staging, step, outError))
            return false;
        if (HasNativeFileSupport() && !FlushTree(staging, outError))
            return false;
        if (!HashFolder(staging, id))
            return fail("the written files could not be read back");
        if (!step("publish"))
            return false;

        // A folder with this name and other contents was changed by hand: leave it and take the next name.
        std::string name = id;
        for (size_t attempt = 2;; ++attempt)
        {
            const DirectoryPublishStatus status = PublishDirectoryNoReplace(staging, imports / name, outError);
            if (status == DirectoryPublishStatus::Published || status == DirectoryPublishStatus::PublishedDurabilityUnconfirmed)
            {
                undo.Staging.clear();
                break;
            }
            if (status == DirectoryPublishStatus::Unsupported && !fs::exists(imports / name, error))
            {
                fs::rename(staging, imports / name, error);
                if (error)
                    return fail("the files could not be moved into place: " + error.message());
                undo.Staging.clear();
                break;
            }
            if (status == DirectoryPublishStatus::Failed)
                return false;
            std::string existing;
            if (HashFolder(imports / name, existing) && existing == id)
                break;
            name = id + '-' + std::to_string(attempt);
        }
        // The files are the project's now; only the registry is still to name them.
        undo.Folders.clear();
        if (hook && hook("registry") == ProjectCommitHookAction::SimulateCrash)
            return fail("stopped before registry");
        outCookedRoot = std::string(kImportsFolder) + '/' + name;
        outError.clear();
        return true;
    }

    void RemoveLocalImportLeftovers(const AssetRegistry& registry, LocalImportLeftovers what)
    {
        const fs::path& base = registry.GetCookedArtifactBasePath();
        const fs::path imports = base / kImportsFolder;
        std::error_code error;
        if (base.empty() || !fs::is_directory(fs::symlink_status(imports, error)))
            return;
        NativeFile directory;
        NativeFile lock;
        if (!LockImports(imports, {}, directory, lock))
            return;

        std::set<std::string> named;
        for (const AssetMetadata& asset : registry.GetAssets())
            named.insert(asset.CookedRoot);
        std::vector<fs::path> folders;
        for (fs::directory_iterator entry(imports, error); !error && entry != fs::directory_iterator(); entry.increment(error))
        {
            std::error_code typeError;
            if (fs::is_directory(entry->symlink_status(typeError)))
                folders.push_back(entry->path());
        }
        for (const fs::path& folder : folders)
        {
            const std::string name = PathToUtf8(folder.filename());
            if (name.starts_with(kStagingPrefix))
                fs::remove_all(folder, error);
#if defined(_WIN32)
            // shortcut: elsewhere nothing stops a rename of a folder that another Editor holds, so
            // unnamed folders stay there; remove them when NativeFile gains a shared lock.
            else if (what == LocalImportLeftovers::Unnamed && IsImportId(name)
                && !named.contains(std::string(kImportsFolder) + '/' + name))
            {
                // The rename fails while anyone holds the folder or reads a file in it, so nothing is
                // ever half removed under a reader.
                const fs::path staging = imports / RandomStagingName();
                fs::rename(folder, staging, error);
                if (!error)
                    fs::remove_all(staging, error);
            }
#endif
        }
        (void)what;
    }

    std::vector<NativeFile> HoldLocalImports(const AssetRegistry& registry)
    {
        std::set<std::string> roots;
        for (const AssetMetadata& asset : registry.GetAssets())
            if (asset.SourcePolicy == AssetSourcePolicy::PhysicalFile && !asset.CookedRoot.empty())
                roots.insert(asset.CookedRoot);
        std::vector<NativeFile> holds;
        for (const std::string& root : roots)
            if (NativeFile hold = OpenDirectoryPath(registry.GetCookedArtifactBasePath() / root, false, NativeShare::Pinned);
                hold.IsOpen())
                holds.push_back(std::move(hold));
        return holds;
    }
}
