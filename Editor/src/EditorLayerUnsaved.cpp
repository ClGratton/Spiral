// Unsaved changes: the saved mark, the Save / Don't Save / Cancel question in front
// of everything that replaces or closes the project, the title mark, and its smoke.
#include "EditorLayer.h"

#include "Engine/Events/ApplicationEvent.h"

#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>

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
    const std::string title = ProjectLabel() + " - " + application.GetSpecification().Window.Title;
    if (application.GetWindow().GetTitle() != title)
        application.GetWindow().SetTitle(title);
}

void EditorLayer::RequestProjectAction(ProjectAction action)
{
    // A half-finished Inspector edit counts.
    FlushEditGesture();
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

void EditorLayer::PerformProjectAction(ProjectAction action)
{
    switch (action)
    {
    case ProjectAction::NewProject:
        m_ShowNewProjectDialog = true;
        break;
    case ProjectAction::OpenProject:
        m_FabImport.AbandonForProjectChange();
        LoadProject();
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
    if (ImGui::Button("Save"))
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
    if (answer)
    {
        if (EditorUnsaved::MayProceed(*answer, [this] { return SaveProject(); }))
            proceed = m_PendingAction;
        if (proceed != ProjectAction::None || *answer == EditorUnsaved::Answer::Cancel)
        {
            m_PendingAction = ProjectAction::None;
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

    std::error_code ignored;
    std::filesystem::remove_all(fixture, ignored);
    Engine::Log::Info("UnsavedChangesSmokeV1 close=asked escape=kept failedSave=held save=continued"
        " dontSave=reopened-and-closed result=pass");
}
