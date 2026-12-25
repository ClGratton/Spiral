// EditorLayer members for panel close buttons, the Window menu entries, and the
// persisted panel visibility. The file is a workspace-global sibling of the
// navigation-preset file (never part of a project); its codec is the pure
// Layout/PanelVisibility.
#include "EditorLayer.h"

#include "Layout/PanelVisibility.h"

#include "Engine/Core/AtomicFile.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

namespace
{
    namespace Layout = SpiralEditor::Layout;

    // Stable ASCII ids, in EditorLayer::PanelIndex order. The ImGui window titles stay
    // the ini keys, so existing dock layouts keep working.
    const char* const kPanelIds[] = { "scene.hierarchy", "scene.inspector", "scene.viewport",
        "content.browser", "diagnostics.console", "diagnostics.profiler", "diagnostics.history" };

    std::vector<std::string> KnownPanelIds()
    {
        return { std::begin(kPanelIds), std::end(kPanelIds) };
    }
}

void EditorLayer::LoadPanelVisibility()
{
    m_PanelVisibilityPath = (std::filesystem::path(m_EditorSettingsPath).parent_path()
        / "panel-visibility.spiralsettings").string();
    m_PanelVisible.fill(true);

    std::error_code error;
    if (std::filesystem::exists(m_PanelVisibilityPath, error) && !error)
    {
        std::ifstream input = Engine::OpenAtomicallyReplacedFile(m_PanelVisibilityPath, std::ios::in | std::ios::binary);
        std::string text;
        if (input)
        {
            text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            std::vector<Layout::PanelVisibility> panels;
            std::string parseError;
            if (Layout::ParsePanelVisibility(text, KnownPanelIds(), panels, parseError))
            {
                for (size_t index = 0; index < kPanelCount && index < panels.size(); ++index)
                    m_PanelVisible[index] = panels[index].Visible;
            }
            else
            {
                Engine::Log::Warn("Panel visibility file rejected; showing every panel: ",
                    m_PanelVisibilityPath, " (", parseError, ")");
            }
        }
    }

    // The capability smoke inspects the Profiler, so a hidden Profiler must not hide it.
    if (m_RendererCapabilitySmokeRequested)
        m_PanelVisible[PanelProfiler] = true;
    m_PanelVisiblePersisted = m_PanelVisible;
}

void EditorLayer::PersistPanelVisibilityIfChanged()
{
    if (m_PanelVisible == m_PanelVisiblePersisted)
        return;

    std::vector<Layout::PanelVisibility> panels;
    for (size_t index = 0; index < kPanelCount; ++index)
        panels.push_back({ kPanelIds[index], m_PanelVisible[index] });
    std::string error;
    if (!Engine::WriteFileAtomically(m_PanelVisibilityPath, Layout::FormatPanelVisibility(panels), error))
    {
        Engine::Log::Warn("Panel visibility could not be saved: ", m_PanelVisibilityPath, " (", error, ")");
        m_ConsoleLines.emplace_back("Panel layout could not be saved: " + m_PanelVisibilityPath);
    }
    // One attempt per change: a failing disk must not retry every frame.
    m_PanelVisiblePersisted = m_PanelVisible;
}

void EditorLayer::ResetPanelVisibility()
{
    m_PanelVisible.fill(true);
}

bool EditorLayer::BeginClosablePanel(size_t panel, const char* title, int windowFlags)
{
    if (!m_PanelVisible[panel])
        return false;

    bool open = true;
    ImGui::Begin(title, &open, windowFlags);
    // The close button hides the panel from the next frame on; the Window menu brings
    // it back, and ImGui restores the dock node it was in.
    if (!open)
        m_PanelVisible[panel] = false;
    return true;
}

bool EditorLayer::RunPanelUiSmokeFrame()
{
    // Frames 0-3 draw everything; one panel is hidden per frame after that, then the
    // selection, filter, and scroll-request frames, then a final all-visible frame.
    constexpr unsigned int kFrames = 8 + kPanelCount;
    constexpr unsigned int kClearSelectionFrame = 4 + kPanelCount;
    constexpr unsigned int kFilterFrame = kClearSelectionFrame + 1;
    constexpr unsigned int kUnfilterFrame = kClearSelectionFrame + 2;
    if (m_PanelUiSmokeFrames >= kFrames)
        return false;

    const auto fail = [this](const std::string& what)
    {
        if (m_PanelUiSmokeContext)
            ImGui::DestroyContext(m_PanelUiSmokeContext);
        m_PanelUiSmokeContext = nullptr;
        throw std::runtime_error("Panel UI smoke failed: " + what);
    };
    if (!m_PanelUiSmokeContext)
    {
        m_PanelUiSmokeContext = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        m_PanelVisible.fill(true);
        m_SelectedEntity = m_PrototypeMeshEntity;

        // Persistence wiring against a unique temporary fixture (never output/editor): save
        // writes the canonical text, load restores it, a corrupt file shows everything and
        // is left untouched.
        const std::filesystem::path fixture = std::filesystem::temp_directory_path()
            / ("spiral-panel-visibility-"
                + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code ignored;
        std::filesystem::create_directories(fixture, ignored);
        const std::string savedSettingsPath = m_EditorSettingsPath;
        const std::string savedVisibilityPath = m_PanelVisibilityPath;
        m_EditorSettingsPath = (fixture / "engine-settings.spiralsettings").string();
        const auto readFile = [](const std::string& path)
        {
            std::ifstream input(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        };
        const auto allVisible = [this]()
        {
            return std::all_of(m_PanelVisible.begin(), m_PanelVisible.end(), [](bool visible) { return visible; });
        };
        LoadPanelVisibility();
        bool persistenceOk = allVisible() && !std::filesystem::exists(m_PanelVisibilityPath);
        m_PanelVisible[PanelConsole] = false;
        m_PanelVisible[PanelProfiler] = false;
        PersistPanelVisibilityIfChanged();
        const std::string expectedText =
            "SpiralEditorPanels 1\nPanel scene.hierarchy 1\nPanel scene.inspector 1\nPanel scene.viewport 1\n"
            "Panel content.browser 1\nPanel diagnostics.console 0\nPanel diagnostics.profiler 0\nPanel diagnostics.history 1\n";
        persistenceOk = persistenceOk && readFile(m_PanelVisibilityPath) == expectedText;
        m_PanelVisible.fill(true);
        LoadPanelVisibility();
        persistenceOk = persistenceOk && !m_PanelVisible[PanelConsole] && !m_PanelVisible[PanelProfiler]
            && m_PanelVisible[PanelSceneHierarchy] && m_PanelVisible[PanelInspector]
            && m_PanelVisible[PanelViewport] && m_PanelVisible[PanelContentBrowser];
        {
            std::ofstream corrupt(m_PanelVisibilityPath, std::ios::binary | std::ios::trunc);
            corrupt << "SpiralEditorPanels 1\nPanel scene.minimap 0\n";
        }
        const std::string corruptText = readFile(m_PanelVisibilityPath);
        m_PanelVisible[PanelConsole] = false;
        LoadPanelVisibility();
        persistenceOk = persistenceOk && allVisible() && readFile(m_PanelVisibilityPath) == corruptText;
        std::filesystem::remove_all(fixture, ignored);
        m_EditorSettingsPath = savedSettingsPath;
        m_PanelVisibilityPath = savedVisibilityPath;
        m_PanelVisible.fill(true);
        m_PanelVisiblePersisted = m_PanelVisible;
        if (!persistenceOk)
            fail("panel visibility save/load wiring");
    }

    // Frames 0-3 draw everything visible with the prototype selected; the next kPanelCount frames
    // hide one panel each; then one frame clears the selection (the Inspector must keep it empty),
    // one filters the selected row out of the hierarchy while a scroll request is pending, and the
    // last frames show all.
    const unsigned int frame = m_PanelUiSmokeFrames;
    m_PanelVisible.fill(true);
    if (frame >= 4 && frame < 4 + kPanelCount)
        m_PanelVisible[frame - 4] = false;
    if (frame == kClearSelectionFrame)
        m_SelectedEntity = Engine::Entity {};
    if (frame == 3)
        m_HierarchyScrollRequest = true;
    if (frame == kFilterFrame)
    {
        m_SelectedEntity = m_PrototypeMeshEntity;
        m_HierarchyScrollRequest = true;
        std::snprintf(m_HierarchyFilter.data(), m_HierarchyFilter.size(), "no-entity-has-this-name");
    }
    if (frame == kUnfilterFrame)
        m_HierarchyFilter.fill('\0');

    ImGui::NewFrame();
    DrawDockspace();
    DrawSceneHierarchyPanel();
    DrawInspectorPanel();
    DrawViewportPanel();
    DrawConsolePanel();
    DrawProfilerPanel();
    DrawHistoryPanel();
    DrawProjectPanel();
    ImGui::Render();
    ++m_PanelUiSmokeFrames;

    // ImGui asserted on unbalanced stacks and duplicate IDs inside Render. Now the visible
    // state: every panel that was shown is an active window, the hidden one is not.
    static const char* const titles[kPanelCount] = { "Scene Hierarchy", "Inspector", "Viewport",
        "Content Browser", "Console", "Profiler", "History" };
    for (size_t panel = 0; panel < kPanelCount; ++panel)
    {
        const ImGuiWindow* window = ImGui::FindWindowByName(titles[panel]);
        const bool active = window && window->Active;
        const bool shouldBeActive = m_PanelVisible[panel];
        if (active != shouldBeActive)
            fail(std::string(titles[panel]) + (shouldBeActive ? " did not draw" : " drew while hidden"));
    }
    if (frame == 3 && m_HierarchyScrollRequest)
        fail("the hierarchy did not consume its scroll request");
    if (frame == kClearSelectionFrame && m_SelectedEntity)
        fail("the Inspector re-selected an entity after the selection was cleared");
    if (frame == kFilterFrame && m_HierarchyScrollRequest)
        fail("a filtered-out hierarchy row kept a scroll request alive");
    if (frame == 4 + PanelViewport && (m_ViewportImageValid || m_ViewportPickAvailable || m_ViewportHovered))
        fail("a hidden Viewport left picking state behind");
    if (frame == kFrames - 1 && !m_ViewportImageValid)
        fail("the visible Viewport did not publish its image rectangle");

    if (m_PanelUiSmokeFrames == kFrames)
    {
        RunUnsavedChangesSmoke();
        RunRecoverySmoke();
        ImGui::DestroyContext(m_PanelUiSmokeContext);
        m_PanelUiSmokeContext = nullptr;
        m_PanelVisible.fill(true);
        m_PanelVisiblePersisted = m_PanelVisible;
        RunEnvironmentSmoke();
        Engine::Log::Info("PanelUiSmokeV1 frames=", kFrames,
            " panels=hierarchy,inspector,viewport,content,console,profiler,history hidden=each-once"
            " selection=cleared-stays-empty scrollRequest=consumed-or-dropped"
            " persistence=save-load-corrupt-fails-closed result=pass");
        Engine::Application::Get().Close();
    }
    return true;
}

// Runs after the panel UI smoke, in its own ImGui context: the real Inspector, driven only
// through ImGui's input queue, with the atmosphere solve treated once as fast and once as slow.
void EditorLayer::RunEnvironmentSmoke()
{
    using EditorHistory::EditProperty;
    using Environment = Engine::SceneEnvironmentComponent;
    ImGuiContext* const previous = ImGui::GetCurrentContext();
    ImGuiContext* const context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0f, 1600.0f);
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    std::string step = "setup";
    const auto expect = [&step](bool condition, const char* what)
    {
        if (!condition)
            throw std::runtime_error("Environment smoke failed (" + step + "): " + what);
    };
    std::map<EditProperty, ImRect> widgets;
    m_WidgetProbe = [&widgets](EditProperty property, const ImVec2& minimum, const ImVec2& maximum)
    { widgets[property] = ImRect(minimum, maximum); };
    ImGuiWindow* inspector = nullptr;
    const auto frame = [&](int count = 1)
    {
        while (count-- > 0)
        {
            io.DeltaTime = 1.0f; // far apart, so two clicks are never a double click
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(520.0f, 1550.0f));
            DrawInspectorPanel();
            CommitAbandonedEnvironmentEdit();
            EndOfFrameEditGestureFlush();
            ImGui::Render();
            inspector = ImGui::FindWindowByName("Inspector");
        }
    };
    const auto moveTo = [&](ImVec2 position) { io.AddMousePosEvent(position.x, position.y); frame(2); };
    const auto button = [&](bool down) { io.AddMouseButtonEvent(0, down); frame(2); };
    const auto click = [&](ImVec2 position) { moveTo(position); button(true); button(false); };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        frame(2);
        io.AddKeyEvent(key, false);
        frame(2);
    };

    const std::filesystem::path fixture = std::filesystem::temp_directory_path()
        / ("spiral-environment-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    expect(CreateNewProject("Environment Smoke", fixture), "could not create the fixture project");
    const Engine::Entity sky = m_ActiveScene.GetEnvironmentEntity();
    expect(static_cast<bool>(sky), "a new project has no environment");
    m_SelectedEntity = sky;
    frame(3);

    const auto stored = [&](Engine::Entity entity) { return *m_ActiveScene.TryGetEntity(entity)->Environment; };
    const auto rendered = [&] { return m_ActiveScene.ExtractRenderSnapshot(0, {}).Environment; };
    const auto same = [](const Environment& a, const Environment& b)
    {
        return a.SkyEnabled == b.SkyEnabled && a.Turbidity == b.Turbidity && a.GroundColor.X == b.GroundColor.X
            && a.GroundColor.Y == b.GroundColor.Y && a.GroundColor.Z == b.GroundColor.Z
            && a.SunAngularRadiusDegrees == b.SunAngularRadiusDegrees && a.HazeEnabled == b.HazeEnabled
            && a.HazeStrength == b.HazeStrength;
    };
    const auto shown = [&] { return m_HeldEnvironment.value_or(stored(sky)); };
    // The frame of a labelled widget, without its label.
    const auto box = [&](EditProperty property, const char* label)
    {
        expect(widgets.contains(property), "a widget was not drawn");
        ImRect rect = widgets[property];
        rect.Max.x -= ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemInnerSpacing.x;
        return rect;
    };
    const auto at = [](const ImRect& rect, float fraction)
    { return ImVec2(rect.Min.x + rect.GetWidth() * fraction, rect.GetCenter().y); };
    // One gesture must be exactly one undo entry that restores what was there.
    const auto oneEntry = [&](const Environment& before, const Environment& after, size_t depth)
    {
        expect(!same(before, after), "nothing changed");
        expect(!m_HeldEnvironment, "a value is still held");
        expect(same(stored(sky), after), "the value shown is not the value stored");
        expect(same(rendered(), after), "the value shown is not the value rendered");
        expect(History().UndoDepth() == depth + 1, "not exactly one undo entry");
        expect(HasUnsavedChanges(), "the project is not marked unsaved");
        expect(Undo() && same(stored(sky), before) && !HasUnsavedChanges(), "undo did not restore the saved value");
        expect(Redo() && same(stored(sky), after), "redo did not restore the edit");
        expect(SaveProject() && !HasUnsavedChanges(), "save failed");
        m_SelectedEntity = sky; // undo and redo restore the recorded selection
        frame(2);
    };

    for (const bool slow : { false, true })
    {
        m_SlowSkySolveMilliseconds = slow ? -1.0f : 1.0e9f;
        const std::string speed = slow ? "slow " : "fast ";
        const auto drag = [&](const std::string& name, ImVec2 from, ImVec2 to, bool live, bool switchSelection)
        {
            step = speed + name;
            const Environment before = stored(sky);
            const size_t depth = History().UndoDepth();
            moveTo(from);
            button(true);
            moveTo(to);
            const Environment atRelease = shown();
            expect(same(stored(sky), live ? atRelease : before), live ? "did not apply live" : "was not held");
            if (switchSelection)
            {
                m_SelectedEntity = m_PlayerStartEntity;
                frame(2);
            }
            button(false);
            frame(2);
            m_SelectedEntity = sky;
            frame(2);
            oneEntry(before, atRelease, depth);
        };

        const ImRect sun = box(EditProperty::EnvironmentSunRadius, "Sun Size");
        drag("sun drag", at(sun, 0.2f), at(sun, slow ? 0.6f : 0.4f), true, false);
        const ImRect air = box(EditProperty::EnvironmentTurbidity, "Air Turbidity");
        drag("turbidity drag", at(air, 0.3f), at(air, slow ? 0.9f : 0.7f), !slow, false);
        drag("turbidity drag, selection switched", at(air, 0.2f), at(air, 0.5f), !slow, true);

        const ImRect ground = box(EditProperty::EnvironmentGroundColor, "Ground Color");
        const float swatch = ImGui::GetFrameHeight();
        drag("ground number drag", at(ground, 0.1f), ImVec2(at(ground, 0.1f).x + 40.0f, ground.GetCenter().y), !slow, false);
        step = speed + "picker";
        click(ImVec2(ground.Max.x - swatch * 0.5f, ground.GetCenter().y));
        expect(!context->OpenPopupStack.empty(), "the colour picker did not open");
        const ImVec2 popup = context->OpenPopupStack.back().Window->Pos;
        const float offset = slow ? 20.0f : 0.0f;
        drag("picker drag", ImVec2(popup.x + 30.0f, popup.y + 60.0f + offset),
            ImVec2(popup.x + 90.0f, popup.y + 90.0f + offset), !slow, false);
        expect(!context->OpenPopupStack.empty(), "the colour picker closed during a drag");
        drag("second picker drag", ImVec2(popup.x + 100.0f, popup.y + 100.0f),
            ImVec2(popup.x + 60.0f, popup.y + 50.0f + offset), !slow, false);
        click(ImVec2(900.0f, 1500.0f));
        expect(context->OpenPopupStack.empty(), "the colour picker did not close");

        // Ctrl+click turns a slider into a text field.
        const auto type = [&](const char* text)
        {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            frame(2);
            click(at(air, 0.5f));
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame(2);
            io.AddInputCharactersUTF8(text);
            frame(3);
        };
        const auto typed = [&](const char* name, const char* text, float value, const std::function<void()>& leave)
        {
            step = speed + name;
            const Environment before = stored(sky);
            const size_t depth = History().UndoDepth();
            type(text);
            leave();
            frame(3);
            m_SelectedEntity = sky;
            frame(2);
            Environment after = before;
            after.Turbidity = value;
            oneEntry(before, after, depth);
        };
        typed("typed, Enter", slow ? "2" : "7", slow ? 2.0f : 7.0f, [&] { press(ImGuiKey_Enter); });
        typed("typed, clicked away", slow ? "3" : "8", slow ? 3.0f : 8.0f, [&] { click(ImVec2(400.0f, 1500.0f)); });
        typed("typed, selection switched", slow ? "4" : "6", slow ? 4.0f : 6.0f,
            [&] { m_SelectedEntity = m_PlayerStartEntity; });
        expect(!m_ActiveScene.TryGetEntity(m_PlayerStartEntity)->Environment, "the value reached another entity");

        step = speed + "typed, then another checkbox";
        const Environment before = stored(sky);
        const size_t depth = History().UndoDepth();
        type("5");
        click(ImVec2(widgets[EditProperty::EnvironmentHaze].Min.x + swatch * 0.5f,
            widgets[EditProperty::EnvironmentHaze].GetCenter().y));
        frame(3);
        expect(stored(sky).Turbidity == 5.0f && stored(sky).HazeEnabled != before.HazeEnabled,
            "the typed value or the click was lost");
        expect(History().UndoDepth() > depth && History().UndoDepth() <= depth + 2, "wrong number of undo entries");
        while (History().UndoDepth() > depth)
            expect(Undo(), "undo failed");
        expect(same(stored(sky), before), "undo did not restore both");
        m_SelectedEntity = sky;
        frame(2);
    }

    step = "add component";
    m_SlowSkySolveMilliseconds = 1.0e9f;
    expect(SaveProject(), "save failed");
    CreateSceneEntity();
    const Engine::Entity second = m_SelectedEntity;
    expect(second != sky && !m_ActiveScene.TryGetEntity(second)->Environment, "no empty entity to add to");
    frame(3);
    const size_t depth = History().UndoDepth();
    // Add Component is the last, full-width item of the Inspector.
    click(ImVec2(inspector->Pos.x + 100.0f, inspector->DC.CursorMaxPos.y - ImGui::GetFrameHeight() * 0.5f));
    expect(!context->OpenPopupStack.empty(), "the Add Component menu did not open");
    const ImGuiWindow* menu = context->OpenPopupStack.back().Window;
    // Third of Camera, Light, Scene Environment, Mesh Renderer on an empty entity.
    click(ImVec2(menu->Pos.x + 30.0f, menu->Pos.y + ImGui::GetStyle().WindowPadding.y
        + ImGui::GetTextLineHeightWithSpacing() * 2.0f + ImGui::GetTextLineHeight() * 0.5f));
    expect(m_ActiveScene.TryGetEntity(second)->Environment.has_value() && History().UndoDepth() == depth + 1,
        "Scene Environment was not added as one entry");
    expect(HasUnsavedChanges(), "adding a component is not marked unsaved");
    expect(Undo() && !m_ActiveScene.TryGetEntity(second)->Environment && Redo(), "undo of the added component");

    step = "second environment";
    frame(3);
    const Environment first = stored(sky);
    const ImRect sun = box(EditProperty::EnvironmentSunRadius, "Sun Size");
    click(at(sun, 0.8f));
    expect(stored(second).SunAngularRadiusDegrees > 3.0f && same(stored(sky), first) && same(rendered(), first),
        "the second environment changed the first or the rendered sky");

    step = "delete and save";
    m_SelectedEntity = sky;
    const Environment other = stored(second);
    expect(DeleteSelectedEntity() && same(rendered(), other), "deleting the first did not hand the sky over");
    expect(Undo() && same(rendered(), first), "undo of the delete");
    expect(SaveProject() && LoadProject() && same(rendered(), first) && same(stored(second), other),
        "the environments did not come back from disk");

    m_WidgetProbe = nullptr;
    m_HeldEnvironment.reset();
    m_SlowSkySolveMilliseconds = 50.0f;
    ImGui::SetCurrentContext(previous);
    ImGui::DestroyContext(context);
    std::error_code ignored;
    std::filesystem::remove_all(fixture, ignored);
    Engine::Log::Info("EnvironmentUiSmokeV1 speeds=fast,slow drags=sun,turbidity,ground,picker typed=enter,click,selection"
        " addComponent=ok second=isolated delete=undone reload=ok result=pass");
}
