#include "RecoveryCopyTests.h"

#include "RecoveryCopy.h"
#include "TestSupport.h"

#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/PathText.h"
#include "Engine/Core/Sha256.h"

#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <Windows.h>
#endif

// Failure hypotheses: a copy that loses or mixes state, a damaged or foreign copy that is
// taken for a good one, a failed write that destroys the copy before it, and a copy of an
// Editor that still runs being offered or removed. Oracles: field values written by hand,
// EditorHistoryStatesEqual, and the bytes on disk. Not claimed: a real power cut (nothing
// here cuts power) and a really full disk (a refused write takes the same path).
namespace
{
    namespace fs = std::filesystem;
    using namespace EditorRecovery;

    struct Fixture
    {
        const char* Name;
        fs::path Root = fs::weakly_canonical(fs::temp_directory_path())
            / ("spiral-recovery-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::path Project = Root / "Game" / "Game.spiralproject";
        bool Ok = true;

        ~Fixture()
        {
            std::error_code ignored;
            fs::remove_all(Root, ignored);
        }

        void Expect(bool condition, const std::string& what)
        {
            if (!condition)
            {
                std::cerr << "Recovery copy test failed [" << Name << "]: " << what << '\n';
                Ok = false;
            }
        }

        // The copy files of the project, without the lock files.
        std::vector<fs::path> Files() const
        {
            std::vector<fs::path> files;
            if (fs::exists(Root / "Copies"))
                for (const fs::directory_entry& entry : fs::recursive_directory_iterator(Root / "Copies"))
                    if (entry.is_regular_file() && entry.path().extension() != ".lock")
                        files.push_back(entry.path());
            return files;
        }
    };

    std::string ReadAll(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    void WriteAll(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
    }

    // A new scene already holds its Main Camera, so the copy has one entity more than this.
    Content MakeContent(const fs::path& project, int entities = 3)
    {
        auto state = std::make_shared<EditorHistoryState>();
        state->Scene = Engine::Scene("Level \"One\"");
        for (int index = 0; index < entities; ++index)
        {
            const Engine::Entity entity = state->Scene.CreateEntity("Rock " + std::to_string(index));
            state->Scene.SetEntityWorldPosition(entity, { 0.1 + index, -2.0 / 3.0, 1.0e7 + index });
        }
        const Engine::AssetHandle material = state->AssetRegistry.RegisterAsset(
            Engine::AssetType::Material, "Assets/Rust.spiralmat", "Rust");
        Engine::MaterialAsset rust;
        rust.Name = "Rust";
        rust.Roughness = 0.123456789f;
        rust.Opacity = 0.25f;
        rust.Transmission = 0.75f;
        state->MaterialLibrary.Set(material, rust);

        Content content;
        content.ProjectPath = project;
        content.Manifest.ScenePath = "Scenes/Main.spiral";
        content.Manifest.AssetRegistryPath = "Assets/assets.spiralassets";
        content.Manifest.FramePacingPolicy.SmoothTargetFramesPerSecond = 93.0;
        content.Manifest.SceneRendering.AmbientOcclusion = Engine::SceneAmbientOcclusion::High;
        content.Manifest.SceneRendering.AmbientOcclusionRadius = 2.5;
        content.Manifest.SceneRendering.AmbientOcclusionStrength = 1.75;
        content.Manifest.ColorPipelineSettings.ExposureMode = Engine::RendererExposureMode::Automatic;
        content.Manifest.ColorPipelineSettings.ExposureCompensation = -1.25;
        content.State = std::move(state);
        content.Edits = { "Move \"Rock\"", "Create Rock" };
        content.EditCount = 9;
        content.UnixSeconds = 1766600000;
        return content;
    }

    WriteResult WriteAndWait(Store& store, Content content)
    {
        store.Write(std::move(content));
        store.Finish();
        return store.TakeResult().value_or(WriteResult { "no result" });
    }

    // What an ended Editor leaves behind: its copy, and no lock anyone holds.
    void EndAbruptly(const fs::path& file, const char* session = "ended")
    {
        WriteAll(file.parent_path() / (std::string(session) + ".spiralrecovery"), ReadAll(file));
        // After a power cut the lock file itself is still there.
        WriteAll(file.parent_path() / (std::string(session) + ".lock"), "");
    }
}

namespace SpiralTests
{
    bool TestRecoveryCopyRestoresEverythingUnsaved()
    {
        Fixture test { "restore" };
        Store store;
        store.SetRoot(test.Root / "Copies");
        Content content = MakeContent(test.Project);
        const std::shared_ptr<const EditorHistoryState> written = content.State;
        // A rename and a roughness that are still being edited, on top of the recorded state.
        content.EditedEntity = written->Scene.GetEntities()[2];
        content.EditedEntity->Name = "Half typed";
        const Engine::AssetHandle rust = written->AssetRegistry.GetAssets().front().Handle;
        content.EditedMaterial.emplace(rust, *written->MaterialLibrary.Get(rust));
        content.EditedMaterial->second.Metallic = 0.75f;
        test.Expect(WriteAndWait(store, content).Error.empty(), "the copy was not written");
        test.Expect(store.Find(test.Project).Copies.empty(), "a running Editor's copy was offered");
        test.Expect(test.Files().size() == 1, "not exactly one copy");

        EndAbruptly(test.Files().front());
        FindResult found = store.Find(test.Project);
        test.Expect(found.Copies.size() == 1 && found.Notes.empty(), "the ended Editor's copy was not found");
        if (found.Copies.size() == 1)
        {
            const Copy& copy = found.Copies.front();
            const std::vector<Engine::SceneEntity>& entities = copy.Scene.GetEntities();
            test.Expect(copy.UnixSeconds == 1766600000 && copy.EditCount == 9 && copy.EntityCount == 4
                    && copy.Edits == std::vector<std::string> { "Move \"Rock\"", "Create Rock" },
                "the description differs: time " + std::to_string(copy.UnixSeconds) + " edits " + std::to_string(copy.EditCount)
                    + " entities " + std::to_string(copy.EntityCount) + " names " + std::to_string(copy.Edits.size()));
            test.Expect(copy.Manifest.FramePacingPolicy.SmoothTargetFramesPerSecond == 93.0
                    && copy.Manifest.SceneRendering == content.Manifest.SceneRendering
                    && copy.Manifest.ColorPipelineSettings == content.Manifest.ColorPipelineSettings, "a project setting differs");
            test.Expect(copy.Scene.GetName() == "Level \"One\"" && entities.size() == 4 && entities[1].Name == "Rock 0"
                    && entities[2].Name == "Half typed" && entities[3].Name == "Rock 2", "the scene differs: " + copy.Scene.GetName() + ", "
                    + std::to_string(entities.size()) + " entities, second " + (entities.size() > 1 ? entities[1].Name : ""));
            test.Expect(copy.Materials.size() == 1 && copy.Materials[0].first == rust
                    && copy.Materials[0].second.Roughness == 0.123456789f && copy.Materials[0].second.Metallic == 0.75f
                    && copy.Materials[0].second.Opacity == 0.25f && copy.Materials[0].second.Transmission == 0.75f,
                "the material differs");
            EditorHistoryState expected = *written;
            expected.Scene.TryGetEntity(content.EditedEntity->EntityHandle)->Name = "Half typed";
            expected.MaterialLibrary.Set(rust, content.EditedMaterial->second);
            EditorHistoryState restored = expected;
            restored.Scene = copy.Scene;
            restored.AssetRegistry = copy.Registry;
            restored.AssetRegistry.SetCookedArtifactBasePath(expected.AssetRegistry.GetCookedArtifactBasePath());
            expected.AssetRegistry.SetCookedArtifactBasePath(restored.AssetRegistry.GetCookedArtifactBasePath());
            restored.MaterialLibrary.Set(rust, copy.Materials[0].second);
            test.Expect(EditorHistoryStatesEqual(restored, expected), "the restored state is not equal as a whole");
            for (size_t index = 0; index < entities.size(); ++index)
                test.Expect(entities[index].Transform.GetPosition().Local.X
                        == expected.Scene.GetEntities()[index].Transform.GetPosition().Local.X
                        && entities[index].Transform.GetPosition().Sector == expected.Scene.GetEntities()[index].Transform.GetPosition().Sector,
                    "a position is not exact");
        }
        // Only project settings changed: the copy says so and holds no scene.
        content = MakeContent(test.Project);
        content.State.reset();
        test.Expect(WriteAndWait(store, content).Error.empty(), "a settings-only copy was not written");
        test.Expect(WriteAndWait(store, content).Unchanged, "the same content was written twice");
        store.Remove();
        store.Finish();
        test.Expect(test.Files().size() == 1, "Remove did not remove exactly this Editor's copy");
        return test.Ok;
    }

    // Numbers too small for a normal float, under the stream locale of another system: a copy that
    // took one for damage would lose the work, and a scene that cannot be read back must not
    // replace the copy before it.
    bool TestRecoveryCopyReadsNumbersTheSameOnEverySystem()
    {
        const ForeignStreamLocale foreign;
        Fixture test { "numbers" };
        Store store;
        store.SetRoot(test.Root / "Copies");
        Content content = MakeContent(test.Project);
        auto state = std::make_shared<EditorHistoryState>(*content.State);
        const Engine::Entity rock = state->Scene.GetEntities()[1].EntityHandle;
        Engine::LightComponent light;
        light.Color = { 1e-39f, 0.5f, 1.0f };
        light.PhotometricValue = 1e-310;
        test.Expect(state->Scene.AddLightComponent(rock, light) != nullptr, "the light is not valid");
        const Engine::AssetHandle rust = state->AssetRegistry.GetAssets().front().Handle;
        state->MaterialLibrary.Get(rust)->Metallic = 1e-39f;
        content.State = state;
        content.Manifest.ColorPipelineSettings.ExposureCompensation = 1e-310;
        test.Expect(WriteAndWait(store, content).Error.empty(), "the copy was not written");
        if (!test.Ok)
            return false;
        const std::string good = ReadAll(test.Files().front());

        auto unreadable = std::make_shared<EditorHistoryState>(*state);
        unreadable->Scene.TryGetEntity(rock)->Name.assign(2u << 20, 'x');
        Content refused = content;
        refused.State = unreadable;
        test.Expect(!WriteAndWait(store, refused).Error.empty() && ReadAll(test.Files().front()) == good,
            "a scene that does not load back replaced the good copy");

        EndAbruptly(test.Files().front());
        const FindResult found = store.Find(test.Project);
        test.Expect(found.Copies.size() == 1 && found.Notes.empty(),
            "the copy was not offered: " + (found.Notes.empty() ? "" : found.Notes.front()));
        if (found.Copies.size() == 1)
        {
            const Copy& copy = found.Copies.front();
            const std::optional<Engine::LightComponent>& read = copy.Scene.TryGetEntity(rock)->Light;
            test.Expect(read && read->Color.X == 1e-39f && read->PhotometricValue == 1e-310, "the light differs");
            test.Expect(copy.Materials.size() == 1 && copy.Materials[0].second.Metallic == 1e-39f, "the material differs");
            test.Expect(copy.Manifest.ColorPipelineSettings == content.Manifest.ColorPipelineSettings, "the exposure differs");
        }
        return test.Ok;
    }

    // A copy written before ambient occlusion and see-through materials existed, and a copy and a
    // project whose paths are longer than Windows allows by default.
    bool TestRecoveryCopyOpensEarlierFormatsAndLongPaths()
    {
        Fixture test { "earlier formats" };
        Content content = MakeContent(test.Project);
        content.Manifest.SceneRendering = {};
        auto state = std::make_shared<EditorHistoryState>(*content.State);
        const Engine::AssetHandle rust = state->AssetRegistry.GetAssets().front().Handle;
        Engine::MaterialAsset solid = *state->MaterialLibrary.Get(rust);
        solid.Opacity = 1.0f;
        solid.Transmission = 0.0f;
        state->MaterialLibrary.Set(rust, solid);
        content.State = state;
        std::string bytes;
        test.Expect(Serialize(content, bytes), "could not serialize");
        const size_t part = bytes.find("Part Manifest "), text = bytes.find('\n', part) + 1;
        const size_t end = bytes.find("Part Registry "), added = bytes.find("SceneAmbientOcclusion ");
        test.Expect(part < text && text < added && added < end
                && bytes.find("Part Material:" + std::to_string(rust)) < bytes.find("SpiralMaterial 2\n"), "the layout of a copy changed");
        std::string manifest = bytes.substr(text, added - text);
        manifest.replace(0, manifest.find('\n'), "SpiralProject 9");
        const size_t body = bytes.find("Project \"");
        const std::string earlier = bytes.substr(body, part - body) + "Part Manifest " + std::to_string(manifest.size()) + '\n'
            + manifest + bytes.substr(end);
        Copy copy;
        test.Expect(Deserialize("SpiralRecovery 1\nChecksum " + Engine::Sha256Builder::HashString(earlier) + '\n' + earlier, copy) == ReadStatus::Ok,
            "a copy with the earlier project and material formats was refused");
        test.Expect(copy.Manifest.SceneRendering == Engine::SceneRenderingSettings {} && copy.HasScene && copy.EntityCount == 4
                && copy.Manifest.ColorPipelineSettings == content.Manifest.ColorPipelineSettings && copy.Materials.size() == 1
                && copy.Materials[0].second.Opacity == 1.0f && copy.Materials[0].second.Transmission == 0.0f,
            "an earlier copy looks different than when it was written");

        const fs::path deep = test.Root / std::string(120, 'a') / std::string(120, 'b');
        const fs::path project = deep / "Game.spiralproject";
        std::string error;
        bool durable = false;
        test.Expect(project.native().size() > 260 && Engine::WriteFileAtomically(project, "first", error, &durable) && durable
                && Engine::WriteFileAtomically(project, "second", error, &durable) && durable && ReadAll(project) == "second",
            "a long path was not replaced durably: " + error);
        Store store;
        store.SetRoot(deep / "Copies");
        test.Expect(WriteAndWait(store, MakeContent(project)).Error.empty(), "a copy below a long path was not written");
        std::vector<fs::path> files;
        if (fs::exists(deep / "Copies"))
            for (const fs::directory_entry& entry : fs::recursive_directory_iterator(deep / "Copies"))
                if (entry.path().extension() == ".spiralrecovery")
                    files.push_back(entry.path());
        test.Expect(files.size() == 1, "not exactly one copy below a long path");
        if (files.size() == 1)
            EndAbruptly(files.front());
        const FindResult found = store.Find(project);
        test.Expect(found.Copies.size() == 1 && found.Copies[0].ProjectPath == project, "the copy below a long path was not found");
        return test.Ok;
    }

    bool TestRecoveryCopyRejectsDamageAndForeignCopies()
    {
        Fixture test { "damage" };
        std::string bytes;
        test.Expect(Serialize(MakeContent(test.Project), bytes), "could not serialize");
        Copy copy;
        test.Expect(Deserialize(bytes, copy) == ReadStatus::Ok, "the good copy was rejected");
        size_t accepted = 0;
        for (size_t length = 0; length < bytes.size(); ++length)
            accepted += Deserialize(std::string_view(bytes).substr(0, length), copy) == ReadStatus::Ok ? 1 : 0;
        test.Expect(accepted == 0, std::to_string(accepted) + " shortened copies were accepted");
        for (size_t index = 0; index < bytes.size(); ++index)
        {
            std::string flipped = bytes;
            flipped[index] = static_cast<char>(flipped[index] ^ 0x10);
            accepted += Deserialize(flipped, copy) == ReadStatus::Ok ? 1 : 0;
        }
        test.Expect(accepted == 0, std::to_string(accepted) + " copies with one changed byte were accepted");
        test.Expect(Deserialize("SpiralRecovery 2\nwhatever comes next", copy) == ReadStatus::Newer, "a newer format was not recognized");

        // On disk, next to each other: only the good one is offered, the rest stay and are named.
        Store store;
        store.SetRoot(test.Root / "Copies");
        test.Expect(WriteAndWait(store, MakeContent(test.Project)).Error.empty(), "the copy was not written");
        const fs::path folder = test.Files().front().parent_path();
        EndAbruptly(test.Files().front());
        WriteAll(folder / "cut.spiralrecovery", std::string_view(bytes).substr(0, bytes.size() / 2));
        WriteAll(folder / "newer.spiralrecovery", "SpiralRecovery 2\n");
        std::string foreign;
        Serialize(MakeContent(test.Root / "Other" / "Game.spiralproject"), foreign);
        WriteAll(folder / "foreign.spiralrecovery", foreign);
        WriteAll(folder / ".ended.spiralrecovery.tmp.12.0", "half");
        const FindResult found = store.Find(test.Project);
        test.Expect(found.Copies.size() == 1 && found.Notes.size() == 3, "found " + std::to_string(found.Copies.size())
            + " copies and " + std::to_string(found.Notes.size()) + " notes");
        test.Expect(fs::exists(folder / "cut.spiralrecovery") && fs::exists(folder / "newer.spiralrecovery")
                && fs::exists(folder / "foreign.spiralrecovery"), "a copy that is not ours was removed");
        test.Expect(!fs::exists(folder / ".ended.spiralrecovery.tmp.12.0"), "a cut-short write was left behind");
        test.Expect(store.Find(test.Root / "Other" / "Game.spiralproject").Copies.empty(), "another project got the copy");
        return test.Ok;
    }

    bool TestRecoveryCopyFailuresKeepTheGoodCopy()
    {
        Fixture test { "failure" };
        // Two Editors with the same project: two copies, neither offers or removes the other's.
        Store second;
        second.SetRoot(test.Root / "Copies");
        {
            Store first;
            first.SetRoot(test.Root / "Copies");
            test.Expect(WriteAndWait(first, MakeContent(test.Project, 1)).Error.empty()
                    && WriteAndWait(second, MakeContent(test.Project, 2)).Error.empty(), "two Editors could not write");
            test.Expect(test.Files().size() == 2 && first.Find(test.Project).Copies.empty()
                    && second.Find(test.Project).Copies.empty(), "a running Editor's copy was offered");
            second.Remove();
            second.Finish();
            test.Expect(test.Files().size() == 1, "one Editor removed the other's copy");
        }
        // The first ended without removing its copy.
        const FindResult found = second.Find(test.Project);
        test.Expect(found.Copies.size() == 1 && found.Copies[0].EntityCount == 2, "the ended Editor's copy was not offered");

        const fs::path good = test.Files().front();
        const std::string goodBytes = ReadAll(good);
        // A folder that cannot exist, as on a read-only disk.
        WriteAll(test.Root / "file", "not a folder");
        Store blocked;
        blocked.SetRoot(test.Root / "file");
        test.Expect(!WriteAndWait(blocked, MakeContent(test.Project)).Error.empty() && blocked.Find(test.Project).Copies.empty(),
            "a folder that cannot be written gave no error");
#if defined(_WIN32)
        // The copy itself cannot be replaced: the old bytes stay and nothing else is left.
        test.Expect(WriteAndWait(second, MakeContent(test.Project, 2)).Error.empty(), "the copy was not written");
        fs::path own;
        for (const fs::path& file : test.Files())
            if (file != good)
                own = file;
        const std::string before = ReadAll(own);
        const HANDLE held = ::CreateFileW(own.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        const WriteResult refused = WriteAndWait(second, MakeContent(test.Project, 5));
        ::CloseHandle(held);
        test.Expect(!refused.Error.empty() && ReadAll(own) == before && test.Files().size() == 2,
            "a refused write damaged the copy or left a temporary file");
        test.Expect(WriteAndWait(second, MakeContent(test.Project, 5)).Error.empty() && ReadAll(own) != before,
            "the next write did not succeed");
#endif
        test.Expect(ReadAll(good) == goodBytes, "another Editor's copy changed");
        return test.Ok;
    }

    bool TestAbandonedSaveAsCopiesAreTheOnlyFoldersRemoved()
    {
        Fixture test { "partial" };
        const fs::path notes = test.Root / "Copies";
        const fs::path abandoned = test.Root / ".Game.saving-1";
        const fs::path claimed = test.Root / ".Game.saving-2"; // another Editor is still copying
        const fs::path unnoted = test.Root / ".Game.saving-3"; // the engine did not write it down
        const fs::path misnamed = test.Root / "Keep";          // written down, but not such a name
        const fs::path outside = test.Root / "Outside";
        for (const fs::path& folder : { abandoned, claimed, unnoted, misnamed, outside })
            WriteAll(folder / "deep" / "file.bin", "bytes");
#if defined(_WIN32)
        const std::string link = "mklink /J \"" + (abandoned / "deep" / "link").string() + "\" \"" + outside.string() + "\" >nul";
        test.Expect(std::system(link.c_str()) == 0, "the junction was not made");
#else
        fs::create_directory_symlink(outside, abandoned / "deep" / "link");
#endif
        NotePartialCopy(notes, abandoned); // dropped with the folder still there: its Editor ended
        NotePartialCopy(notes, misnamed);
        const std::shared_ptr<void> running = NotePartialCopy(notes, claimed);
        test.Expect(running != nullptr, "the folder was not written down");
        test.Expect(!NotePartialCopy(outside / "deep" / "file.bin", abandoned), "an unwritable note was claimed");
        RemoveAbandonedCopies(notes, {});
        test.Expect(!fs::exists(abandoned), "the abandoned copy is still there");
        for (const fs::path& folder : { claimed, unnoted, misnamed, outside })
            test.Expect(ReadAll(folder / "deep" / "file.bin") == "bytes", "removed " + folder.string());
        return test.Ok;
    }

    bool TestAtomicFileKeepsOldBytesUntilReplaced()
    {
        Fixture test { "atomic" };
        const fs::path file = test.Root / "saved.txt";
        std::string error;
        bool durable = false;
        test.Expect(Engine::WriteFileAtomically(file, "first", error, &durable) && durable, "the first write is not durable: " + error);
        test.Expect(Engine::WriteFileAtomically(file, "second", error, &durable) && durable && ReadAll(file) == "second",
            "the replacement is not durable: " + error);
        size_t files = 0;
        for ([[maybe_unused]] const fs::directory_entry& entry : fs::directory_iterator(test.Root))
            ++files;
        test.Expect(files == 1, "a temporary file was left behind");
        return test.Ok;
    }
}
