// The recovery copy of unsaved work: when it is written and removed, the question after an
// abrupt end, bringing the work back, and Editor Preferences. RecoveryCopy.* does the files.
#include "EditorLayer.h"

#include "Engine/Assets/FabProjectState.h"
#include "Engine/Core/PathText.h"

#include <imgui.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <system_error>

namespace
{
    namespace fs = std::filesystem;

    std::string FormatTime(Engine::i64 unixSeconds)
    {
        const std::string text = EditorLayer::FormatLocalTime(static_cast<std::time_t>(unixSeconds), "%d %b %Y, %H:%M:%S");
        return text.empty() ? "an unknown time" : text;
    }

    std::string FormatAge(Engine::i64 seconds)
    {
        const auto count = [](Engine::i64 value, const char* unit)
        { return std::to_string(value) + " " + unit + (value == 1 ? " ago" : "s ago"); };
        if (seconds < 60)
            return count(std::max<Engine::i64>(seconds, 0), "second");
        if (seconds < 60 * 60)
            return count(seconds / 60, "minute");
        return seconds < 48 * 60 * 60 ? count(seconds / (60 * 60), "hour") : count(seconds / (24 * 60 * 60), "day");
    }

    // Seconds since the project was last saved, or negative when that is not known.
    Engine::i64 SecondsSinceSave(const fs::path& project)
    {
        std::error_code error;
        const fs::file_time_type written = fs::last_write_time(project, error);
        return error ? -1 : std::chrono::duration_cast<std::chrono::seconds>(
            fs::file_time_type::clock::now() - written).count();
    }

    std::string DescribeEdits(const EditorRecovery::Copy& copy)
    {
        if (copy.EditCount == 0)
            return copy.HasScene ? "unsaved work" : "changed project settings";
        return std::to_string(copy.EditCount) + (copy.EditCount == 1 ? " unsaved change" : " unsaved changes");
    }
}

std::string EditorLayer::FormatLocalTime(std::time_t time, const char* format)
{
    std::tm local {};
#ifdef _WIN32
    const bool known = localtime_s(&local, &time) == 0;
#else
    const bool known = localtime_r(&time, &local) != nullptr;
#endif
    char text[64] {};
    return known && std::strftime(text, sizeof(text), format, &local) != 0 ? text : "";
}

fs::path EditorLayer::RecoveryProjectPath() const
{
    std::error_code error;
    const fs::path absolute = fs::absolute(fs::path(m_ProjectPath), error);
    const fs::path canonical = fs::weakly_canonical(absolute, error);
    return error ? absolute.lexically_normal() : canonical;
}

void EditorLayer::InitializeRecovery(const Engine::ApplicationCommandLineArgs& args)
{
    const std::string_view folder = args.GetOptionValue("--editor-recovery-root");
    const Engine::ApplicationSpecification& specification = Engine::Application::Get().GetSpecification();
    // Nobody can answer the question in a script's run, and its edits are not work to keep:
    // such a run takes part only when it names a folder of its own. The specification knows an
    // automated run by its arguments, also when GE_BACKGROUND_WINDOW=0 shows its window.
    m_AttendedRun = !folder.empty() || (!specification.Window.Headless && !specification.Window.Background
        && !Engine::Application::Get().GetWindow().IsBackground());
    std::error_code error;
    const fs::path root = !folder.empty() ? fs::absolute(fs::path(std::string(folder)), error)
        : UserDataFolder().empty() ? fs::path() : UserDataFolder() / "Recovery";
    if (!m_AttendedRun)
    {
        m_WaitingCopies.SetRoot(root);
        return;
    }
    m_Recovery.SetRoot(root);
}

bool EditorLayer::IsEditInProgress() const
{
    return m_HeldEnvironment || (m_EditGestureBefore && History().GestureUpdates() != 0);
}

void EditorLayer::OfferRecovery()
{
    EditorRecovery::FindResult found = m_Recovery.Find(RecoveryProjectPath());
    for (const std::string& note : found.Notes)
    {
        Engine::Log::Warn(note);
        m_ConsoleLines.push_back(note);
    }
    m_RecoveryCopies = std::move(found.Copies);
    m_RecoveryChoice = 0;
    m_RecoveryQuestionError.clear();
    m_OpenRecoveryPrompt = !m_RecoveryCopies.empty();
    if (m_OpenRecoveryPrompt)
        Engine::Log::Info("Recovery copy found: count=", m_RecoveryCopies.size(),
            " made=", FormatTime(m_RecoveryCopies.front().UnixSeconds),
            " edits=", m_RecoveryCopies.front().EditCount, " entities=", m_RecoveryCopies.front().EntityCount);
}

// ---------------------------------------------------------------- writing

EditorRecovery::Content EditorLayer::MakeRecoveryContent()
{
    EditorRecovery::Content content;
    // Resolving a path asks the disk, so it is done once per project.
    if (m_RecoveryPathSource != m_ProjectPath)
    {
        m_RecoveryPath = RecoveryProjectPath();
        m_RecoveryPathSource = m_ProjectPath;
    }
    content.ProjectPath = m_RecoveryPath;
    content.Manifest = { m_ScenePath, m_AssetRegistryPath, m_ProjectFramePacingPolicy, m_ProjectPresentationPolicy,
        m_ProjectColorPipelineSettings };
    content.Manifest.FabReceiptsPath = m_FabProject.ReceiptsPath;
    content.Manifest.ProjectRevision = m_FabProject.Revision;
    content.Manifest.SceneRendering = m_ProjectSceneRendering;
    content.UnixSeconds = static_cast<Engine::i64>(std::time(nullptr));

    size_t edits = 0;
    content.Edits = History().AppliedSince(m_SavedMark.HistoryRevision, 5, edits);
    // The history already holds the state of every finished edit: sharing it copies nothing.
    HistorySnapshot state = m_EditGestureBefore ? m_EditGestureBefore : History().HeadState();
    const bool editing = IsEditInProgress();
    if (!state && (editing || History().HeadRevision() != m_SavedMark.HistoryRevision))
    {
        // Only after an import or Clear History, which recorded no state: captured once.
        if (!m_RecoveryBase || m_RecoveryBaseRevision != History().HeadRevision())
        {
            m_RecoveryBase = CaptureHistorySnapshot();
            m_RecoveryBaseRevision = History().HeadRevision();
        }
        state = m_RecoveryBase;
    }
    content.State = state;
    if (state && state->ProjectMoves != m_ProjectMoves.size())
    {
        Engine::AssetRegistry moved = state->AssetRegistry;
        ApplyProjectMoves(moved, state->ProjectMoves);
        for (const Engine::AssetMetadata& asset : moved.GetAssets())
            content.MovedAssets.emplace_back(asset.Handle, asset.SourcePath);
    }
    if (editing)
    {
        // One edit in progress changes one entity, one material, or the project settings above.
        const Engine::u64 key = m_HeldEnvironment ? m_HeldEnvironmentEntity.Id : m_EditGestureTracker.ActiveKey().Entity;
        if (const Engine::SceneEntity* entity = m_ActiveScene.TryGetEntity(Engine::Entity { static_cast<Engine::EntityId>(key) }))
        {
            content.EditedEntity = *entity;
            if (m_HeldEnvironment)
                content.EditedEntity->Environment = *m_HeldEnvironment;
        }
        if (const Engine::MaterialAsset* material = m_MaterialLibrary.Get(key))
            content.EditedMaterial.emplace(key, *material);
        content.Edits.insert(content.Edits.begin(), "An edit in progress");
        content.Edits.resize(std::min<size_t>(content.Edits.size(), 5));
        ++edits;
    }
    content.EditCount = edits;
    return content;
}

// Removes the imports that the project, just saved, does not name. A recovery copy whose
// question is not answered yet may name one, also when this run asks no questions.
void EditorLayer::RemoveUnusedImports()
{
    Engine::AssetRegistry saved = m_AssetRegistry;
    saved.SetCookedArtifactBasePath(ResolveProjectPath(m_AssetRegistryPath, false).parent_path());
    EditorRecovery::FindResult waiting = (m_Recovery.Enabled() ? m_Recovery : m_WaitingCopies).Find(RecoveryProjectPath());
    if (!waiting.Notes.empty())
        return; // a copy that cannot be read may name any of them
    std::vector<std::vector<Engine::NativeFile>> named;
    for (EditorRecovery::Copy& copy : waiting.Copies)
    {
        copy.Registry.SetCookedArtifactBasePath(saved.GetCookedArtifactBasePath());
        named.push_back(Engine::HoldLocalImports(copy.Registry));
    }
    Engine::RemoveLocalImportLeftovers(saved, Engine::LocalImportLeftovers::Unnamed);
}

void EditorLayer::RemoveRecoveredCopies()
{
    for (const fs::path& file : m_RecoveredFiles)
    {
        std::error_code error;
        fs::remove(file, error);
        if (error)
            m_ConsoleLines.push_back("A recovery copy could not be removed: " + Engine::PathToUtf8(file));
    }
    m_RecoveredFiles.clear();
}

void EditorLayer::UpdateRecovery()
{
    if (!m_Recovery.Enabled())
        return;
    if (const std::optional<EditorRecovery::WriteResult> result = m_Recovery.TakeResult())
    {
        m_RecoveryLast = *result;
        if (result->Error.empty())
        {
            m_RecoveryLastTime = std::time(nullptr);
            // The new copy holds the recovered work too, so the one it came from can go.
            RemoveRecoveredCopies();
        }
        else if (result->Error != m_RecoveryError)
        {
            const std::string message = "Unsaved work has no recovery copy: " + result->Error;
            Engine::Log::Warn(message);
            m_ConsoleLines.push_back(message);
            AnnounceHistory("No recovery copy of unsaved work; see the Console");
        }
        m_RecoveryError = result->Error;
        if (!result->Error.empty())
            m_RecoveryPending = true; // tried again after the interval
    }

    const bool editing = IsEditInProgress();
    if ((!HasUnsavedChanges() && !editing) || m_RecoveryIntervalSeconds == 0)
    {
        if (m_RecoveryWritten)
            m_Recovery.Remove();
        m_RecoveryWritten = false;
        m_RecoveryPending = false;
        m_RecoveryError.clear();
        if (!HasUnsavedChanges() && !editing)
            RemoveRecoveredCopies();
        m_RecoveryMark = m_SavedMark;
        return;
    }
    // A held slider has no counter to compare; the writer skips content it already wrote.
    m_RecoveryPending |= m_HeldEnvironment || History().GestureUpdates() != m_RecoveryGestureUpdates
        || !EditorUnsaved::SameProjectMark(CurrentProjectMark(), m_RecoveryMark);
    const auto now = std::chrono::steady_clock::now();
    if (!m_RecoveryPending || m_Recovery.Busy()
        || (!m_RecoveryNow && now - m_RecoveryStarted < std::chrono::seconds(m_RecoveryIntervalSeconds)))
        return;
    m_RecoveryMark = CurrentProjectMark();
    m_RecoveryGestureUpdates = History().GestureUpdates();
    m_Recovery.Write(MakeRecoveryContent());
    m_RecoveryMainThreadMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - now).count();
    m_RecoveryStarted = now;
    m_RecoveryWritten = true;
    m_RecoveryPending = false;
    m_RecoveryNow = false;
}

void EditorLayer::ShutdownRecovery()
{
    // Closed by an answer: Save left nothing unsaved, Don't Save gave the work up. Any other
    // way out keeps the copy.
    if (m_DiscardOnExit || (!HasUnsavedChanges() && !IsEditInProgress()))
    {
        m_Recovery.Remove();
        RemoveRecoveredCopies();
    }
    m_Recovery.Finish();
}

// ---------------------------------------------------------------- the question

bool EditorLayer::RestoreRecoveryCopy(const EditorRecovery::Copy& copy, std::string& error)
{
    const bool unreadable = m_UnreadableProjectPath == m_ProjectPath;
    const HistorySnapshot before = CaptureBeforeSnapshot();
    auto state = std::make_shared<HistoryState>(*before);
    if (copy.HasScene)
    {
        Engine::AssetRegistry registry = copy.Registry;
        if (unreadable)
        {
            m_ScenePath = copy.Manifest.ScenePath;
            m_AssetRegistryPath = copy.Manifest.AssetRegistryPath;
            m_FabProject.ReceiptsPath = copy.Manifest.FabReceiptsPath;
            m_FabProject.Revision = copy.Manifest.ProjectRevision;
        }
        else
        {
            // Imported packages belong to commits, which are on disk whatever the copy says.
            for (const Engine::AssetMetadata& asset : copy.Registry.GetAssets())
                if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
                    registry.RemoveAsset(asset.Handle);
            for (const Engine::AssetMetadata& asset : before->AssetRegistry.GetAssets())
                if (asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage)
                    registry.RegisterAsset(asset);
        }
        std::error_code pathError;
        registry.SetCookedArtifactBasePath(
            fs::absolute(ResolveProjectPath(m_AssetRegistryPath, false), pathError).lexically_normal().parent_path());
        for (const auto& [handle, material] : copy.Materials)
            state->MaterialLibrary.Set(handle, material);
        for (const Engine::AssetMetadata& asset : registry.GetAssets())
        {
            Engine::MaterialAsset material;
            std::string materialError;
            if (!Engine::IsImmutableMaterialAsset(asset) || state->MaterialLibrary.Get(asset.Handle))
                continue;
            if (Engine::LoadImmutableMaterialAsset(registry, asset.Handle, material, materialError))
                state->MaterialLibrary.Set(asset.Handle, std::move(material));
            else
                m_ConsoleLines.push_back("Imported material " + asset.Name + " could not be read: " + materialError);
        }
        state->AssetRegistry = std::move(registry);
        state->Scene = copy.Scene;
    }
    state->ProjectColorPipelineSettings = copy.Manifest.ColorPipelineSettings;
    state->ProjectSceneRendering = copy.Manifest.SceneRendering;
    if (!RestoreHistoryState(*state, false))
    {
        error = "its project settings are not valid";
        return false;
    }
    // Undo and redo go to either side of this step, so no save may remove the imports of one.
    std::vector<Engine::NativeFile> held = Engine::HoldLocalImports(state->AssetRegistry);
    std::move(held.begin(), held.end(), std::back_inserter(m_HeldImports));
    if (copy.HasScene)
        AdoptDefaultEntitiesFromLoadedScene();
    m_ProjectFramePacingPolicy = copy.Manifest.FramePacingPolicy;
    m_ProjectPresentationPolicy = copy.Manifest.PresentationPolicy;
    PublishFramePacingPolicy();
    PublishPresentationPolicy();
    // One undo step, so the project as it was saved is one Ctrl+Z away.
    RecordHistory(EditorHistory::MakeHistoryLabel("Recover", "Unsaved Work", EditorHistory::HistorySource::User), before);
    const std::string message = "Unsaved work recovered from " + FormatTime(copy.UnixSeconds) + "; save to keep it";
    Engine::Log::Info(message);
    m_ConsoleLines.push_back(message);
    AnnounceHistory("Unsaved work recovered");
    return true;
}

void EditorLayer::DrawRecoveryDialog()
{
    if (m_OpenRecoveryPrompt)
    {
        ImGui::OpenPopup("Recover Unsaved Work");
        m_OpenRecoveryPrompt = false;
    }
    if (!ImGui::BeginPopupModal("Recover Unsaved Work", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    if (m_RecoveryCopies.empty())
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    const std::time_t now = std::time(nullptr);
    ImGui::Text("Spiral stopped before the changes to %s were saved.",
        std::filesystem::path(m_ProjectPath).stem().string().c_str());
    if (m_RecoveryCopies.size() > 1)
    {
        ImGui::TextUnformatted("More than one Editor had the project open. Choose the copy to recover:");
        for (size_t index = 0; index < m_RecoveryCopies.size(); ++index)
        {
            const EditorRecovery::Copy& copy = m_RecoveryCopies[index];
            ImGui::PushID(static_cast<int>(index));
            if (ImGui::RadioButton((FormatTime(copy.UnixSeconds) + ", " + DescribeEdits(copy)).c_str(), index == m_RecoveryChoice))
                m_RecoveryChoice = index;
            ImGui::PopID();
        }
        ImGui::Separator();
    }
    const EditorRecovery::Copy& copy = m_RecoveryCopies[std::min(m_RecoveryChoice, m_RecoveryCopies.size() - 1)];
    ImGui::Text("The recovery copy from %s (%s) holds %s%s", FormatTime(copy.UnixSeconds).c_str(),
        FormatAge(now - copy.UnixSeconds).c_str(), DescribeEdits(copy).c_str(), copy.Edits.empty() ? "." : ":");
    for (const std::string& edit : copy.Edits)
        ImGui::BulletText("%s", edit.c_str());
    if (copy.EditCount > copy.Edits.size() && !copy.Edits.empty())
        ImGui::BulletText("and %llu earlier", static_cast<unsigned long long>(copy.EditCount - copy.Edits.size()));
    if (copy.HasScene)
        ImGui::Text("Its scene has %zu %s.", copy.EntityCount, copy.EntityCount == 1 ? "entity" : "entities");
    const Engine::i64 sinceSave = SecondsSinceSave(m_ProjectPath);
    if (sinceSave >= 0 && now - sinceSave > copy.UnixSeconds + 1)
        ImGui::TextUnformatted("The project was saved after this copy was made, so the copy is older than the project.");
    ImGui::TextDisabled("Recover changes no project file until you save. Don't Recover deletes %s.",
        m_RecoveryCopies.size() == 1 ? "the copy" : "all these copies");
    if (!m_RecoveryQuestionError.empty())
        ImGui::TextWrapped("%s", m_RecoveryQuestionError.c_str());

    const bool recover = ImGui::Button("Recover");
    if (ImGui::IsWindowAppearing())
    {
        ImGui::SetKeyboardFocusHere(-1);
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::SameLine();
    const bool decline = ImGui::Button("Don't Recover");
    ImGui::SameLine();
    const bool later = ImGui::Button("Ask Next Time") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (recover)
    {
        std::string error;
        if (RestoreRecoveryCopy(copy, error))
            m_RecoveredFiles.push_back(copy.File);
        else
            m_RecoveryQuestionError = "The copy could not be recovered: " + error;
    }
    else if (decline)
    {
        for (const EditorRecovery::Copy& declined : m_RecoveryCopies)
            m_RecoveredFiles.push_back(declined.File);
        RemoveRecoveredCopies();
        Engine::Log::Info("Recovery copy declined");
    }
    if (decline || later || (recover && m_RecoveryQuestionError.empty()))
    {
        // Copies that were not chosen are offered again the next time the project opens.
        m_RecoveryCopies.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- Editor Preferences

void EditorLayer::DrawEditorPreferences()
{
    ImGui::TextUnformatted("Recovery");
    struct Choice
    {
        Engine::u32 Seconds;
        const char* Label;
    };
    constexpr Choice choices[] = { { 0, "Off" }, { 2, "Every 2 seconds" }, { 5, "Every 5 seconds" },
        { 15, "Every 15 seconds" }, { 30, "Every 30 seconds" }, { 60, "Every minute" } };
    const auto labelOf = [&](Engine::u32 seconds)
    {
        for (const Choice& choice : choices)
            if (choice.Seconds == seconds)
                return std::string(choice.Label);
        return "Every " + std::to_string(seconds) + " seconds";
    };
    if (ImGui::BeginCombo("Copy unsaved work", labelOf(m_RecoveryIntervalSeconds).c_str()))
    {
        for (const Choice& choice : choices)
        {
            const bool selected = choice.Seconds == m_RecoveryIntervalSeconds;
            if (ImGui::Selectable(choice.Label, selected))
            {
                const Engine::u32 previous = std::exchange(m_RecoveryIntervalSeconds, choice.Seconds);
                if (!SaveEditorSettings())
                    m_RecoveryIntervalSeconds = previous;
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (m_RecoveryIntervalSeconds == 0)
        ImGui::TextUnformatted("Unsaved work is lost if Spiral or the computer stops.");
    else
        ImGui::TextDisabled("The copy is kept outside the project and offered when the project opens after a crash.");
    if (!m_RecoveryError.empty())
        ImGui::TextWrapped("The last copy failed: %s", m_RecoveryError.c_str());
    else if (m_RecoveryWritten && m_RecoveryLastTime != 0)
        ImGui::TextDisabled("Last copy: %s", FormatTime(m_RecoveryLastTime).c_str());
}
