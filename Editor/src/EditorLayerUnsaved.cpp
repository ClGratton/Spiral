// Unsaved changes: the saved mark, the Save / Don't Save / Cancel question in front
// of everything that replaces or closes the project, the title mark, and its smoke.
#include "EditorLayer.h"

#include "Engine/Events/ApplicationEvent.h"

#include <imgui.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>

EditorUnsaved::ProjectMark EditorLayer::CurrentProjectMark() const
{
    return { History().HeadRevision(), m_ProjectFramePacingPolicy, m_ProjectPresentationPolicy };
}

bool EditorLayer::HasUnsavedChanges() const
{
    return !EditorUnsaved::SameProjectMark(CurrentProjectMark(), m_SavedMark);
}

void EditorLayer::MarkProjectSaved()
{
    m_SavedMark = CurrentProjectMark();
}

std::string EditorLayer::ProjectLabel() const
{
    return std::filesystem::path(m_ProjectPath).stem().string() + (HasUnsavedChanges() ? "*" : "");
}

void EditorLayer::UpdateWindowTitle()
{
    Engine::Application& application = Engine::Application::Get();
    std::string title = ProjectLabel() + " - " + application.GetSpecification().Window.Title;
    if (const Engine::RendererStartFallback* fallback = Engine::Renderer::GetStartFallback())
        title += std::string(" - running on ") + fallback->RunningName;
    if (application.GetWindow().GetTitle() != title)
        application.GetWindow().SetTitle(title);
}

void EditorLayer::RequestProjectAction(ProjectAction action)
{
    // A half-finished Inspector edit counts.
    CommitPendingEdits();
    if (!HasUnsavedChanges())
    {
        PerformProjectAction(action);
        return;
    }
    // A later request (the window close button during the question) replaces the earlier one.
    m_OpenUnsavedPrompt = m_PendingAction == ProjectAction::None;
    m_PendingAction = action;
    m_UnsavedPromptError.clear();
}

void EditorLayer::CommitPendingEdits()
{
    // The gesture first: a held value cannot be recorded while its own widget's gesture is open.
    FlushEditGesture();
    CommitHeldEnvironment();
}

void EditorLayer::PerformProjectAction(ProjectAction action)
{
    switch (action)
    {
    case ProjectAction::NewProject:
        m_ShowNewProjectDialog = true;
        break;
    case ProjectAction::OpenProject:
        m_FabImport.AbandonForProjectChange();
        if (!LoadProject())
        {
            if (!std::filesystem::exists(m_ProjectPath))
                break;
            // What is open now is the only readable version: it counts as unsaved.
            MarkProjectUnreadable();
            m_SavedMark.HistoryRevision = 0;
        }
        OfferRecovery();
        break;
    case ProjectAction::Exit:
        Engine::Application::Get().Close();
        break;
    case ProjectAction::None:
        break;
    }
}

void EditorLayer::DrawUnsavedChangesDialog()
{
    if (m_PendingAction == ProjectAction::None)
        return;
    if (m_OpenUnsavedPrompt)
    {
        ImGui::OpenPopup("Unsaved Changes");
        m_OpenUnsavedPrompt = false;
    }
    if (!ImGui::BeginPopupModal("Unsaved Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        // Closed by something else: that is a Cancel.
        m_PendingAction = ProjectAction::None;
        return;
    }

    ImGui::Text("Save changes to %s?", std::filesystem::path(m_ProjectPath).stem().string().c_str());
    ImGui::TextDisabled("Changes you don't save are lost.");
    if (!m_UnsavedPromptError.empty())
        ImGui::TextWrapped("%s", m_UnsavedPromptError.c_str());

    std::optional<EditorUnsaved::Answer> answer;
    const bool needsNewName = m_UnreadableProjectPath == m_ProjectPath;
    if (ImGui::Button(needsNewName ? "Save As..." : "Save"))
        answer = EditorUnsaved::Answer::Save;
    if (ImGui::IsWindowAppearing())
    {
        // Save is focused, visibly, so Enter and Tab work without the mouse.
        ImGui::SetKeyboardFocusHere(-1);
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Don't Save"))
        answer = EditorUnsaved::Answer::DontSave;
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        answer = EditorUnsaved::Answer::Cancel;

    ProjectAction proceed = ProjectAction::None;
    if (answer == EditorUnsaved::Answer::Save && needsNewName)
    {
        // Goes on with the pending action once the project has its new name.
        OpenSaveAsDialog(std::exchange(m_PendingAction, ProjectAction::None));
        ImGui::CloseCurrentPopup();
    }
    else if (answer)
    {
        if (EditorUnsaved::MayProceed(*answer, [this] { return SaveProject(); }))
            proceed = m_PendingAction;
        if (proceed != ProjectAction::None || *answer == EditorUnsaved::Answer::Cancel)
        {
            m_PendingAction = ProjectAction::None;
            m_DiscardOnExit = proceed == ProjectAction::Exit && *answer == EditorUnsaved::Answer::DontSave;
            ImGui::CloseCurrentPopup();
        }
        else
        {
            m_UnsavedPromptError = m_ConsoleLines.empty() ? "Save failed" : m_ConsoleLines.back();
        }
    }
    ImGui::EndPopup();
    PerformProjectAction(proceed);
}

// Runs at the end of the panel UI smoke, inside its private ImGui context: real window
// close events through Application, and the real dialog answered with its own keys.
void EditorLayer::RunUnsavedChangesSmoke()
{
    const auto expect = [](bool condition, const char* what)
    {
        if (!condition)
            throw std::runtime_error(std::string("Unsaved changes smoke failed: ") + what);
    };
    Engine::Application& application = Engine::Application::Get();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto frame = [this]
    {
        ImGui::NewFrame();
        DrawUnsavedChangesDialog();
        ImGui::Render();
    };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
    };
    // Like the platform: the window is flagged for closing before the event arrives.
    const auto closeWindow = [&]
    {
        application.GetWindow().RequestClose();
        Engine::WindowCloseEvent event;
        application.OnEvent(event);
        frame();
        frame();
    };
    const auto edit = [this]
    {
        DiscreteEdit(EditorHistory::MakeHistoryLabel("Create", "Unsaved", EditorHistory::HistorySource::User),
            [this] { return static_cast<bool>(m_ActiveScene.CreateEntity("Unsaved")); });
    };

    const std::filesystem::path fixture = std::filesystem::temp_directory_path()
        / ("spiral-unsaved-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    expect(CreateNewProject("Unsaved Smoke", fixture), "could not create the fixture project");
    expect(!HasUnsavedChanges(), "a new project is not saved");
    m_SelectedEntity = Engine::Entity {};
    expect(!HasUnsavedChanges(), "selection counted as a change");
    m_ProjectPresentationPolicy = Engine::PresentationPolicy::TearingAllowed;
    expect(HasUnsavedChanges(), "a presentation setting was not seen");
    m_ProjectPresentationPolicy = Engine::PresentationPolicy::Synchronized;
    edit();
    expect(HasUnsavedChanges() && ProjectLabel().back() == '*', "an edit was not marked");
    expect(Undo() && !HasUnsavedChanges(), "undo to the saved state is not saved");
    expect(Redo() && HasUnsavedChanges(), "redo was not marked");

    closeWindow();
    expect(!application.GetWindow().ShouldClose() && ImGui::IsPopupOpen("Unsaved Changes", ImGuiPopupFlags_AnyPopupId),
        "window close did not ask");
    press(ImGuiKey_Escape);
    expect(m_PendingAction == ProjectAction::None && HasUnsavedChanges() && !application.GetWindow().ShouldClose(),
        "Escape did not keep everything");

    const std::string projectPath = m_ProjectPath;
    m_ProjectPath = fixture.string(); // a directory: the manifest cannot be written
    closeWindow();
    press(ImGuiKey_Enter);
    expect(m_PendingAction == ProjectAction::Exit && !m_UnsavedPromptError.empty() && HasUnsavedChanges()
            && !application.GetWindow().ShouldClose(),
        "a failed save did not hold the window open with an error");
    press(ImGuiKey_Escape);
    m_ProjectPath = projectPath;

    RequestProjectAction(ProjectAction::NewProject);
    frame();
    frame();
    press(ImGuiKey_Enter);
    expect(!HasUnsavedChanges() && m_ShowNewProjectDialog, "Save did not save and continue to New Project");
    m_ShowNewProjectDialog = false;

    const size_t savedEntities = m_ActiveScene.GetEntities().size();
    edit();
    RequestProjectAction(ProjectAction::OpenProject);
    frame();
    frame();
    press(ImGuiKey_Tab);
    press(ImGuiKey_Enter);
    expect(!HasUnsavedChanges() && m_ActiveScene.GetEntities().size() == savedEntities,
        "Don't Save did not reopen the saved project");

    edit();
    closeWindow();
    press(ImGuiKey_Tab);
    press(ImGuiKey_Enter);
    expect(application.GetWindow().ShouldClose(), "Don't Save did not close");

    // Edits still in progress when the window is closed or the project saved.
    expect(SaveProject(), "could not save before the in-progress cases");
    Engine::Entity sky;
    for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
        if (entity.Environment)
            sky = entity.EntityHandle;
    expect(static_cast<bool>(sky), "the default scene has no environment");
    const auto holdTurbidity = [&]
    {
        Engine::SceneEnvironmentComponent environment = *m_ActiveScene.TryGetEntity(sky)->Environment;
        environment.Turbidity += 1.0f;
        m_HeldEnvironment = environment;
        m_HeldEnvironmentEntity = sky;
        m_HeldEnvironmentProperty = EditorHistory::EditProperty::EnvironmentTurbidity;
        return environment.Turbidity;
    };
    const auto turbidity = [&] { return m_ActiveScene.TryGetEntity(sky)->Environment->Turbidity; };

    float held = holdTurbidity();
    closeWindow();
    expect(!application.GetWindow().ShouldClose() && m_PendingAction == ProjectAction::Exit && turbidity() == held,
        "a held slider value did not ask");
    press(ImGuiKey_Escape);

    held = holdTurbidity();
    Engine::Scene saved;
    expect(SaveProject() && Engine::Scene::LoadFromFile(ResolveProjectPath(m_ScenePath, false), saved),
        "could not save with a held value");
    bool inFile = false;
    for (const Engine::SceneEntity& entity : saved.GetEntities())
        inFile |= entity.Environment && entity.Environment->Turbidity == held;
    expect(inFile && !HasUnsavedChanges(), "a held slider value is not in the saved file");

    EditorHistory::EditItemFrame drag;
    drag.Key = { 1, sky.Id, 1 };
    drag.Activated = true;
    drag.Edited = true;
    m_EditGestureTracker.OnItem(drag);
    m_EditGestureBefore = CaptureHistorySnapshot();
    History().BeginGesture(drag.Key,
        EditorHistory::MakeHistoryLabel("Move", "Unsaved", EditorHistory::HistorySource::User), m_EditGestureBefore);
    expect(static_cast<bool>(m_ActiveScene.CreateEntity("Dragged")), "could not edit inside the drag");
    closeWindow();
    expect(!application.GetWindow().ShouldClose() && m_PendingAction == ProjectAction::Exit,
        "a drag that was not released did not ask");
    press(ImGuiKey_Escape);

    const size_t editedEntities = m_ActiveScene.GetEntities().size();
    const FabImportPanel::CommitReport refused = m_FabImport.Commit(std::nullopt);
    expect(!refused.Ok && refused.Error.rfind("save the project first", 0) == 0
            && m_ActiveScene.GetEntities().size() == editedEntities && HasUnsavedChanges(),
        "a Fab commit was not held back by unsaved changes");

    // Started on a manifest that cannot be read: the stand-in scene must not replace it.
    std::ofstream(m_ProjectPath, std::ios::trunc) << "damaged";
    const bool attended = std::exchange(m_AttendedRun, true); // a run nobody watches stops here instead
    OpenStartupProject();
    m_AttendedRun = attended;
    std::string kept;
    const bool saveRefused = !SaveProject() && !SaveAssetRegistry();
    std::getline(std::ifstream(m_ProjectPath), kept);
    expect(saveRefused && kept == "damaged", "a project that could not be opened was saved over");
    m_UnreadableProjectPath.clear();

    std::error_code ignored;
    std::filesystem::remove_all(fixture, ignored);
    Engine::Log::Info("UnsavedChangesSmokeV1 close=asked escape=kept failedSave=held save=continued"
        " dontSave=reopened-and-closed pendingEdits=asked-and-saved fabCommit=held unreadable=kept result=pass");
}

// Real window messages to the Editor's own background window, one case every eight
// frames: post on the first, check the question and press Escape, check nothing changed.
void EditorLayer::RunCloseSmokeFrame()
{
#if defined(_WIN32)
    if (!m_CloseSmokeRequested || m_FrameCounter < 3)
        return;
    const auto expect = [](bool condition, const char* what)
    {
        if (!condition)
            throw std::runtime_error(std::string("Editor close smoke failed: ") + what);
    };
    Engine::Application& application = Engine::Application::Get();
    const HWND window = static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw);
    expect(window && GetForegroundWindow() != window, "no background window to send to");

    constexpr int kFrames = 8;
    const int step = m_CloseSmokeFrame / kFrames;
    const int phase = m_CloseSmokeFrame % kFrames;
    ++m_CloseSmokeFrame;
    const auto blockReason = [window]
    {
        DWORD length = 0;
        return ShutdownBlockReasonQuery(window, nullptr, &length) && length > 1;
    };

    if (step == 0)
    {
        if (phase != 0)
            return;
        expect(!HasUnsavedChanges(), "the untouched startup scene counts as changed");
        expect(SendMessageW(window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF) == TRUE && !blockReason()
                && m_PendingAction == ProjectAction::None && !application.GetWindow().ShouldClose(),
            "a session end with nothing unsaved was refused or closed the window");
        SendMessageW(window, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF);
        DiscreteEdit(EditorHistory::MakeHistoryLabel("Create", "Unsaved", EditorHistory::HistorySource::User),
            [this] { return static_cast<bool>(m_ActiveScene.CreateEntity("Unsaved")); });
        return;
    }
    if (step > 3)
    {
        Engine::Log::Info("EditorCloseSmokeV1 sessionEnd=blocked-with-reason systemClose=asked"
            " minimized=restored-and-asked cancel=unchanged result=pass");
        application.Close();
        return;
    }

    if (phase == 0)
    {
        m_CloseSmokeRevision = History().HeadRevision();
        switch (step)
        {
        case 1:
            expect(SendMessageW(window, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF) == FALSE && blockReason(),
                "a session end with unsaved changes was not blocked with a reason");
            // What Windows sends when the person cancels the shutdown.
            SendMessageW(window, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF);
            expect(!blockReason(), "the block reason outlived the cancelled shutdown");
            break;
        case 2:
            // What the taskbar's Close window sends, and what Windows turns Alt+F4 into. The
            // Alt+F4 key itself cannot be posted: Windows converts it for the active window
            // only, and this window never takes focus.
            PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
            break;
        case 3:
            ShowWindow(window, SW_SHOWMINNOACTIVE);
            expect(IsIconic(window), "the window did not minimize");
            // Sent, and checked at once: no frame runs while the window stays minimized.
            SendMessageW(window, WM_CLOSE, 0, 0);
            expect(!IsIconic(window), "a close while minimized did not bring the window back");
            break;
        }
    }
    else if (phase == 3)
    {
        expect(!IsIconic(window) && !application.GetWindow().ShouldClose() && m_PendingAction == ProjectAction::Exit
                && ImGui::IsPopupOpen("Unsaved Changes", ImGuiPopupFlags_AnyPopupId),
            "the close message did not ask");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    }
    else if (phase == 4)
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    else if (phase == kFrames - 1)
    {
        expect(m_PendingAction == ProjectAction::None && HasUnsavedChanges() && !application.GetWindow().ShouldClose()
                && History().HeadRevision() == m_CloseSmokeRevision,
            "Cancel did not leave everything as it was");
    }
#else
    if (m_CloseSmokeRequested)
        throw std::runtime_error("--editor-close-smoke needs Windows window messages");
#endif
}
