#include "MaterialSlotTests.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneDebugVisualization.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneShadowMap.h"
#include "Engine/Scene/Scene.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    using namespace Engine;

    bool Check(bool condition, std::string_view message)
    {
        if (!condition)
            std::cerr << "Material slot test failed: " << message << '\n';
        return condition;
    }

    struct TestFile
    {
        std::filesystem::path Path = std::filesystem::temp_directory_path()
            / ("MaterialSlot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ~TestFile() { std::error_code ignored; std::filesystem::remove(Path, ignored); }
        std::string Read() const
        {
            std::ifstream file(Path, std::ios::binary);
            return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
        }
        void Write(const std::string& text) const { std::ofstream(Path, std::ios::binary | std::ios::trunc) << text; }
    };

    // One triangle per entry, each with the given material slot.
    MeshArtifact Triangles(const std::vector<u32>& slots)
    {
        MeshArtifact mesh;
        mesh.Asset = 7;
        mesh.SourcePath = "Assets/Slots.gltf";
        for (u32 part = 0; part < slots.size(); ++part)
        {
            for (u32 corner = 0; corner < 3; ++corner)
            {
                MeshArtifactVertex vertex;
                vertex.Position[0] = static_cast<float>(part) + (corner == 1 ? 1.0f : 0.0f);
                vertex.Position[1] = corner == 2 ? 1.0f : 0.0f;
                vertex.Normal[2] = 1.0f;
                vertex.Tangent[0] = 1.0f;
                vertex.Tangent[3] = -1.0f;
                mesh.Vertices.push_back(vertex);
                mesh.Indices.push_back(part * 3 + corner);
            }
            const u64 vertexBytes = 3 * sizeof(MeshArtifactVertex);
            mesh.Primitives.push_back({ 0, part, part * vertexBytes, vertexBytes, part * 12ull, 12, slots[part] });
        }
        return mesh;
    }

    std::string Replaced(std::string text, std::string_view from, std::string_view to)
    {
        const size_t position = text.find(from);
        return position == std::string::npos ? std::string() : text.replace(position, from.size(), to);
    }
}

namespace SpiralTests
{
    bool TestMeshArtifactsStoreMaterialSlotsOnlyWhenUsed()
    {
        bool passed = true;
        std::string error;
        const TestFile file;
        MeshArtifact loaded;
        passed &= Check(StoreMeshArtifact(file.Path, Triangles({ 0, 0 }), error)
            && file.Read().starts_with("SpiralMeshArtifact 3\n")
            && file.Read().find("\nPrimitive 0 1 180 180 12 12\n") != std::string::npos,
            "a single-material mesh is written exactly as before");
        passed &= Check(LoadMeshArtifact(file.Path, loaded, error) && GetMeshMaterialSlotCount(loaded) == 1, "and loads with slot 0 " + error);

        passed &= Check(StoreMeshArtifact(file.Path, Triangles({ 2, 0, 1 }), error)
            && file.Read().starts_with("SpiralMeshArtifact 4\n"), "several materials use version 4 " + error);
        passed &= Check(LoadMeshArtifact(file.Path, loaded, error) && loaded.Primitives.size() == 3 && loaded.Primitives[0].MaterialSlot == 2
            && loaded.Primitives[1].MaterialSlot == 0 && loaded.Primitives[2].MaterialSlot == 1 && GetMeshMaterialSlotCount(loaded) == 3,
            "slots survive a save and load " + error);
        const std::string text = file.Read();
        file.Write(Replaced(text, "Primitive 0 0 0 180 0 12 2\n", "Primitive 0 0 0 180 0 12 256\n"));
        passed &= Check(!LoadMeshArtifact(file.Path, loaded, error) && error.find("material slot") != std::string::npos, "slot 256 is refused on load");
        file.Write(Replaced(text, "Primitive 0 0 0 180 0 12 2\n", "Primitive 0 0 0 180 0 12\n"));
        passed &= Check(!LoadMeshArtifact(file.Path, loaded, error), "a missing slot is refused");
        passed &= Check(StoreMeshArtifact(file.Path, Triangles({ 0, 255 }), error) && !StoreMeshArtifact(file.Path, Triangles({ 0, 256 }), error),
            "255 is the last slot that can be stored");

        MeshArtifact bare = Triangles({ 1, 0 });
        for (MeshArtifactVertex& vertex : bare.Vertices)
        {
            vertex.UV[0] = vertex.Position[0];
            vertex.UV[1] = vertex.Position[1];
            std::fill(std::begin(vertex.Tangent), std::end(vertex.Tangent), 0.0f);
        }
        passed &= Check(EnsureMeshArtifactTangents(bare, error) && bare.Primitives[0].MaterialSlot == 1, "generating tangents keeps the slots " + error);
        return passed;
    }

    bool TestScenesStorePartMaterialsOnlyWhenUsed()
    {
        bool passed = true;
        const TestFile file;
        Scene scene("Parts");
        MeshRendererComponent renderer;
        renderer.MeshAsset = 41;
        renderer.MaterialAsset = 42;
        renderer.MeshName = "Tree";
        const Entity tree = scene.CreateEntity("Tree");
        scene.AddMeshRendererComponent(tree, renderer);
        passed &= Check(scene.SaveToFile(file.Path) && file.Read().starts_with("SpiralScene 5\n")
            && file.Read().find("MeshMaterials") == std::string::npos, "a single-material scene is written exactly as before");

        scene.TryGetMeshRendererComponent(tree)->ExtraMaterialAssets = { 43, kInvalidAssetHandle, 18446744073709551615ull };
        Scene loaded;
        passed &= Check(scene.SaveToFile(file.Path) && file.Read().starts_with("SpiralScene 6\n") && Scene::LoadFromFile(file.Path, loaded),
            "a scene with part materials saves and loads");
        const MeshRendererComponent* restored = loaded.TryGetMeshRendererComponent(tree);
        passed &= Check(restored && restored->MaterialAsset == 42
            && restored->ExtraMaterialAssets == std::vector<AssetHandle> { 43, 0, 18446744073709551615ull }, "every part gets its material back");

        const std::string text = file.Read();
        const std::string id = std::to_string(tree.Id);
        const std::string record = "MeshMaterials " + id + " 3 43 0 18446744073709551615\n";
        std::string longest = "MeshMaterials " + id + " 255", tooLong = "MeshMaterials " + id + " 256";
        for (int index = 0; index < 255; ++index)
            longest += " 9";
        for (int index = 0; index < 256; ++index)
            tooLong += " 9";
        file.Write(Replaced(text, record, longest + "\n"));
        passed &= Check(Scene::LoadFromFile(file.Path, loaded), "256 materials on one mesh load");
        const std::pair<const char*, std::string> broken[] {
            { "more materials than a mesh can have", Replaced(text, record, tooLong + "\n") },
            { "an empty list", Replaced(text, record, "MeshMaterials " + id + " 0\n") },
            { "fewer materials than announced", Replaced(text, record, "MeshMaterials " + id + " 3 43 0\n") },
            { "more materials than announced", Replaced(text, record, "MeshMaterials " + id + " 1 43 0\n") },
            { "two lists for one mesh", Replaced(text, record, record + record) },
            { "an unknown entity", Replaced(text, record, "MeshMaterials 999 1 43\n") },
            { "a list in an older format", Replaced(text, "SpiralScene 6", "SpiralScene 5") },
            { "a newer format", Replaced(text, "SpiralScene 6", "SpiralScene 8") }
        };
        for (const auto& [name, content] : broken)
        {
            file.Write(content);
            passed &= Check(!content.empty() && !Scene::LoadFromFile(file.Path, loaded), std::string("refused: ") + name);
        }
        file.Write(text);
        SceneEnvironmentComponent environment;
        environment.Turbidity = 6.5f;
        environment.GroundColor = { 0.25f, 0.5f, 0.75f };
        environment.HazeEnabled = false;
        const Entity sky = scene.CreateEntity("Sky");
        passed &= Check(scene.AddEnvironmentComponent(sky, environment) && scene.SaveToFile(file.Path)
            && file.Read().starts_with("SpiralScene 7\n") && Scene::LoadFromFile(file.Path, loaded),
            "a scene with both part materials and an environment saves and loads");
        const MeshRendererComponent* both = loaded.TryGetMeshRendererComponent(tree);
        const SceneEnvironmentComponent sameSky = loaded.ExtractRenderSnapshot(1, {}).Environment;
        passed &= Check(both && both->MaterialAsset == 42
            && both->ExtraMaterialAssets == std::vector<AssetHandle> { 43, 0, 18446744073709551615ull }
            && loaded.GetEnvironmentEntity() == sky && sameSky.Turbidity == 6.5f && sameSky.GroundColor.X == 0.25f
            && sameSky.GroundColor.Y == 0.5f && sameSky.GroundColor.Z == 0.75f && !sameSky.HazeEnabled
            && sameSky.SkyEnabled && sameSky.HazeStrength == 1.0f, "both features come back whole");
        for (int version = 1; version <= 6; ++version)
        {
            file.Write("SpiralScene " + std::to_string(version) + "\n" + (version < 4 ? "" :
                "[WorldGrid]\nVersion 1\nSectorExtent 8192\nOriginHysteresis 128\nOriginMode SectorSnapped\n")
                + "[Entities]\nNextEntityId 3\nMainCameraEntity 0\nEntity 2 \"E\"\n");
            passed &= Check(Scene::LoadFromFile(file.Path, loaded) && !loaded.GetEnvironmentEntity(),
                "format " + std::to_string(version) + " still loads");
        }
        file.Write(text);
        scene.DestroyEntity(sky);
        scene.TryGetMeshRendererComponent(tree)->ExtraMaterialAssets.assign(256, 9);
        passed &= Check(!scene.SaveToFile(file.Path) && file.Read() == text, "a list that could not load back never replaces the saved scene");
        return passed;
    }

    bool TestEveryMeshPartIsDrawnOnceWithItsOwnMaterial()
    {
        bool passed = true;
        AssetRegistry registry;
        MaterialLibrary materials;
        const auto add = [&](const char* name, MaterialAlphaMode mode)
        {
            MaterialAsset material;
            material.Name = name;
            material.AlphaMode = mode;
            const AssetHandle handle = registry.RegisterAsset(AssetType::Material, std::string("Engine/Generated/Slot") + name + ".spiralmat", name);
            materials.Set(handle, material);
            return handle;
        };
        const AssetHandle stone = add("Stone", MaterialAlphaMode::Opaque);
        const AssetHandle leaves = add("Leaves", MaterialAlphaMode::Mask);
        const AssetHandle glass = add("Glass", MaterialAlphaMode::Blend);
        Renderer::PublishArtifactResolvers(registry, materials);

        Scene scene("Draws");
        const Entity tree = scene.CreateEntity("Tree"), plain = scene.CreateEntity("Plain"), lamp = scene.CreateEntity("Sun");
        scene.SetEntityWorldPosition(tree, { 0.0, 0.0, 5.0 });
        scene.SetEntityWorldPosition(plain, { 0.0, 0.0, 5.0 });
        MeshRendererComponent renderer;
        renderer.MeshAsset = 7;
        renderer.MaterialAsset = stone;
        scene.AddMeshRendererComponent(plain, renderer);
        renderer.ExtraMaterialAssets = { leaves, glass, 999999 };
        scene.AddMeshRendererComponent(tree, renderer);
        scene.AddLightComponent(lamp, LightComponent {});
        CameraProjection projection;
        const CameraView view = BuildCameraView({ 0.0, 0.0, 0.0 }, {}, projection, 1.0f, { 0.0, 0.0, 0.0 });
        const SceneRenderSnapshot snapshot = scene.ExtractRenderSnapshot(1, view);
        SceneRasterFrame frame = PrepareSceneRasterFrame(snapshot);
        std::string error;
        passed &= Check(BuildClusteredLightGrid(snapshot, 0, 256, 256, {}, frame.LightGrid, error), "the light grid builds " + error);

        // Slots 0-3 are listed, 4 and 9 are not and wear the main material.
        struct Expected { u32 PrimitiveSlot; AssetHandle Tree; };
        for (const Expected& expected : { Expected { 0, stone }, Expected { 1, leaves }, Expected { 2, glass }, Expected { 3, 999999 },
            Expected { 4, stone }, Expected { 9, stone } })
        {
            std::vector<AssetHandle> treeDraws, plainDraws;
            for (const SceneRasterInstance& instance : frame.Instances)
                if (instance.DrawsMaterialSlot(expected.PrimitiveSlot))
                    (instance.SourceEntity == tree.Id ? treeDraws : plainDraws).push_back(instance.MaterialAsset);
            passed &= Check(treeDraws == std::vector<AssetHandle> { expected.Tree } && plainDraws == std::vector<AssetHandle> { stone },
                "primitive slot " + std::to_string(expected.PrimitiveSlot) + " is drawn once per entity, with its material");
        }
        passed &= Check(frame.Instances.size() == 5, "one instance per material");
        for (const SceneRasterInstance& instance : frame.Instances)
            passed &= Check(instance.MaterialAsset == 999999 ? instance.MaterialId == 0
                : instance.MaterialId != 0 && frame.MaterialRows[instance.MaterialId].SourceAsset == instance.MaterialAsset,
                "a known material has its own row and an unknown one the error row");

        const std::vector<SceneObjectBounds> bounds(frame.Instances.size(), SceneObjectBounds { { -1, -1, -1 }, { 1, 1, 1 } });
        SceneShadowMapFrame shadow;
        passed &= Check(TryPrepareSceneShadowMap(frame, bounds, 1024, shadow, error), "shadows prepare " + error);
        std::vector<SceneShadowCasterMode> modes(frame.Instances.size(), SceneShadowCasterMode::Excluded);
        for (const SceneShadowCaster& caster : shadow.Casters)
            modes[caster.InstanceIndex] = caster.Mode;
        for (size_t index = 0; index < modes.size(); ++index)
        {
            const AssetHandle material = frame.Instances[index].MaterialAsset;
            passed &= Check(modes[index] == (material == stone ? SceneShadowCasterMode::Opaque : material == leaves ? SceneShadowCasterMode::AlphaTested
                : material == glass ? SceneShadowCasterMode::Excluded : SceneShadowCasterMode::ConservativeError), "each part casts the shadow of its own material");
        }
        SceneRasterFrame selected = frame;
        selected.DebugVisualization = { SceneDebugView::Lit, tree.Id, true };
        SceneDebugOverlayFrame overlay;
        passed &= Check(TryPrepareSceneDebugOverlay(selected, bounds, 256, 256, overlay, error) && overlay.SegmentCount == 12,
            "the selection outline is one box around the whole mesh " + error);
        Renderer::ClearArtifactResolvers();
        return passed;
    }
}
