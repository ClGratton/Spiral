// Save Project As: a complete copy of the open project under a new name, which then is
// the open project. Everything is built beside the destination and moved into place at
// the end, so a failure changes neither the destination nor the open project.
#include "EditorLayer.h"
#include "RecoveryCopy.h"

#include "Engine/Assets/FabProjectState.h"
#include "Engine/Assets/GltfImporter.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/ProjectManifest.h"
#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/PathText.h"

#include <imgui.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <thread>

namespace
{
    namespace fs = std::filesystem;

    // The path of child below root, or empty when it is not inside.
    fs::path PathInside(const fs::path& child, const fs::path& root)
    {
        const fs::path relative = child.lexically_normal().lexically_relative(root.lexically_normal());
        return relative.empty() || *relative.begin() == ".." || *relative.begin() == "." ? fs::path() : relative;
    }

    struct CopyProgress
    {
        std::stop_token Stop;
        std::atomic<std::uint64_t>& Bytes;
        std::uint64_t Before;
    };

#ifdef _WIN32
    DWORD CALLBACK OnCopyProgress(LARGE_INTEGER, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD,
        HANDLE, HANDLE, LPVOID data)
    {
        CopyProgress& progress = *static_cast<CopyProgress*>(data);
        progress.Bytes = progress.Before + static_cast<std::uint64_t>(done.QuadPart);
        return progress.Stop.stop_requested() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    }
#endif

    // Copied and flushed. A large file reports its bytes and can be cancelled inside it.
    bool CopyFileDurably(const fs::path& from, const fs::path& to, CopyProgress progress)
    {
        std::error_code error;
        fs::create_directories(to.parent_path(), error);
#ifdef _WIN32
        if (!CopyFileExW(from.c_str(), to.c_str(), &OnCopyProgress, &progress, nullptr, 0))
            return false;
#else
        if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, error))
            return false;
#endif
        // A read-only original would make a copy that cannot be flushed or saved over.
        fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, error);
#ifdef _WIN32
        std::FILE* file = _wfopen(to.c_str(), L"r+b");
        const bool flushed = file && _commit(_fileno(file)) == 0;
#else
        std::FILE* file = std::fopen(to.c_str(), "r+b");
        const bool flushed = file && fsync(fileno(file)) == 0;
#endif
        return file && std::fclose(file) == 0 && flushed;
    }

    // What the project folder holds. The engine's lock, staging and half-written files stay
    // behind, and so does a link to a folder, which the user is told about.
    struct FolderFiles
    {
        std::vector<fs::path> Files; // relative to the folder
        std::vector<fs::path> Links;
        std::uintmax_t Bytes = 0;
    };

    bool ListProjectFolder(const fs::path& root, const fs::path& skip, FolderFiles& out, std::string& error,
        const std::stop_token& stop)
    {
        std::error_code walk;
        if (!fs::exists(root, walk))
            return true;
        fs::recursive_directory_iterator entry(root, walk);
        for (; !walk && !stop.stop_requested() && entry != fs::recursive_directory_iterator(); entry.increment(walk))
        {
            const std::string name = Engine::PathToUtf8(entry->path().filename());
            std::error_code ignored;
            const fs::file_type type = entry->symlink_status(walk).type();
            if (type == fs::file_type::directory)
            {
                if (name == ".fab-staging" || (name.starts_with(".") && name.find(".saving-") != std::string::npos)
                    || (!skip.empty() && fs::equivalent(entry->path(), skip, ignored)))
                    entry.disable_recursion_pending();
            }
            else if (name == ".spiral-commit.lock" || (name.starts_with(".") && name.find(".tmp.") != std::string::npos))
                continue;
            else if (entry->is_regular_file(ignored))
            {
                out.Files.push_back(entry->path().lexically_relative(root));
                out.Bytes += entry->file_size(ignored);
            }
            else
            {
                entry.disable_recursion_pending();
                out.Links.push_back(entry->path());
            }
        }
        if (walk)
            error = "the project folder could not be read: " + walk.message();
        return !walk;
    }
}

// What the dialog says about the folder, counted on its own thread.
struct EditorLayer::SaveAsListing
{
    std::atomic<bool> Done = false;
    std::string Summary; // read after Done
    std::jthread Thread; // last: joins before the rest goes
};

// One Save As between the click and the switch. The main thread has already written what
// it holds in memory into the staging folder; the thread copies the files beside it.
struct EditorLayer::SaveAsJob
{
    struct Entry
    {
        fs::path From;
        fs::path To;           // below the staging folder
        std::string Failure;   // empty: a file of the project folder
        bool Import = false;
        std::uintmax_t Size = 0;
        fs::file_time_type Written {};
    };

    // Set before the thread starts.
    std::string Name, ManifestName, LeftOut;
    fs::path Location;
    fs::path Parent, Root, Staging, Folder, FolderInCopy, OldRoot, OldManifest, OldRegistry, RegistryPath, ScenePath;
    ProjectMove Move;
    Engine::AssetRegistry Registry;
    Engine::ProjectManifest Manifest;
    std::vector<Entry> Named; // what the registry and the manifest name
    std::vector<std::pair<fs::path, std::string>> Packages; // folder below the cooked base, asset name
    fs::path CookedBase;
    bool Unreadable = false;
    fs::path RecoveryRoot;
    std::shared_ptr<void> Note; // keeps the staging folder claimed
    fs::path Release;           // tests: a file that ends the hold
    bool Cancelled = false;     // main thread
    bool Removing = false;      // main thread: a failed last step, the copy is being removed

    // Progress, read every frame.
    std::atomic<std::uint64_t> Files = 0, FilesTotal = 0, Bytes = 0, BytesTotal = 0;
    std::atomic<bool> Done = false;
    std::atomic<bool> Hold = false; // tests: wait half way through

    // Read after Done.
    std::string Error;
    bool ImportFailed = false;
    std::vector<std::string> Notes;
    Engine::FabProjectState Written;

    std::jthread Thread; // last: joins before the rest goes

    void Run(const std::stop_token& stop)
    {
        try
        {
            // What an ended Editor left behind goes first: it may be the space this needs.
            EditorRecovery::RemoveAbandonedCopies(RecoveryRoot, stop);
            if (!Copy(stop) && Error.empty())
                Error = "cancelled";
        }
        catch (const std::exception& problem)
        {
            Error = problem.what();
        }
        if (!Error.empty() || stop.stop_requested())
            EditorRecovery::RemoveFolderTree(Staging, {});
        Done = true;
    }

    bool Copy(const std::stop_token& stop)
    {
        const auto fail = [&](std::string message, bool import = false)
        {
            Error = std::move(message);
            ImportFailed = import;
            return false;
        };
        std::error_code fileError;
        std::vector<Entry> plan;
        std::set<std::string> planned;
        std::uint64_t bytes = 0;
        // What the main thread wrote, and what is planned already, is not copied again.
        const auto add = [&](Entry entry)
        {
            std::error_code ignored;
            if (fs::exists(Staging / entry.To, ignored) || !planned.insert(entry.To.lexically_normal().generic_string()).second)
                return;
            entry.Size = fs::file_size(entry.From, ignored);
            if (ignored)
                entry.Size = 0;
            entry.Written = fs::last_write_time(entry.From, ignored);
            bytes += entry.Size;
            plan.push_back(std::move(entry));
        };
        for (const auto& [package, asset] : Packages)
        {
            const std::string failure = "the imported files of " + asset + " could not be copied";
            std::error_code walk;
            fs::recursive_directory_iterator entry(CookedBase / package, walk);
            for (; !walk && !stop.stop_requested() && entry != fs::recursive_directory_iterator(); entry.increment(walk))
                if (entry->is_regular_file(walk))
                    add({ entry->path(), Move.NewAssets / package / entry->path().lexically_relative(CookedBase / package),
                        failure, true });
            if (walk)
                return fail(failure, true);
        }
        for (const Entry& entry : Named)
            if (entry.Import || fs::is_regular_file(entry.From, fileError))
                add(entry);
        FolderFiles contents;
        std::string listError;
        if (!ListProjectFolder(Folder, Root, contents, listError, stop))
            return fail(listError);
        for (const fs::path& file : contents.Files)
        {
            const fs::path source = Folder / file;
            // The manifest and the registry are written anew.
            if (stop.stop_requested() || fs::equivalent(source, OldManifest, fileError)
                || fs::equivalent(source, OldRegistry, fileError))
                continue;
            add({ source, FolderInCopy / file, {} });
        }
        if (stop.stop_requested())
            return false;
        // What the main thread wrote counts as done, so the totals are those the dialog announced.
        std::uint64_t written = 0, writtenBytes = 0;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(Staging, fileError))
            if (entry.is_regular_file(fileError))
            {
                ++written;
                writtenBytes += entry.file_size(fileError);
            }
        Files = written;
        Bytes = writtenBytes;
        FilesTotal = written + plan.size();
        BytesTotal = writtenBytes + bytes;
        const std::uintmax_t free = fs::space(Parent, fileError).available;
        if (!fileError && free < bytes)
            return fail("not enough disk space: the project takes " + std::to_string(bytes / 1000000)
                + " MB and " + std::to_string(free / 1000000) + " MB are free");

        std::uint64_t done = writtenBytes;
        for (const Entry& entry : plan)
        {
            while (Hold && Files >= written + plan.size() / 2 && !stop.stop_requested()
                && !(!Release.empty() && fs::exists(Release, fileError)))
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (stop.stop_requested())
                return false;
            if (!CopyFileDurably(entry.From, Staging / entry.To, { stop, Bytes, done }))
            {
                if (stop.stop_requested())
                    return false;
                if (!entry.Failure.empty())
                    return fail(entry.Failure, entry.Import);
                // A damaged project must not hold back the work.
                if (!Unreadable)
                    return fail("the file " + Engine::PathToUtf8(entry.From) + " could not be copied");
                fs::remove(Staging / entry.To, fileError);
                Notes.emplace_back("Not copied: " + Engine::PathToUtf8(entry.From));
            }
            done += entry.Size;
            Bytes = done;
            ++Files;
        }
        // The copy is one moment: a file that another program changed meanwhile would make it a mix.
        for (const Entry& entry : plan)
        {
            const bool moved = fs::last_write_time(entry.From, fileError) != entry.Written || fileError
                || fs::file_size(entry.From, fileError) != entry.Size || fileError;
            if (moved && !Unreadable)
                return fail(Engine::PathToUtf8(entry.From) + " changed while it was being copied; save again");
        }
        for (const fs::path& link : contents.Links)
            Notes.emplace_back("Not copied (a link to elsewhere): " + Engine::PathToUtf8(link));

        // Read back before anything is replaced or switched.
        Engine::Scene scene;
        Engine::FabProjectValidationOptions options;
        options.Level = Engine::FabProjectValidationLevel::Structural;
        std::string problem;
        if (!Engine::LoadFabProjectState(Staging, ManifestName, options, Written, problem)
            || !Engine::Scene::LoadFromFile(Staging / ScenePath, scene))
            return fail("the copy did not read back: " + problem, true);
        return !stop.stop_requested();
    }
};

namespace
{
    // Only a project may be replaced, and never one that holds the open project.
    bool CanBeReplaced(const fs::path& root, const fs::path& oldRoot, const std::string& manifestName)
    {
        std::error_code error;
        if (!fs::exists(root, error) || fs::is_empty(root, error))
            return true;
        const fs::path openBelow = oldRoot.lexically_relative(root);
        return fs::is_regular_file(root / manifestName, error) && (openBelow.empty() || *openBelow.begin() == "..");
    }
}

std::filesystem::path EditorLayer::ResolveAssetSource(std::string_view path) const
{
    const fs::path resolved = ResolveProjectPath(path, true);
    std::error_code error;
    return fs::exists(resolved, error) ? resolved : Engine::AssetFileSystem::ResolvePath(path);
}

// Cooked models live outside the project (output/imports). A project that arrives without
// them, on another machine or after a clean, cooks them again from its own source files.
void EditorLayer::RecookMissingModels(Engine::AssetRegistry& registry)
{
    std::vector<std::string> missing;
    for (const Engine::AssetMetadata& asset : registry.GetAssets())
    {
        std::error_code error;
        const std::string extension = fs::path(asset.SourcePath).extension().string();
        if (asset.Type == Engine::AssetType::Mesh && asset.SourcePolicy == Engine::AssetSourcePolicy::PhysicalFile
            && asset.CookedRoot.empty() && (extension == ".gltf" || extension == ".glb")
            && !fs::exists(Engine::GetCookedMeshArtifactPath(asset.Handle), error))
            missing.push_back(asset.SourcePath);
    }
    for (const std::string& source : missing)
    {
        const Engine::GltfImportResult result = Engine::GltfImporter::Import(source, registry,
            [this](std::string_view path) { return ResolveAssetSource(path); });
        if (!result.Succeeded)
        {
            m_ConsoleLines.emplace_back("Model is missing and could not be imported again: " + source + " (" + result.Error + ")");
            Engine::Log::Warn(m_ConsoleLines.back());
        }
    }
}

// Where the asset lives in a project saved as: a path inside the old project keeps its
// place below the new one, and a file elsewhere on the disk stays where it is.
std::string EditorLayer::MovedAssetPath(const ProjectMove& move, const Engine::AssetMetadata& asset)
{
    if (asset.SourcePolicy != Engine::AssetSourcePolicy::PhysicalFile)
        return asset.SourcePath;
    const fs::path path(asset.SourcePath);
    if (move.RelativeToManifest && !path.is_absolute())
        return asset.SourcePath;
    const fs::path absolute = path.is_absolute() ? path : move.Root / path;
    if (move.RelativeToManifest)
        if (const fs::path inside = PathInside(absolute, move.Root); !inside.empty())
            return inside.generic_string();
    if (const fs::path inside = PathInside(absolute, move.AssetsRoot); !inside.empty())
        return (move.NewAssets / inside).generic_string();
    // Save writes materials, so a material outside the project gets its own file here.
    if (asset.Type == Engine::AssetType::Material)
        return (move.NewAssets / (path.stem().string() + "-" + std::to_string(asset.Handle) + ".spiralmat")).generic_string();
    // A relative name that is no file is the name of generated content.
    std::error_code error;
    return path.is_absolute() || !fs::exists(absolute, error) ? asset.SourcePath : absolute.generic_string();
}

void EditorLayer::ApplyProjectMoves(Engine::AssetRegistry& registry, size_t firstMove) const
{
    if (firstMove == m_ProjectMoves.size())
        return;
    std::vector<Engine::AssetHandle> handles;
    for (const Engine::AssetMetadata& asset : registry.GetAssets())
        handles.push_back(asset.Handle);
    for (size_t move = firstMove; move < m_ProjectMoves.size(); ++move)
        for (const Engine::AssetHandle handle : handles)
        {
            Engine::AssetMetadata* asset = registry.GetAsset(handle);
            asset->SourcePath = MovedAssetPath(m_ProjectMoves[move], *asset);
        }
    registry.SetCookedArtifactBasePath(m_AssetRegistry.GetCookedArtifactBasePath());
}

bool EditorLayer::SaveProjectAs(const std::string& name, const fs::path& location, std::string& error)
{
    if (!StartSaveAs(name, location, error))
        return false;
    std::optional<bool> saved;
    while (!saved)
    {
        m_SaveAs->Thread.join();
        saved = FinishSaveAs(error);
    }
    return *saved;
}

bool EditorLayer::StartSaveAs(const std::string& name, const fs::path& location, std::string& error)
{
    CommitPendingEdits();
    const std::string stem = SanitizeProjectFileStem(name);
    std::error_code fileError;
    const fs::path parent = fs::weakly_canonical(fs::absolute(location, fileError), fileError);
    if (stem.empty() || fileError)
    {
        error = "the name or the location is not usable";
        return false;
    }
    auto job = std::make_shared<SaveAsJob>();
    job->Name = name;
    job->Location = location;
    job->Parent = parent;
    job->Root = parent / stem;
    job->OldRoot = fs::weakly_canonical(m_ProjectRoot, fileError);
    job->ManifestName = stem + ".spiralproject";
    job->Unreadable = m_UnreadableProjectPath == m_ProjectPath;
    if (!CanBeReplaced(job->Root, job->OldRoot, job->ManifestName))
    {
        error = "the folder " + Engine::PathToUtf8(job->Root) + " cannot be replaced";
        return false;
    }

    ProjectMove& move = job->Move;
    move.Root = m_ProjectRoot;
    move.RelativeToManifest = m_ProjectPathsRelativeToManifest;
    move.AssetsRoot = fs::absolute(ResolveProjectPath(m_AssetRegistryPath, false), fileError).lexically_normal().parent_path();
    const auto below = [&](const std::string& path, const char* fallback)
    {
        // Same place below the new manifest when the project already keeps its paths that way.
        const fs::path inside = !m_ProjectPathsRelativeToManifest ? fs::path()
            : fs::path(path).is_absolute() ? PathInside(path, m_ProjectRoot) : fs::path(path);
        return inside.empty() ? fs::path(fallback) : inside;
    };
    job->RegistryPath = below(m_AssetRegistryPath, "Assets/assets.spiralassets");
    job->ScenePath = below(m_ScenePath, "Scenes/Main.spiral");
    move.NewAssets = job->RegistryPath.parent_path();

    // Beside the destination, so that the last step is one rename.
    const fs::path staging = parent / ("." + stem + ".saving-"
        + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    job->Staging = staging;
    job->RecoveryRoot = m_Recovery.Root();
    job->Note = EditorRecovery::NotePartialCopy(job->RecoveryRoot, staging);
    job->Release = m_SaveAsRelease;
    // Saving matters more than the clean-up: go on, and say what a killed Editor would leave.
    if (!job->Note)
    {
        const std::string message = "Save As could not note its temporary folder for clean-up. If the Editor ends "
            "while copying, delete it by hand: " + Engine::PathToUtf8(staging);
        Engine::Log::Warn(message);
        m_ConsoleLines.push_back(message);
    }
    const auto fail = [&](std::string message)
    {
        error = std::move(message);
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        return false;
    };

    // The whole folder goes along: files a model refers to, licences and whatever else the
    // user keeps there, not only what the registry names.
    job->Folder = m_ProjectPathsRelativeToManifest ? m_ProjectRoot : move.AssetsRoot;
    job->FolderInCopy = m_ProjectPathsRelativeToManifest ? fs::path() : move.NewAssets;

    job->Registry = m_AssetRegistry;
    job->CookedBase = m_AssetRegistry.GetCookedArtifactBasePath();
    std::set<std::string> packages; // several assets share one imported package
    for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
    {
        if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
        {
            if (packages.insert(Engine::PathToUtf8(asset.CookedRoot)).second)
                job->Packages.emplace_back(asset.CookedRoot, asset.Name);
            continue;
        }
        const std::string path = MovedAssetPath(move, asset);
        job->Registry.GetAsset(asset.Handle)->SourcePath = path;
        if (fs::path(path).is_absolute())
            continue;
        if (const Engine::MaterialAsset* material = asset.Type == Engine::AssetType::Material
                ? m_MaterialLibrary.Get(asset.Handle) : nullptr)
        {
            if (!material->SaveToFile(staging / path))
                return fail("the file of " + asset.Name + " could not be written");
        }
        else
            job->Named.push_back({ ResolveProjectPath(asset.SourcePath, true), path,
                "the file of " + asset.Name + " could not be written" });
    }

    Engine::ProjectManifest& manifest = job->Manifest;
    manifest = { job->ScenePath.generic_string(), job->RegistryPath.generic_string(),
        m_ProjectFramePacingPolicy, m_ProjectPresentationPolicy, m_ProjectColorPipelineSettings };
    manifest.SceneRendering = m_ProjectSceneRendering;
    if (!m_FabProject.ReceiptsPath.empty())
    {
        const fs::path receipts = ResolveProjectPath(m_FabProject.ReceiptsPath, false);
        const fs::path inside = m_ProjectPathsRelativeToManifest ? fs::path(m_FabProject.ReceiptsPath)
            : move.NewAssets / PathInside(fs::absolute(receipts, fileError), move.AssetsRoot);
        job->Named.push_back({ receipts, inside, "the import receipts could not be copied", true });
        manifest.FabReceiptsPath = inside.generic_string();
        manifest.ProjectRevision = m_FabProject.Revision;
    }
    job->OldManifest = fs::absolute(m_ProjectPath, fileError);
    job->OldRegistry = fs::absolute(ResolveProjectPath(m_AssetRegistryPath, false), fileError);
    if (!job->Registry.SaveToFile(staging / job->RegistryPath) || !m_ActiveScene.SaveToFile(staging / job->ScenePath)
        || !Engine::StoreProjectManifest(staging / job->ManifestName, manifest, error))
        return fail("the project files could not be written in " + Engine::PathToUtf8(parent));

    job->Hold = m_HoldSaveAs;
    SaveAsJob* running = job.get();
    job->Thread = std::jthread([running](const std::stop_token& stop) { running->Run(stop); });
    m_SaveAs = std::move(job);
    error.clear();
    return true;
}

// The thread has ended: move the copy into place and switch to it. Empty while a thread
// is at work again: removing a copy that failed now, or copying without damaged imports.
std::optional<bool> EditorLayer::FinishSaveAs(std::string& error)
{
    const std::shared_ptr<SaveAsJob> job = std::move(m_SaveAs);
    m_SaveAs.reset();
    job->Cancelled = job->Cancelled || job->Thread.get_stop_token().stop_requested();
    if (job->Thread.joinable())
        job->Thread.join();
    const fs::path& root = job->Root;
    const fs::path& parent = job->Parent;
    std::error_code fileError;
    // Removing a copy takes as long as the project is large, so a thread does it and this
    // is called again when it is done. What it cannot remove stays written down.
    const auto fail = [&](std::string message) -> std::optional<bool>
    {
        std::error_code ignored;
        error = message;
        job->Error = std::move(message);
        if (job->Removing || !fs::exists(job->Staging, ignored))
            return false;
        job->Removing = true;
        job->Done = false;
        SaveAsJob* running = job.get();
        job->Thread = std::jthread([running]
        {
            EditorRecovery::RemoveFolderTree(running->Staging, {});
            running->Done = true;
        });
        m_SaveAs = job;
        return std::nullopt;
    };
    if (job->Cancelled)
        return fail("cancelled");
    if (!job->Error.empty())
    {
        if (const std::optional<bool> removed = fail(job->Error); !removed)
            return removed;
        // Damaged imports can be what makes a project unreadable. They must not hold back
        // the work: it is saved without them, and the imports are made again.
        std::vector<Engine::AssetHandle> imported;
        for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
            if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
                imported.push_back(asset.Handle);
        if (!job->ImportFailed || !job->Unreadable || !job->LeftOut.empty()
            || (imported.empty() && m_FabProject.ReceiptsPath.empty()))
            return false;
        const std::string left = "Saved without " + std::to_string(imported.size())
            + " imported assets whose files are damaged; import them again (" + error + ")";
        // The job takes its own copy of both, so the open project keeps its imports meanwhile.
        const Engine::AssetRegistry openRegistry = m_AssetRegistry;
        const auto openImports = m_FabProject;
        for (const Engine::AssetHandle handle : imported)
            m_AssetRegistry.RemoveAsset(handle);
        m_FabProject = {};
        const bool started = StartSaveAs(job->Name, job->Location, error);
        m_AssetRegistry = openRegistry;
        m_FabProject = openImports;
        if (!started)
            return false;
        m_SaveAs->LeftOut = left;
        return std::nullopt;
    }
    for (const std::string& note : job->Notes)
        m_ConsoleLines.push_back(note);

    // An existing project is moved aside, never merged into or deleted.
    fs::path aside;
    if (!CanBeReplaced(root, job->OldRoot, job->ManifestName))
        return fail("the folder " + Engine::PathToUtf8(root) + " cannot be replaced");
    if (fs::exists(root, fileError) && !fs::is_empty(root, fileError))
    {
        const std::time_t now = std::time(nullptr);
        char stamp[32] {};
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", std::localtime(&now));
        aside = parent / (Engine::PathToUtf8(root.filename()) + " (replaced " + stamp + ")");
        fs::rename(root, aside, fileError);
        if (fileError)
            return fail("the existing project is in use: " + fileError.message());
    }
    else
        fs::remove(root, fileError); // an empty folder
    const Engine::DirectoryPublishStatus published = Engine::PublishDirectoryNoReplace(job->Staging, root, error);
    if (published != Engine::DirectoryPublishStatus::Published
        && published != Engine::DirectoryPublishStatus::PublishedDurabilityUnconfirmed)
    {
        std::string message = "the new project folder could not be created: " + error;
        if (!aside.empty())
            fs::rename(aside, root, fileError);
        if (!aside.empty() && fileError)
            message += "; the project that was there is now in " + Engine::PathToUtf8(aside);
        return fail(std::move(message));
    }

    m_ProjectPath = (root / job->ManifestName).string();
    RefreshProjectLocation();
    m_ScenePath = job->Manifest.ScenePath;
    m_AssetRegistryPath = job->Manifest.AssetRegistryPath;
    m_AssetRegistry = std::move(job->Registry);
    m_AssetRegistry.SetCookedArtifactBasePath((root / job->RegistryPath).parent_path());
    // Undo states recorded so far still name the old files; restoring one applies the move.
    m_ProjectMoves.push_back(std::move(job->Move));
    ResetFabProjectState(job->Written, {});
    RefreshManifestDigest();
    m_UnreadableProjectPath.clear();
    Engine::Renderer::PublishArtifactResolvers(m_AssetRegistry, m_MaterialLibrary);
    m_AssetWatcher.SyncRegistry(m_AssetRegistry);
    m_EditorMaterialControl.EnsureProjectIdentity(m_ProjectPath);
    MarkProjectSaved();
    Engine::Log::Info("Project saved as: ", m_ProjectPath);
    m_ConsoleLines.emplace_back("Project saved as: " + m_ProjectPath);
    if (!aside.empty())
        m_ConsoleLines.emplace_back("The project that was there is now in: " + Engine::PathToUtf8(aside));
    if (!job->LeftOut.empty())
    {
        // The recorded states still hold the imports, which the new project does not have.
        ResetHistoryForProject(EditorHistory::MakeHistoryLabel("Save As", "", EditorHistory::HistorySource::System));
        MarkProjectSaved();
        Engine::Log::Warn(job->LeftOut);
        m_ConsoleLines.push_back(job->LeftOut);
    }
    error.clear();
    return true;
}

void EditorLayer::OpenSaveAsDialog(ProjectAction after)
{
    m_AfterSaveAs = after;
    m_ShowSaveAsDialog = true;
    m_CloseSaveAsDialog = false;
    m_SaveAsError.clear();
    std::error_code error;
    const std::string name = std::filesystem::path(m_ProjectPath).stem().string()
        + (m_UnreadableProjectPath == m_ProjectPath ? " Recovered" : " Copy");
    const std::string parent = m_ProjectPathsRelativeToManifest ? m_ProjectRoot.parent_path().string()
        : fs::absolute(fs::path(m_ProjectPath).parent_path(), error).string();
    m_SaveAsName.fill('\0');
    m_SaveAsLocation.fill('\0');
    std::copy_n(name.begin(), std::min(name.size(), m_SaveAsName.size() - 1), m_SaveAsName.begin());
    std::copy_n(parent.begin(), std::min(parent.size(), m_SaveAsLocation.size() - 1), m_SaveAsLocation.begin());

    // Said before saving: how much is copied, and what is not.
    const fs::path assets = fs::absolute(ResolveProjectPath(m_AssetRegistryPath, false), error).lexically_normal().parent_path();
    const fs::path folder = m_ProjectPathsRelativeToManifest ? m_ProjectRoot : assets;
    std::vector<fs::path> sources;
    for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
        if (asset.SourcePolicy == Engine::AssetSourcePolicy::PhysicalFile && asset.Type != Engine::AssetType::Material)
            sources.push_back(ResolveProjectPath(asset.SourcePath, true));
    m_SaveAsSummary = "Counting the files to copy...";
    m_SaveAsListing = std::make_shared<SaveAsListing>();
    SaveAsListing* listing = m_SaveAsListing.get();
    listing->Thread = std::jthread([listing, folder, sources = std::move(sources)](const std::stop_token& stop)
    {
        std::error_code ignored;
        FolderFiles contents;
        std::string problem;
        if (!ListProjectFolder(folder, {}, contents, problem, stop))
            listing->Summary = problem;
        else
        {
            listing->Summary = "Copies " + std::to_string(contents.Files.size()) + " files ("
                + std::to_string((contents.Bytes + 999999) / 1000000) + " MB) from " + Engine::PathToUtf8(folder);
            std::vector<std::string> left;
            for (const fs::path& link : contents.Links)
                left.push_back(Engine::PathToUtf8(link));
            for (const fs::path& source : sources)
                if (!stop.stop_requested() && fs::is_regular_file(source, ignored)
                    && PathInside(fs::absolute(source, ignored), fs::absolute(folder, ignored)).empty())
                    left.push_back(Engine::PathToUtf8(source));
            if (!left.empty())
                listing->Summary += "\nNot copied, the copy keeps using them where they are (" + std::to_string(left.size()) + "):";
            for (size_t index = 0; index < left.size() && index < 8; ++index)
                listing->Summary += "\n  " + left[index];
        }
        listing->Done = true;
    });
}

void EditorLayer::WaitForSaveAsThread()
{
    m_SaveAs->Hold = false;
    m_SaveAs->Thread.join();
}

void EditorLayer::CancelSaveAs()
{
    m_SaveAs->Thread.request_stop();
}

// The dialog while the copy runs: how far it is, and the way out.
void EditorLayer::DrawSaveAsProgress()
{
    SaveAsJob& job = *m_SaveAs;
    const bool stopping = job.Removing || job.Thread.get_stop_token().stop_requested();
    const std::uint64_t files = job.Files, total = job.FilesTotal, bytes = job.Bytes, size = job.BytesTotal;
    ImGui::Text("Saving as %s", Engine::PathToUtf8(job.Root / job.ManifestName).c_str());
    ImGui::TextDisabled("Editing is paused until the copy is complete.");
    if (stopping)
        ImGui::TextUnformatted(job.Removing ? "Removing the partial copy..." : "Cancelling, removing the partial copy...");
    else if (!total)
        ImGui::TextUnformatted("Counting the files to copy...");
    else if (files < total)
        ImGui::Text("Copying: %llu of %llu files, %llu of %llu MB", static_cast<unsigned long long>(files),
            static_cast<unsigned long long>(total), static_cast<unsigned long long>(bytes / 1000000),
            static_cast<unsigned long long>((size + 999999) / 1000000));
    else
        ImGui::TextUnformatted("Checking the copy...");
    ImGui::ProgressBar(size ? static_cast<float>(static_cast<double>(bytes) / static_cast<double>(size)) : 0.0f,
        ImVec2(-1.0f, 0.0f));
    ImGui::BeginDisabled(stopping);
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        job.Thread.request_stop();
    ImGui::EndDisabled();
}

// Finishes a copy whose thread has ended. Also called while the window is minimised, when
// no dialog is drawn.
void EditorLayer::PollSaveAs()
{
    if (!m_SaveAs || !m_SaveAs->Done)
        return;
    const std::shared_ptr<SaveAsJob> job = m_SaveAs;
    std::string problem;
    const std::optional<bool> saved = FinishSaveAs(problem);
    if (!saved)
        return;
    ProjectAction proceed = ProjectAction::None;
    if (*saved)
        proceed = std::exchange(m_AfterSaveAs, ProjectAction::None);
    else if (job->Cancelled)
    {
        m_AfterSaveAs = ProjectAction::None;
        Engine::Log::Info("Save As cancelled");
        m_ConsoleLines.emplace_back("Save As cancelled");
    }
    else
        ShowSaveAsError(problem);
    m_CloseSaveAsDialog = *saved || job->Cancelled;
    if (std::exchange(m_CloseAfterSaveAs, false))
    {
        m_CloseSaveAsDialog = true;
        RequestProjectAction(ProjectAction::Exit);
        return;
    }
    PerformProjectAction(proceed);
}

void EditorLayer::DrawSaveAsDialog()
{
    PollSaveAs();
    if (m_ShowSaveAsDialog || (m_SaveAs && !ImGui::IsPopupOpen("Save Project As")))
    {
        ImGui::OpenPopup("Save Project As");
        m_ShowSaveAsDialog = false;
    }
    if (!ImGui::BeginPopupModal("Save Project As", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    if (std::exchange(m_CloseSaveAsDialog, false))
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    if (m_SaveAs)
    {
        DrawSaveAsProgress();
        ImGui::EndPopup();
        return;
    }
    if (m_SaveAsListing && m_SaveAsListing->Done)
    {
        m_SaveAsSummary = m_SaveAsListing->Summary;
        m_SaveAsListing.reset();
    }

    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    bool confirmed = ImGui::InputText("Name", m_SaveAsName.data(), m_SaveAsName.size(),
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::InputText("Location", m_SaveAsLocation.data(), m_SaveAsLocation.size());

    const std::string stem = SanitizeProjectFileStem(m_SaveAsName.data());
    std::error_code error;
    const fs::path root = fs::absolute(fs::path(m_SaveAsLocation.data()) / stem, error).lexically_normal();
    const fs::path manifest = root / (stem + ".spiralproject");
    const bool named = !stem.empty() && m_SaveAsLocation[0] != '\0' && !error;
    const bool isOpenProject = named && fs::equivalent(manifest, m_ProjectPath, error);
    const bool replaces = named && !isOpenProject && fs::exists(manifest, error);
    const bool occupied = named && !isOpenProject && !replaces && fs::exists(root, error) && !fs::is_empty(root, error);
    if (named)
        ImGui::TextDisabled("%s", Engine::PathToUtf8(manifest).c_str());
    if (isOpenProject)
        ImGui::TextUnformatted("This project is open now. Choose another name or location.");
    else if (occupied)
        ImGui::TextUnformatted("A folder with this name already holds other files. Choose another name or location.");
    else if (replaces)
        ImGui::TextUnformatted("A project with this name already exists. Replacing it keeps the old one\n"
                               "beside it, in a folder marked \"replaced\" with the date.");
    ImGui::TextUnformatted(m_SaveAsSummary.c_str());
    if (!m_SaveAsError.empty())
        ImGui::TextWrapped("%s", m_SaveAsError.c_str());

    const bool usable = named && !isOpenProject && !occupied;
    ImGui::BeginDisabled(!usable);
    // Enter saves, but it never replaces: that takes the button that says so.
    confirmed = ImGui::Button(replaces ? "Replace" : "Save") || (confirmed && !replaces);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancelled = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (confirmed && usable)
    {
        m_FabImport.AbandonForProjectChange();
        std::string problem;
        if (StartSaveAs(m_SaveAsName.data(), m_SaveAsLocation.data(), problem))
            m_SaveAsError.clear();
        else
            ShowSaveAsError(problem);
    }
    else if (cancelled)
    {
        m_AfterSaveAs = ProjectAction::None;
        m_SaveAsListing.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorLayer::ShowSaveAsError(const std::string& problem)
{
    m_SaveAsError = "Not saved: " + problem;
    m_ConsoleLines.emplace_back(m_SaveAsError);
    Engine::Log::Error(m_SaveAsError);
}

// A project that exists but does not open: the file is never written to, and the work
// can go on under a new name.
void EditorLayer::DrawUnreadableProjectDialog()
{
    if (m_OpenUnreadablePrompt && !ImGui::IsPopupOpen(static_cast<const char*>(nullptr), ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
        ImGui::OpenPopup("Project Could Not Be Opened");
        m_OpenUnreadablePrompt = false;
    }
    if (!ImGui::BeginPopupModal("Project Could Not Be Opened", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::Text("%s could not be opened.", std::filesystem::path(m_ProjectPath).stem().string().c_str());
    ImGui::TextDisabled("%s", m_ProjectPath.c_str());
    if (!m_UnreadableReason.empty())
        ImGui::TextUnformatted(m_UnreadableReason.c_str());
    ImGui::TextUnformatted("Its files are left as they are. Save As keeps what is open now under a new name.");
    if (ImGui::Button("Save As..."))
    {
        ImGui::CloseCurrentPopup();
        OpenSaveAsDialog(ProjectAction::None);
    }
    if (ImGui::IsWindowAppearing())
    {
        ImGui::SetKeyboardFocusHere(-1);
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

std::pair<std::uint64_t, std::uint64_t> EditorLayer::SaveAsFiles() const
{
    return m_SaveAs ? std::pair<std::uint64_t, std::uint64_t> { m_SaveAs->Files, m_SaveAs->FilesTotal }
                    : std::pair<std::uint64_t, std::uint64_t> {};
}
