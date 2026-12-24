// Save Project As: a complete copy of the open project under a new name, which then is
// the open project. Everything is built beside the destination and moved into place at
// the end, so a failure changes neither the destination nor the open project.
#include "EditorLayer.h"

#include "Engine/Assets/FabProjectState.h"
#include "Engine/Assets/ProjectManifest.h"
#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/PathText.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace
{
    namespace fs = std::filesystem;

    // The path of child below root, or empty when it is not inside.
    fs::path PathInside(const fs::path& child, const fs::path& root)
    {
        const fs::path relative = child.lexically_normal().lexically_relative(root.lexically_normal());
        return relative.empty() || *relative.begin() == ".." || *relative.begin() == "." ? fs::path() : relative;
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
    CommitPendingEdits();
    const std::string stem = SanitizeProjectFileStem(name);
    std::error_code fileError;
    const fs::path parent = fs::weakly_canonical(fs::absolute(location, fileError), fileError);
    if (stem.empty() || fileError)
    {
        error = "the name or the location is not usable";
        return false;
    }
    const fs::path root = parent / stem;
    const fs::path oldRoot = fs::weakly_canonical(m_ProjectRoot, fileError);

    ProjectMove move;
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
    const fs::path registryPath = below(m_AssetRegistryPath, "Assets/assets.spiralassets");
    const fs::path scenePath = below(m_ScenePath, "Scenes/Main.spiral");
    move.NewAssets = registryPath.parent_path();

    // Beside the destination, so that the last step is one rename.
    const fs::path staging = parent / ("." + stem + ".saving-"
        + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    const auto fail = [&](std::string message)
    {
        error = std::move(message);
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        return false;
    };
    // Written like every save, so that the copy is on the disk before it is announced.
    // shortcut: a file passes through memory whole, stream it when single assets reach gigabytes.
    const auto copyFile = [&](const fs::path& from, const fs::path& to)
    {
        std::ifstream input(from, std::ios::binary);
        const std::string bytes { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
        std::string problem;
        return input.is_open() && !input.bad() && Engine::WriteFileAtomically(staging / to, bytes, problem);
    };
    const auto copyFolder = [&](const fs::path& from, const fs::path& to)
    {
        std::error_code walk;
        fs::recursive_directory_iterator entry(from, walk);
        for (; !walk && entry != fs::recursive_directory_iterator(); entry.increment(walk))
            if (entry->is_regular_file(walk) && !copyFile(entry->path(), to / entry->path().lexically_relative(from)))
                return false;
        return !walk;
    };
    // Damaged imports can be what makes a project unreadable. They must not hold back the
    // work: it is saved without them, and the imports are made again.
    const auto failImport = [&](std::string message)
    {
        fail(std::move(message));
        std::vector<Engine::AssetHandle> imported;
        for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
            if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
                imported.push_back(asset.Handle);
        if (m_UnreadableProjectPath != m_ProjectPath || (imported.empty() && m_FabProject.ReceiptsPath.empty()))
            return false;
        const std::string left = "Saved without " + std::to_string(imported.size())
            + " imported assets whose files are damaged; import them again (" + error + ")";
        const Engine::AssetRegistry openRegistry = m_AssetRegistry;
        const auto openImports = m_FabProject;
        for (const Engine::AssetHandle handle : imported)
            m_AssetRegistry.RemoveAsset(handle);
        m_FabProject = {};
        if (!SaveProjectAs(name, location, error))
        {
            m_AssetRegistry = openRegistry;
            m_FabProject = openImports;
            return false;
        }
        // The recorded states still hold the imports, which the new project does not have.
        ResetHistoryForProject(EditorHistory::MakeHistoryLabel("Save As", "", EditorHistory::HistorySource::System));
        MarkProjectSaved();
        Engine::Log::Warn(left);
        m_ConsoleLines.push_back(left);
        return true;
    };

    Engine::AssetRegistry registry = m_AssetRegistry;
    for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
    {
        if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
        {
            // Several assets share one imported package.
            const fs::path package = move.NewAssets / asset.CookedRoot;
            if (fs::exists(staging / package, fileError))
                continue;
            if (!copyFolder(m_AssetRegistry.GetCookedArtifactBasePath() / asset.CookedRoot, package))
                return failImport("the imported files of " + asset.Name + " could not be copied");
            continue;
        }
        const std::string path = MovedAssetPath(move, asset);
        registry.GetAsset(asset.Handle)->SourcePath = path;
        if (fs::path(path).is_absolute())
            continue;
        const fs::path source = ResolveProjectPath(asset.SourcePath, true);
        const Engine::MaterialAsset* material = asset.Type == Engine::AssetType::Material
            ? m_MaterialLibrary.Get(asset.Handle) : nullptr;
        if (material ? !material->SaveToFile(staging / path)
                     : fs::is_regular_file(source, fileError) && !copyFile(source, path))
            return fail("the file of " + asset.Name + " could not be written");
    }

    Engine::ProjectManifest manifest { scenePath.generic_string(), registryPath.generic_string(),
        m_ProjectFramePacingPolicy, m_ProjectPresentationPolicy, m_ProjectColorPipelineSettings };
    manifest.SceneRendering = m_ProjectSceneRendering;
    if (!m_FabProject.ReceiptsPath.empty())
    {
        const fs::path receipts = ResolveProjectPath(m_FabProject.ReceiptsPath, false);
        const fs::path inside = m_ProjectPathsRelativeToManifest ? fs::path(m_FabProject.ReceiptsPath)
            : move.NewAssets / PathInside(fs::absolute(receipts, fileError), move.AssetsRoot);
        if (!copyFile(receipts, inside))
            return failImport("the import receipts could not be copied");
        manifest.FabReceiptsPath = inside.generic_string();
        manifest.ProjectRevision = m_FabProject.Revision;
    }
    const std::string manifestName = stem + ".spiralproject";
    if (!registry.SaveToFile(staging / registryPath) || !m_ActiveScene.SaveToFile(staging / scenePath)
        || !Engine::StoreProjectManifest(staging / manifestName, manifest, error))
        return fail("the project files could not be written in " + Engine::PathToUtf8(parent));
    // Read back before anything is replaced or switched.
    Engine::FabProjectState written;
    Engine::Scene scene;
    Engine::FabProjectValidationOptions options;
    options.Level = Engine::FabProjectValidationLevel::Structural;
    if (!Engine::LoadFabProjectState(staging, manifestName, options, written, error)
        || !Engine::Scene::LoadFromFile(staging / scenePath, scene))
        return failImport("the copy did not read back: " + error);

    // An existing project is moved aside, never merged into or deleted.
    fs::path aside;
    if (fs::exists(root, fileError) && !fs::is_empty(root, fileError))
    {
        const fs::path openBelow = oldRoot.lexically_relative(root);
        if (!fs::is_regular_file(root / manifestName, fileError) || (!openBelow.empty() && *openBelow.begin() != ".."))
            return fail("the folder " + Engine::PathToUtf8(root) + " cannot be replaced");
        const std::time_t now = std::time(nullptr);
        char stamp[32] {};
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", std::localtime(&now));
        aside = parent / (stem + " (replaced " + stamp + ")");
        fs::rename(root, aside, fileError);
        if (fileError)
            return fail("the existing project is in use: " + fileError.message());
    }
    else
        fs::remove(root, fileError); // an empty folder
    const Engine::DirectoryPublishStatus published = Engine::PublishDirectoryNoReplace(staging, root, error);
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

    m_ProjectPath = (root / manifestName).string();
    RefreshProjectLocation();
    m_ScenePath = manifest.ScenePath;
    m_AssetRegistryPath = manifest.AssetRegistryPath;
    m_AssetRegistry = std::move(registry);
    m_AssetRegistry.SetCookedArtifactBasePath((root / registryPath).parent_path());
    // Undo states recorded so far still name the old files; restoring one applies the move.
    m_ProjectMoves.push_back(std::move(move));
    ResetFabProjectState(written, {});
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
    error.clear();
    return true;
}

void EditorLayer::OpenSaveAsDialog(ProjectAction after)
{
    m_AfterSaveAs = after;
    m_ShowSaveAsDialog = true;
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
}

void EditorLayer::DrawSaveAsDialog()
{
    if (m_ShowSaveAsDialog)
    {
        ImGui::OpenPopup("Save Project As");
        m_ShowSaveAsDialog = false;
    }
    if (!ImGui::BeginPopupModal("Save Project As", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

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
    if (!m_SaveAsError.empty())
        ImGui::TextWrapped("%s", m_SaveAsError.c_str());

    const bool usable = named && !isOpenProject && !occupied;
    ImGui::BeginDisabled(!usable);
    // Enter saves, but it never replaces: that takes the button that says so.
    confirmed = ImGui::Button(replaces ? "Replace" : "Save") || (confirmed && !replaces);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancelled = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ProjectAction proceed = ProjectAction::None;
    if (confirmed && usable)
    {
        m_FabImport.AbandonForProjectChange();
        std::string problem;
        if (SaveProjectAs(m_SaveAsName.data(), m_SaveAsLocation.data(), problem))
        {
            proceed = std::exchange(m_AfterSaveAs, ProjectAction::None);
            ImGui::CloseCurrentPopup();
        }
        else
        {
            m_SaveAsError = "Not saved: " + problem;
            m_ConsoleLines.emplace_back(m_SaveAsError);
            Engine::Log::Error(m_SaveAsError);
        }
    }
    else if (cancelled)
    {
        m_AfterSaveAs = ProjectAction::None;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    PerformProjectAction(proceed);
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
