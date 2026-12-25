// The recovery copy, the unreadable project and Save Project As, driven through the real
// dialogs in the panel UI smoke's private ImGui context; and the frame driver that
// Scripts/TestEditorRecovery.ps1 kills and starts again.
#include "EditorLayer.h"

#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Core/PathText.h"
#include "Engine/Events/ApplicationEvent.h"

#include <imgui.h>
#include <imgui_internal.h>

#ifdef _WIN32
#include <share.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    std::string ReadAll(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    // Every file below a folder with its bytes: the independent view of "nothing changed".
    std::map<std::string, std::string> ReadTree(const fs::path& root)
    {
        std::map<std::string, std::string> files;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                files[Engine::PathToUtf8(entry.path().lexically_relative(root))] = ReadAll(entry.path());
        return files;
    }

    size_t CountCopies(const fs::path& root)
    {
        size_t count = 0;
        for (const auto& [name, bytes] : ReadTree(root))
            count += name.ends_with(".spiralrecovery") ? 1 : 0;
        return count;
    }
}

void EditorLayer::RunRecoverySmoke()
{
    const auto expect = [](bool condition, const std::string& what)
    {
        if (!condition)
            throw std::runtime_error("Recovery smoke failed: " + what);
    };
    ImGuiIO& io = ImGui::GetIO();
    const auto frame = [this]
    {
        ImGui::NewFrame();
        DrawUnsavedChangesDialog();
        DrawRecoveryDialog();
        DrawUnreadableProjectDialog();
        DrawSaveAsDialog();
        ImGui::Render();
    };
    const auto press = [&](ImGuiKey key)
    {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
    };
    // A new dialog takes three frames to appear, focus its first control and activate it.
    const auto settle = [&]
    {
        for (int count = 0; count < 3; ++count)
            frame();
    };
    const auto copyDone = [&]
    {
        while (m_SaveAs)
            frame();
    };
    const auto open = [](const char* title)
    {
        const ImGuiWindow* window = ImGui::FindWindowByName(title);
        return window && window->Active && ImGui::GetTopMostPopupModal() == window;
    };
    const auto create = [this](const char* name)
    {
        DiscreteEdit(EditorHistory::MakeCreateLabel(name),
            [this, name] { return static_cast<bool>(m_ActiveScene.CreateEntity(name)); });
    };
    // One due copy, complete on disk.
    const auto copyNow = [this]
    {
        m_RecoveryNow = true;
        UpdateRecovery();
        m_Recovery.Finish();
        UpdateRecovery();
    };

    const fs::path top = fs::weakly_canonical(fs::temp_directory_path())
        / ("spiral-recovery-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path fixture = top; // longer than the 260 characters Windows allows a path without help
    while (fixture.native().size() < 270)
        fixture /= std::string(60, 'd');
    const fs::path copies = fixture / "Recovery";
    // Opened once, so that every comparison below is between opened projects.
    expect(CreateNewProject("Recovery Smoke", fixture) && LoadProject(), "could not create the fixture project");
    const fs::path root = fixture / "Recovery-Smoke";
    const auto savedFiles = ReadTree(root);
    const std::shared_ptr<HistoryState> savedState = CaptureHistorySnapshot();
    const bool attended = m_AttendedRun;
    m_Recovery.SetRoot(copies);
    m_AttendedRun = true; // this smoke answers the questions itself
    m_RecoveryIntervalSeconds = 5;

    copyNow();
    expect(CountCopies(fixture) == 0, "an unchanged project got a copy");

    // Everything that counts as unsaved: entries, a project setting outside the history, and
    // a slider that is still held.
    create("Before The Crash");
    Engine::MaterialAsset* material = nullptr;
    Engine::AssetHandle materialHandle = Engine::kInvalidAssetHandle;
    for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
        if (!material && (material = m_MaterialLibrary.Get(asset.Handle)))
            materialHandle = asset.Handle;
    expect(material && DiscreteEdit(EditorHistory::MakeEditLabel(EditorHistory::EditProperty::MaterialRoughness, material->Name),
        [&]
        {
            material->Roughness = 0.123456789f;
            material->Opacity = 0.25f;
            material->Transmission = 0.75f;
            m_ProjectSceneRendering.AmbientOcclusion = Engine::SceneAmbientOcclusion::High;
            m_ProjectSceneRendering.AmbientOcclusionRadius = 2.5;
            m_ProjectColorPipelineSettings.ExposureMode = Engine::RendererExposureMode::Automatic;
            m_ProjectColorPipelineSettings.ExposureCompensation = -1.25;
            return true;
        }), "the material and the project's picture could not be edited");
    m_ProjectFramePacingPolicy.SmoothTargetFramesPerSecond += 7.0;
    for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
        if (entity.Environment)
        {
            m_HeldEnvironment = *entity.Environment;
            m_HeldEnvironment->Turbidity += 1.0f;
            m_HeldEnvironmentEntity = entity.EntityHandle;
            m_HeldEnvironmentProperty = EditorHistory::EditProperty::EnvironmentTurbidity;
        }
    expect(m_HeldEnvironment.has_value(), "the default scene has no environment");
    copyNow();
    expect(m_RecoveryError.empty() && CountCopies(copies) == 1, "no copy was written: " + m_RecoveryError);
    expect(ReadTree(root) == savedFiles, "writing the copy changed the project's files");
    const double fps = m_ProjectFramePacingPolicy.SmoothTargetFramesPerSecond;
    CommitPendingEdits();
    const std::shared_ptr<HistoryState> lost = CaptureHistorySnapshot();

    // What a crash leaves: the copy of a session whose lock nobody holds.
    fs::path live;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(copies))
        if (entry.path().extension() == ".spiralrecovery")
            live = entry.path();
    const fs::path orphan = live.parent_path() / "ended.spiralrecovery";
    const std::string orphanBytes = ReadAll(live);
    const auto crash = [&]
    {
        std::ofstream(orphan, std::ios::binary) << orphanBytes;
        expect(LoadProject(), "the fixture project did not reopen");
        UpdateRecovery();
        m_Recovery.Finish();
        expect(CountCopies(copies) == 1 && !HasUnsavedChanges(), "reopening kept this session's own copy");
        OfferRecovery();
        settle();
    };
    crash();
    expect(open("Recover Unsaved Work") && m_RecoveryCopies.size() == 1, "the copy was not offered");
    press(ImGuiKey_Escape);
    expect(!open("Recover Unsaved Work") && fs::exists(orphan) && !HasUnsavedChanges(), "Ask Next Time did not keep the copy");
    crash();
    press(ImGuiKey_Enter);
    const auto difference = [&]
    {
        const std::shared_ptr<HistoryState> now = CaptureHistorySnapshot();
        std::string text = m_RecoveryQuestionError;
        HistoryState mixed = *lost;
        mixed.Scene = now->Scene;
        text += EditorHistoryStatesEqual(mixed, *lost) ? "" : " scene";
        mixed = *lost;
        mixed.AssetRegistry = now->AssetRegistry;
        text += EditorHistoryStatesEqual(mixed, *lost) ? "" : " assets";
        mixed = *lost;
        mixed.MaterialLibrary = now->MaterialLibrary;
        text += EditorHistoryStatesEqual(mixed, *lost) ? "" : " materials";
        mixed = *lost;
        mixed.ProjectSceneRendering = now->ProjectSceneRendering;
        mixed.ProjectColorPipelineSettings = now->ProjectColorPipelineSettings;
        text += EditorHistoryStatesEqual(mixed, *lost) ? "" : " settings";
        return text + (open("Recover Unsaved Work") ? " still-open" : "") + (HasUnsavedChanges() ? "" : " not-unsaved")
            + " fps=" + std::to_string(m_ProjectFramePacingPolicy.SmoothTargetFramesPerSecond) + "/" + std::to_string(fps);
    };
    expect(!open("Recover Unsaved Work") && EditorHistoryStatesEqual(*CaptureHistorySnapshot(), *lost)
            && m_MaterialLibrary.Get(materialHandle)->Roughness == 0.123456789f
            && m_MaterialLibrary.Get(materialHandle)->Transmission == 0.75f
            && m_ProjectFramePacingPolicy.SmoothTargetFramesPerSecond == fps,
        "Recover did not bring back everything that was unsaved:" + difference());
    expect(HasUnsavedChanges() && ProjectLabel().back() == '*', "the recovered work is not marked unsaved");
    expect(fs::exists(orphan) && ReadTree(root) == savedFiles, "Recover removed the only copy or wrote to the project");
    copyNow();
    expect(!fs::exists(orphan) && CountCopies(copies) == 1, "the recovered copy was not replaced by a new one");
    expect(Undo() && EditorHistoryStatesEqual(*CaptureHistorySnapshot(), *savedState), "undo did not return to the saved project");
    expect(Redo() && SaveProject(), "the recovered work could not be saved");
    UpdateRecovery();
    m_Recovery.Finish();
    expect(CountCopies(copies) == 0, "Save did not remove the copy");

    crash();
    press(ImGuiKey_Tab);
    press(ImGuiKey_Enter);
    expect(!fs::exists(orphan) && !HasUnsavedChanges(), "Don't Recover did not remove the copy or changed the project");
    OfferRecovery();
    expect(m_RecoveryCopies.empty(), "a declined copy was offered again");

    m_RecoveryIntervalSeconds = 0;
    create("Off");
    copyNow();
    expect(CountCopies(copies) == 0, "Off still wrote a copy");
    m_RecoveryIntervalSeconds = 5;
    copyNow();
    expect(CountCopies(copies) == 1, "turning the copy on again did nothing");

    // Save As: the old project stays as it was saved, the new one is complete, undo still
    // works, and an undone asset never points back into the old project.
    const auto beforeSaveAs = ReadTree(root);
    const size_t entities = m_ActiveScene.GetEntities().size();
    OpenSaveAsDialog(ProjectAction::None);
    settle();
    expect(open("Save Project As"), "Save Project As did not open");
    press(ImGuiKey_Enter);
    copyDone();
    const fs::path copied = fixture / "Recovery-Smoke-Copy";
    expect(!open("Save Project As") && fs::path(m_ProjectPath) == copied / "Recovery-Smoke-Copy.spiralproject"
            && !HasUnsavedChanges() && ReadTree(root) == beforeSaveAs,
        "Save As did not switch to the new project, or touched the old one: open=" + m_ProjectPath
            + (open("Save Project As") ? " still asking " : " ") + (HasUnsavedChanges() ? "unsaved " : "")
            + (ReadTree(root) == beforeSaveAs ? "" : "old files changed ") + m_SaveAsError);
    const auto insideNew = [&]
    {
        for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
            if (asset.Type == Engine::AssetType::Material)
            {
                const fs::path file = ResolveProjectPath(asset.SourcePath, true);
                if (!fs::exists(file) || file.lexically_relative(copied).empty()
                    || *file.lexically_relative(copied).begin() == "..")
                    return false;
            }
        return true;
    };
    expect(insideNew() && LoadProject() == true && m_ActiveScene.GetEntities().size() == entities && insideNew(),
        "the saved copy does not reopen with its own files");
    material = m_MaterialLibrary.Get(materialHandle);
    expect(m_ProjectSceneRendering == lost->ProjectSceneRendering
            && m_ProjectSceneRendering.AmbientOcclusion == Engine::SceneAmbientOcclusion::High
            && m_ProjectColorPipelineSettings == lost->ProjectColorPipelineSettings
            && m_ProjectColorPipelineSettings.ExposureMode == Engine::RendererExposureMode::Automatic
            && m_ProjectFramePacingPolicy.SmoothTargetFramesPerSecond == fps
            && material && material->Opacity == 0.25f && material->Transmission == 0.75f,
        "Save As dropped a project setting or a material value");

    // The same again, with an undo step from before the move and the name already taken.
    create("Undone After Save As");
    const auto replacedFiles = ReadTree(copied);
    const std::string openProject = m_ProjectPath;
    std::string error;
    expect(SaveProjectAs("Second", fixture, error), "a second Save As failed: " + error);
    const auto firstCopy = ReadTree(copied);
    expect(firstCopy == replacedFiles, "Save As changed the project it left");
    expect(Undo() && HasUnsavedChanges() && m_ActiveScene.GetEntities().size() == entities && SaveProject(),
        "undo across Save As failed");
    expect(ReadTree(copied) == firstCopy, "saving after an undo across Save As wrote into the old project");
    OpenSaveAsDialog(ProjectAction::None);
    std::fill(m_SaveAsName.begin(), m_SaveAsName.end(), '\0');
    std::copy_n("Recovery-Smoke-Copy", 19, m_SaveAsName.begin());
    settle();
    press(ImGuiKey_Enter);
    expect(open("Save Project As") && ReadTree(copied) == firstCopy, "Enter replaced an existing project without asking");
    press(ImGuiKey_Escape);
    expect(SaveProjectAs("Recovery Smoke Copy", fixture, error) && m_ProjectPath == openProject, "Replace failed: " + error);
    size_t aside = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(fixture))
        if (Engine::PathToUtf8(entry.path().filename()).starts_with("Recovery-Smoke-Copy (replaced "))
            aside += ReadTree(entry.path()) == firstCopy ? 1 : 0;
    expect(aside == 1, "the replaced project was not kept whole");
    const std::string blocked = Engine::PathToUtf8(fixture / "blocked");
    std::ofstream(blocked) << "a file where the folder should be";
    expect(!SaveProjectAs("New", blocked, error) && !error.empty() && m_ProjectPath == openProject && !HasUnsavedChanges(),
        "a failed Save As changed the open project");

    // Cancel, Escape and closing the window while the copy is half done: everything on the
    // disk is as before, including the project that would have been replaced.
    for (const char* name : { "a.txt", "b.txt", "c.txt", "d.txt" }) // something for the thread to copy
        std::ofstream(copied / name) << name;
    create("Unsaved While Copying");
    const auto untouched = ReadTree(fixture);
    Engine::Application& application = Engine::Application::Get();
    const auto copyHalfway = [&](const char* name)
    {
        OpenSaveAsDialog(ProjectAction::None);
        std::fill(m_SaveAsName.begin(), m_SaveAsName.end(), '\0');
        std::copy_n(name, std::string_view(name).size(), m_SaveAsName.begin());
        settle();
        m_HoldSaveAs = true;
        std::string problem;
        expect(StartSaveAs(m_SaveAsName.data(), m_SaveAsLocation.data(), problem), "the copy did not start: " + problem);
        for (int wait = 0; wait < 10000 && (!SaveAsFiles().second || SaveAsFiles().first < SaveAsFiles().second / 2); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        m_HoldSaveAs = false;
        settle();
        expect(m_SaveAs && open("Save Project As") && ReadTree(fixture) != untouched, "the copy is not under way");
    };
    for (const char* name : { "Cancelled", "Second" })
    {
        copyHalfway(name);
        press(ImGuiKey_Escape);
        copyDone();
        frame();
        expect(!open("Save Project As") && ReadTree(fixture) == untouched && m_ProjectPath == openProject
                && HasUnsavedChanges(),
            std::string("cancelling a copy left something behind: ") + name);
    }
    copyHalfway("Closed");
    application.GetWindow().RequestClose();
    Engine::WindowCloseEvent close;
    application.OnEvent(close);
    expect(!application.GetWindow().ShouldClose(), "the window closed in the middle of a copy");
    copyDone();
    settle();
    expect(open("Unsaved Changes") && ReadTree(fixture) == untouched && m_ProjectPath == openProject,
        "closing the window in the middle of a copy did not cancel it and ask");
    press(ImGuiKey_Escape);
    expect(!application.GetWindow().ShouldClose() && m_PendingAction == ProjectAction::None, "Cancel did not keep the Editor open");
    expect(SaveProject(), "could not save after the cancelled copies");

    {
        // An import that was never saved comes back from the copy, also after somebody saved
        // the project before answering, and stays through undo, a save there, and redo.
        const fs::path model = copied / "Models" / "unsaved.gltf";
        const auto importModel = [&](float width)
        {
            const float positions[9] = { 0, 0, 0, width, 0, 0, 0, 1, 0 };
            fs::create_directories(model.parent_path());
            std::ofstream(model.parent_path() / "unsaved.bin", std::ios::binary)
                .write(reinterpret_cast<const char*>(positions), sizeof(positions));
            std::ofstream(model) << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"buffers":[{"uri":"unsaved.bin","byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}]})";
            return ImportGltfAsset(model);
        };
        const auto width = [this]
        {
            Engine::MeshArtifact artifact;
            std::string problem;
            float widest = 0.0f;
            if (Engine::ResolveMeshArtifact(m_AssetRegistry, m_LastGltfImport.MeshAsset, artifact, problem))
                for (const Engine::MeshArtifactVertex& vertex : artifact.Vertices)
                    widest = std::max(widest, std::abs(vertex.Position[0]));
            return widest;
        };
        expect(importModel(1.0f) && SaveProject() && width() == 1.0f, "the first import failed: " + m_LastGltfImport.Error);
        expect(importModel(2.0f) && HasUnsavedChanges() && width() == 2.0f, "the second import failed: " + m_LastGltfImport.Error);
        copyNow();
        fs::path own;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(copies))
            if (entry.path().extension() == ".spiralrecovery")
                own = entry.path();
        const std::string bytes = ReadAll(own);
        const fs::path left = own.parent_path() / "import.spiralrecovery";
        expect(LoadProject() && width() == 1.0f, "the saved import did not reopen");
        UpdateRecovery();
        m_Recovery.Finish();
        std::ofstream(left, std::ios::binary) << bytes;
        create("Saved Before The Answer");
        expect(SaveProject(), "could not save before the answer");
        OfferRecovery();
        settle();
        expect(open("Recover Unsaved Work"), "the copy with the import was not offered");
        press(ImGuiKey_Enter);
        expect(width() == 2.0f && HasUnsavedChanges(), "the unsaved import did not come back: " + m_RecoveryQuestionError);
        copyNow();
        expect(!fs::exists(left) && Undo() && width() == 1.0f && SaveProject(), "undo did not return to the saved import");
        expect(Redo() && width() == 2.0f && SaveProject(), "a save after undo removed the recovered import");
        // Save As takes the import along that only undo can reach, and saves there keep both.
        expect(SaveProjectAs("Taken Along", fixture, error) && SaveProject() && Undo() && width() == 1.0f
                && SaveProject() && Redo() && width() == 2.0f,
            "after Save As an import that undo or redo goes to was gone: " + error);
        m_ProjectPath = openProject;
        RefreshProjectLocation();
        expect(LoadProject() && width() == 2.0f && !HasUnsavedChanges(), "the recovered import did not reopen");
    }

    // A project whose scene is damaged: nothing is written into it, not even the default
    // material that is missing, and the dialogs lead to a new name.
    const fs::path scene = ResolveProjectPath(m_ScenePath, false);
    std::ofstream(scene, std::ios::trunc) << "damaged";
    fs::remove(ResolveProjectPath((fs::path(m_AssetRegistryPath).parent_path() / "PrototypeDefault.spiralmat").string(), true));
    const auto damaged = ReadTree(copied);
    m_ActiveScene = Engine::Scene("Untitled");
    m_AssetRegistry = {};
    m_MaterialLibrary = {};
    OpenStartupProject();
    MarkProjectSaved();
    create("Kept Under A New Name");
    settle();
    expect(open("Project Could Not Be Opened") && ReadTree(copied) == damaged, "the unreadable project was not reported untouched");
    press(ImGuiKey_Enter);
    settle();
    expect(open("Save Project As"), "the unreadable project did not offer Save As");
    // Its imports are gone too: that must not hold back the rest of the work.
    Engine::AssetMetadata lostImport;
    lostImport.Handle = 0x5EED;
    lostImport.Type = Engine::AssetType::Mesh;
    lostImport.SourcePath = "Lost";
    lostImport.Name = "Lost";
    lostImport.SourcePolicy = Engine::AssetSourcePolicy::ImmutablePackage;
    lostImport.CookedRoot = "Fab/Lost";
    expect(m_AssetRegistry.RegisterAsset(lostImport), "the damaged import could not be set up");
    press(ImGuiKey_Enter);
    copyDone();
    expect(m_UnreadableProjectPath.empty() && !HasUnsavedChanges() && ReadTree(copied) == damaged
            && fs::path(m_ProjectPath).stem() == "Recovery-Smoke-Copy-Recovered" && LoadProject()
            && m_ActiveScene.FindEntityByName("Kept Under A New Name") && !m_AssetRegistry.GetAsset(lostImport.Handle),
        "the unreadable project did not continue under a new name: " + m_SaveAsError);

    UpdateRecovery();
    m_Recovery.Finish();
    expect(CountCopies(copies) == 0, "a copy was left behind");
    m_Recovery.SetRoot({});
    m_AttendedRun = attended;
    std::error_code ignored;
    fs::remove_all(top, ignored);
    Engine::Log::Info("RecoverySmokeV1 offered=yes recover=all-unsaved-and-marked decline=gone later=kept off=none"
        " saveAs=complete-undo-kept replace=asked-old-kept unreadable=untouched-renamed result=pass");
}

// Save Project As leaves nothing behind. Runs on a copy of a project that already holds an
// imported package (Scripts/TestEditorSaveAs.ps1): a model with its own buffer and image,
// an edited material and a file the engine does not know are added, the copy is made, the
// original is renamed away and the copy is opened, reimported and saved.
// One Editor of Scripts/TestEditorSaveAs.ps1, which kills, minimises and closes it:
// saveas-sweep, saveas-once:<location>, saveas-hold:<location> (the copy waits half way),
// saveas-window:<location> (until <location>/release exists) and saveas-unsaved:<location>.
void EditorLayer::RunSaveAsProcessTest()
{
    const std::string test = std::exchange(m_RecoveryTest, {});
    const size_t colon = test.find(':');
    const std::string mode = test.substr(0, colon);
    const fs::path location = colon == std::string::npos ? fs::path() : fs::path(test.substr(colon + 1));
    std::string error;
    if (mode == "saveas-sweep" || mode == "saveas-once")
    {
        if (m_PartialCopySweep.joinable())
            m_PartialCopySweep.join();
        const bool passed = mode == "saveas-sweep" || SaveProjectAs("Copy", location, error);
        Engine::Log::Info("SaveAsProcessTestV1 ", mode, passed ? " result=pass " : " result=fail ", error);
        m_DiscardOnExit = true;
        Engine::Application::Get().Close();
        return;
    }
    if (mode == "saveas-unsaved")
    {
        DiscreteEdit(EditorHistory::MakeCreateLabel("Unsaved"),
            [this] { return static_cast<bool>(m_ActiveScene.CreateEntity("Unsaved")); });
    }
    m_HoldSaveAs = true;
    if (mode != "saveas-hold")
        m_SaveAsRelease = location / "release";
    const bool started = StartSaveAs("Copy", location, error);
    for (int wait = 0; started && wait < 30000 && (!SaveAsFiles().second || SaveAsFiles().first < SaveAsFiles().second / 2); ++wait)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Engine::Log::Info("SaveAsProcessTestV1 ", mode, started ? " holding " : " result=fail ", error);
}

void EditorLayer::RunSaveAsTest(const std::filesystem::path& location)
{
    const auto expect = [](bool condition, const std::string& what)
    {
        if (!condition)
            throw std::runtime_error("Save As test failed: " + what);
    };
    const auto write = [](const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    const fs::path original = m_ProjectRoot;
    const fs::path models = original / "Models";
    const unsigned char png[] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0x1F, 0x15, 0xC4, 0x89, 0, 0, 0, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0, 1, 0, 0, 5, 0, 1, 0x0D, 0x0A, 0x2D, 0xB4, 0, 0, 0, 0, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42,
        0x60, 0x82 };
    float positions[9] = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
    const auto writeBin = [&](const fs::path& folder)
    {
        write(folder / "triangle.bin", { reinterpret_cast<const char*>(positions), sizeof(positions) });
    };
    writeBin(models);
    write(models / "textures/dot.png", { reinterpret_cast<const char*>(png), sizeof(png) });
    write(models / "triangle.gltf", R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"buffers":[{"uri":"triangle.bin","byteLength":36}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteLength":24}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}],
"images":[{"uri":"textures/dot.png"}],"textures":[{"source":0}],
"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}]})");
    expect(ImportGltfAsset(models / "triangle.gltf") && m_LastGltfImport.Note.empty(), "the model did not import");
    const Engine::AssetHandle mesh = m_LastGltfImport.MeshAsset;
    const auto cooked = [&]
    {
        return Engine::GetCookedMeshArtifactPath(mesh, m_AssetRegistry.GetAsset(mesh)->CookedRoot,
            m_AssetRegistry.GetCookedArtifactBasePath());
    };
    const auto materials = FindImportedMaterials(mesh);
    expect(!materials.empty() && m_MaterialLibrary.Get(materials.front()), "the model has no material");
    m_MaterialLibrary.Get(materials.front())->Roughness = 0.125f;
    write(original / "Notes/LICENSE.txt", "licence the engine does not know about");
    write(original / ".fab-staging/half.bin", "temporary");
    expect(SaveMaterialAsset(materials.front()) && SaveProject(), "the original did not save");
    // Imported again with another shape and not saved: Save As takes what is open.
    positions[3] = 3.0f;
    writeBin(models);
    expect(ImportGltfAsset(models / "triangle.gltf") && HasUnsavedChanges(), "the unsaved import failed");
    const fs::path unfinished = (m_AssetRegistry.GetCookedArtifactBasePath() / "imports/.staging-7/half.bin").lexically_relative(original);
    write(original / unfinished, "an import another Editor has not finished");

    // Everything that makes the project look the way it does.
    const auto describe = [this]
    {
        std::map<Engine::AssetHandle, std::string> assets;
        size_t packaged = 0;
        for (const Engine::AssetMetadata& asset : m_AssetRegistry.GetAssets())
        {
            std::string& text = assets[asset.Handle];
            text = asset.Name + "|" + asset.CookedRoot;
            packaged += asset.SourcePolicy == Engine::AssetSourcePolicy::ImmutablePackage;
            if (const Engine::MaterialAsset* material = m_MaterialLibrary.Get(asset.Handle))
                text += "|roughness=" + std::to_string(material->Roughness)
                    + "|base=" + std::to_string(material->Textures.BaseColor);
            if (!asset.CookedRoot.empty())
            {
                const fs::path package = m_AssetRegistry.GetCookedArtifactBasePath() / asset.CookedRoot;
                for (const auto& [name, bytes] : ReadTree(package))
                    text += "|" + name + ":" + std::to_string(std::hash<std::string> {}(bytes));
            }
        }
        std::string entities;
        for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
            entities += entity.Name + ";";
        return std::tuple { assets, entities, packaged };
    };
    const auto before = describe();
    expect(std::get<2>(before) > 0, "the project holds no imported package");
    const auto shape = [&]
    {
        Engine::MeshArtifact artifact;
        std::string problem;
        std::vector<float> points;
        if (Engine::LoadMeshArtifact(cooked(), artifact, problem))
            for (const Engine::MeshArtifactVertex& vertex : artifact.Vertices)
                points.insert(points.end(), std::begin(vertex.Position), std::end(vertex.Position));
        return points;
    };
    const std::vector<float> cookedShape = shape();
    expect(cookedShape.size() == 9 && fs::exists(original / unfinished), "the model was not cooked");
    const auto originalFiles = ReadTree(original);
    std::string error;
    expect(SaveProjectAs("Copy", location, error), "Save As failed: " + error);
    const fs::path copy = m_ProjectRoot;
    expect(ReadTree(original) == originalFiles, "Save As changed the original");
    for (const char* name : { "Models/triangle.gltf", "Models/triangle.bin", "Models/textures/dot.png", "Notes/LICENSE.txt" })
        expect(fs::is_regular_file(copy / name) && ReadAll(copy / name) == ReadAll(original / name),
            std::string("left behind: ") + name);
    expect(!fs::exists(copy / ".fab-staging") && !fs::exists(copy / ".spiral-commit.lock")
        && !fs::exists((copy / unfinished).parent_path()), "temporary files were copied");

#ifdef _WIN32
    {
        // A file that cannot be read stops the copy, and nothing changes.
        const auto copyFiles = ReadTree(copy);
        std::FILE* held = _wfsopen((copy / "Notes/LICENSE.txt").c_str(), L"rb", _SH_DENYRW);
        const bool saved = SaveProjectAs("Second", location, error);
        std::fclose(held);
        size_t left = 0;
        for (const fs::directory_entry& entry : fs::directory_iterator(location))
            left += entry.path().filename().string().find("Second") != std::string::npos;
        expect(!saved && !error.empty() && left == 0 && m_ProjectRoot == copy && ReadTree(copy) == copyFiles,
            "a failed copy left something behind: " + error);
    }
#endif
    {
        // The last step fails after a large copy: the main thread hands the removal to a thread.
        const auto copyFiles = ReadTree(copy);
        for (int index = 0; index < 64; ++index)
            write(copy / "Large" / std::to_string(index), std::string(1 << 20, 'x'));
        m_HoldSaveAs = true;
        expect(StartSaveAs("Third", location, error), "the large copy did not start: " + error);
        write(location / "Third" / "foreign.txt", "made while copying");
        m_HoldSaveAs = false;
        WaitForSaveAsThread();
        std::optional<bool> saved = FinishSaveAs(error);
        expect(!saved && m_SaveAs, "the large partial copy was removed on the main thread");
        while (!saved)
        {
            WaitForSaveAsThread();
            saved = FinishSaveAs(error);
        }
        size_t left = 0;
        for (const fs::directory_entry& entry : fs::directory_iterator(location))
            left += entry.path().filename().string().find(".saving-") != std::string::npos;
        expect(!*saved && !error.empty() && left == 0 && fs::is_regular_file(location / "Third" / "foreign.txt")
            && m_ProjectRoot == copy, "a failed last step left something behind: " + error);
        fs::remove_all(copy / "Large");
        expect(ReadTree(copy) == copyFiles, "a failed last step changed the open project");
    }
    fs::path away = original;
    away += ".moved";
    fs::rename(original, away);
    // Before opening, which would import a missing model again from its source.
    expect(shape() == cookedShape, "the copy came without the files of its model");
    expect(LoadProject(), "the copy does not open");
    expect(describe() == before && shape() == cookedShape, "the copy does not look like the original");
    // Someone cleaned the cooked files away: they are made again from the copy's own source.
    m_HeldImports.clear();
    fs::remove_all(m_AssetRegistry.GetCookedArtifactBasePath() / "imports");
    expect(shape().empty() && LoadProject() && shape() == cookedShape, "the model was not cooked again from the copy's files");

    positions[3] = 2.0f;
    writeBin(copy / "Models");
    const size_t assetCount = m_AssetRegistry.GetAssets().size();
    expect(ImportGltfAsset(copy / "Models/triangle.gltf"), "reimport in the copy failed");
    expect(m_LastGltfImport.MeshAsset == mesh && m_AssetRegistry.GetAssets().size() == assetCount
        && shape() != cookedShape, "reimport did not update the same model");
    expect(m_MaterialLibrary.Get(materials.front())->Roughness == 0.125f, "reimport lost the material edit");
    expect(SaveProject() && LoadProject(), "the copy does not save");
    expect(!fs::exists(original), "something was written where the original was");

    // Save As does not walk into a linked folder, but it takes the imports that lie there.
    const auto linkedShape = shape();
    const fs::path assets = m_AssetRegistry.GetCookedArtifactBasePath();
    m_HeldImports.clear();
    fs::rename(assets, location / "Elsewhere");
    std::error_code linkError;
    fs::create_directory_symlink(location / "Elsewhere", assets, linkError);
    if (!linkError)
        expect(SaveProjectAs("Linked", location, error) && shape() == linkedShape && LoadProject() && shape() == linkedShape,
            "the imports in a linked folder were left behind: " + error);
    Engine::Log::Info("SaveAsTestV1 linkedFolder=", linkError ? "skipped: this user may not make links" : "pass");
    Engine::Log::Info("SaveAsTestV1 result=pass");
}

// Runs inside a real background window. "edit:<entities>" fills the scene, then changes one
// entity every ten frames until the process is killed; "accept", "decline" and "expect-none"
// answer the question the next start asks.
void EditorLayer::RunRecoveryTestFrame()
{
    if (m_RecoveryTest.empty() || m_FrameCounter < 5)
        return;
    if (m_RecoveryTest.starts_with("save-as:") || m_RecoveryTest.starts_with("saveas-"))
        return; // runs from OnUpdate
    const auto now = std::chrono::steady_clock::now();
    const double frameMs = m_RecoveryTestFrame.time_since_epoch().count() == 0 ? 0.0
        : std::chrono::duration<double, std::milli>(now - m_RecoveryTestFrame).count();
    m_RecoveryTestFrame = now;
    // "save-as-dialog" and "save-as-half" hold still for a picture; "save-as-measure" logs
    // the longest frame while idle, around the dialog and around the copy.
    if (m_RecoveryTest.starts_with("save-as-"))
    {
        const bool measure = m_RecoveryTest == "save-as-measure";
        const int frame = static_cast<int>(m_FrameCounter);
        static int opened = 0, started = 0, ended = 0;
        static double worst = 0.0;
        static std::chrono::steady_clock::time_point begin;
        const auto report = [&](const char* phase)
        {
            Engine::Log::Info("SaveAsFrameV1 phase=", phase, " longestMs=", worst);
            worst = 0.0;
        };
        worst = std::max(worst, frameMs);
        if (frame == 60)
            worst = 0.0; // start-up
        if (frame == 360)
        {
            report("idle");
            OpenSaveAsDialog(ProjectAction::None);
            opened = frame;
        }
        else if (opened && !started && !m_SaveAsListing && frame > opened + 60 && m_RecoveryTest != "save-as-dialog")
        {
            report("dialog");
            m_HoldSaveAs = m_RecoveryTest == "save-as-half";
            std::string error;
            begin = now;
            if (!StartSaveAs(m_SaveAsName.data(), m_SaveAsLocation.data(), error))
                Engine::Log::Error("SaveAsFrameV1 failed: ", error);
            started = frame;
        }
        else if (started && !ended && !m_SaveAs)
            ended = frame;
        if (measure && ended && frame == ended + 10)
        {
            report("copy");
            Engine::Log::Info("SaveAsFrameV1 copySeconds=", std::chrono::duration<double>(now - begin).count(),
                " frames=", ended - started, " project=", m_ProjectPath);
            m_RecoveryTest.clear();
            m_DiscardOnExit = true;
            Engine::Application::Get().Close();
        }
        return;
    }
    const auto finish = [this](const char* result)
    {
        size_t counter = 0;
        for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
            if (entity.Name.starts_with("Counter "))
                counter = std::strtoull(entity.Name.c_str() + 8, nullptr, 10);
        Engine::Log::Info("RecoveryTestV1 answer=", result, " counter=", counter,
            " entities=", m_ActiveScene.GetEntities().size(), " unsaved=", HasUnsavedChanges() ? "yes" : "no");
        m_RecoveryTest.clear();
        m_DiscardOnExit = true;
        Engine::Application::Get().Close();
    };

    if (m_RecoveryTest.starts_with("edit:"))
    {
        static Engine::Entity counter;
        static bool edited = false;
        if (!edited && frameMs > 0.0 && m_RecoveryTestEdits > 1)
        {
            double& longest = m_Recovery.Busy() ? m_RecoveryTestBusyFrame : m_RecoveryTestIdleFrame;
            longest = std::max(longest, frameMs);
        }
        edited = false;
        if (m_RecoveryLastTime != 0 && m_RecoveryLast.Bytes != 0 && !m_Recovery.Busy())
        {
            Engine::Log::Info("RecoveryTestV1 write bytes=", m_RecoveryLast.Bytes, " unchanged=", m_RecoveryLast.Unchanged,
                " mainThreadMs=", m_RecoveryMainThreadMilliseconds, " serializeMs=", m_RecoveryLast.SerializeMilliseconds,
                " diskMs=", m_RecoveryLast.DiskMilliseconds, " longestFrameWhileWritingMs=", m_RecoveryTestBusyFrame,
                " longestFrameOtherwiseMs=", m_RecoveryTestIdleFrame);
            m_RecoveryLast = {};
            m_RecoveryTestBusyFrame = m_RecoveryTestIdleFrame = 0.0;
        }
        if (m_RecoveryTestStep++ % 10 != 0)
            return;
        edited = true;
        if (m_RecoveryTestEdits++ == 0)
        {
            const int entities = std::atoi(m_RecoveryTest.c_str() + 5);
            DiscreteEdit(EditorHistory::MakeCreateLabel("Test Entities"), [&]
            {
                // Hidden meshes: a full-size record for each, without measuring how they draw.
                Engine::MeshRendererComponent mesh;
                for (const Engine::SceneEntity& entity : m_ActiveScene.GetEntities())
                    if (entity.MeshRenderer)
                        mesh = *entity.MeshRenderer;
                mesh.Visible = false;
                for (int index = 0; index < entities; ++index)
                {
                    const Engine::Entity entity = m_ActiveScene.CreateEntity("Generated " + std::to_string(index));
                    m_ActiveScene.SetEntityWorldPosition(entity, { index * 1.25, 0.0, index / 3.0 });
                    m_ActiveScene.AddMeshRendererComponent(entity, mesh);
                }
                counter = m_ActiveScene.CreateEntity("Counter 0");
                return static_cast<bool>(counter);
            });
            return;
        }
        // Renamed and moved together, so a copy that mixes two moments is noticed.
        const Engine::u64 value = m_RecoveryTestEdits - 1;
        DiscreteEdit(EditorHistory::MakeHistoryLabel("Rename", "Counter", EditorHistory::HistorySource::User), [&]
        {
            m_ActiveScene.TryGetEntity(counter)->Name = "Counter " + std::to_string(value);
            return m_ActiveScene.SetEntityWorldPosition(counter, { static_cast<double>(value), 0.0, 0.0 });
        });
        Engine::Log::Info("RecoveryTestV1 edit=", value, " unixMs=", std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        return;
    }

    const bool asked = !m_RecoveryCopies.empty();
    if (m_RecoveryTest == "expect-none")
        return finish(asked ? "asked" : "not-asked");
    if (m_RecoveryTest == "hold")
        return;
    ImGuiIO& io = ImGui::GetIO();
    // Real keys into the real dialog: Tab moves from Recover to Don't Recover.
    const int step = m_RecoveryTestStep++;
    if (step == 0 && !asked)
        return finish("not-asked");
    if (m_RecoveryTest == "decline" && (step == 4 || step == 5))
        io.AddKeyEvent(ImGuiKey_Tab, step == 4);
    if (step == 8 || step == 9)
        io.AddKeyEvent(ImGuiKey_Enter, step == 8);
    if (step == 14)
    {
        const bool unsaved = HasUnsavedChanges();
        Engine::Log::Info("RecoveryTestV1 beforeSave=", unsaved ? "unsaved" : "saved", " closed=", asked ? "no" : "yes");
        if (m_RecoveryTest == "accept" && !SaveProject())
            throw std::runtime_error("Recovery test could not save the recovered project");
        finish(m_RecoveryTest == "accept" ? "accepted" : "declined");
    }
}
