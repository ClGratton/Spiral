#include "SceneTransparencyTests.h"

#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/SceneTransparency.h"
#include "Engine/Renderer/TextureRuntimePublication.h"

#include <bit>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    using namespace Engine;

    bool Check(bool condition, const std::string& what)
    {
        if (!condition)
            std::cerr << "FAILED: " << what << '\n';
        return condition;
    }
}

namespace SpiralTests
{
    bool TestSeeThroughPartsAreSorted()
    {
        enum : u32 { Solid = 1, Film, Glass, TwoSided, UnlitGlass };
        SceneRasterFrame frame;
        frame.MaterialRows.resize(6);
        for (u32 id = 1; id < 6; ++id)
        {
            frame.MaterialRows[id].Id = id;
            frame.MaterialRows[id].IsError = false;
        }
        frame.MaterialRows[Film].Material.AlphaMode = MaterialAlphaMode::Blend;
        frame.MaterialRows[Glass].Material.Transmission = 0.5f;
        frame.MaterialRows[TwoSided].Material.AlphaMode = MaterialAlphaMode::Blend;
        frame.MaterialRows[TwoSided].Material.TwoSided = true;
        frame.MaterialRows[UnlitGlass].Material.Transmission = 0.5f;
        frame.MaterialRows[UnlitGlass].Material.ShadingModel = MaterialShadingModel::Unlit;
        // The error row looks like a blend material but must stay visible as an error.
        frame.MaterialRows[0].Material.AlphaMode = MaterialAlphaMode::Blend;

        std::vector<SceneMeshDraw> draws;
        const auto add = [&](u32 material, float depth, float partDepth, float scaleX = 1.0f)
        {
            SceneRasterInstance instance;
            instance.MaterialId = material;
            instance.ModelView = Math::Multiply(Math::Scale({ scaleX, 1.0f, 1.0f }), Math::Translation({ 0.0f, 0.0f, depth }));
            SceneMeshDraw draw;
            draw.ConstantIndex = frame.Instances.size();
            draw.Primitive.BoundsCenter[2] = partDepth;
            frame.Instances.push_back(instance);
            draws.push_back(draw);
        };
        add(Film, 2.0f, 0.0f);          // 0: nearest
        add(Solid, 9.0f, 0.0f);         // 1
        add(Glass, 5.0f, 1.0f);         // 2: at 6
        add(Film, 5.0f, 2.0f);          // 3: at 7, farther than 2 only through its own centre
        add(TwoSided, 4.0f, 0.0f);      // 4
        add(TwoSided, 3.0f, 0.0f, -1.0f); // 5: mirrored
        add(UnlitGlass, 8.0f, 0.0f);    // 6: unlit ignores transmission
        add(0, 8.0f, 0.0f);             // 7
        add(Film, 2.0f, 0.0f);          // 8: tie with 0 keeps the order of the scene
        const std::vector<SceneMeshDraw> all = draws;

        const std::vector<SceneTransparentDraw> sorted = TakeSceneTransparentDraws(frame, draws);
        std::string order, remaining;
        for (const SceneTransparentDraw& draw : sorted)
            order += std::to_string(draw.Mesh.ConstantIndex) + (draw.CullFront ? "b " : "f ");
        for (const SceneMeshDraw& draw : draws)
            remaining += std::to_string(draw.ConstantIndex) + " ";
        bool passed = Check(order == "3f 2f 4b 4f 5f 5b 0f 8f ", "farthest first, back faces before front ones: " + order);
        passed &= Check(remaining == "1 6 7 ", "solid parts stay in the opaque pass, in order: " + remaining);

        const auto layers = [&](std::initializer_list<u32> triangles, bool twoSided)
        {
            std::vector<SceneTransparentDraw> counted;
            for (const u32 count : triangles)
            {
                SceneTransparentDraw draw;
                draw.Mesh.ConstantIndex = counted.size();
                draw.Mesh.Primitive.IndexCount = count * 3;
                counted.push_back(draw);
                if (twoSided)
                    counted.push_back(draw);
            }
            return CountSceneTransparencyLayers(counted);
        };
        passed &= Check(layers({}, false) == 0 && layers({ 2, 1 }, false) == 3 && layers({ 2, 1 }, true) == 3
            && layers({ 6, 2 }, true) == 8 && layers({ 6, 3 }, false) == 9 && layers({ 0xffffffffu / 3u, 0xffffffffu / 3u }, false) == 9,
            "no more layers than triangles, both sides of a part counted once, and an end to counting past the limit");

        draws = all;
        frame.DebugVisualization.View = SceneDebugView::MaterialId;
        passed &= Check(TakeSceneTransparentDraws(frame, draws).empty() && draws.size() == all.size(),
            "the diagnostic views draw everything in the opaque pass");
        return passed;
    }

    bool TestSeeThroughMaterialFormat()
    {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "spiral-see-through-material.spiralmat";
        const auto read = [&path]
        {
            std::ifstream input(path, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        };
        MaterialAsset material, loaded;
        bool passed = Check(material.SaveToFile(path) && read().starts_with("SpiralMaterial 2\n")
            && read().find("Opacity 1") == std::string::npos && read().find("Transmission") == std::string::npos,
            "a material without see-through values keeps the earlier format");
        material.Opacity = 0.25f;
        material.Transmission = 0.75f;
        passed &= Check(material.SaveToFile(path) && read().starts_with("SpiralMaterial 3\n")
            && MaterialAsset::LoadFromFile(path, loaded) && loaded.Opacity == 0.25f && loaded.Transmission == 0.75f,
            "opacity and transmission are saved and loaded");
        const std::string valid = read();
        for (const auto& [from, to] : { std::pair { "SpiralMaterial 3", "SpiralMaterial 2" }, { "SpiralMaterial 3", "SpiralMaterial 4" },
            { "Opacity 0.25", "Opacity 1.5" }, { "Transmission 0.75", "Transmission -1" }, { "Transmission 0.75", "Transmission x" } })
        {
            std::string text = valid;
            const size_t at = text.find(from);
            if (at != std::string::npos)
                text.replace(at, std::string_view(from).size(), to);
            std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
            const bool accepted = MaterialAsset::LoadFromFile(path, loaded);
            // Out-of-range numbers are brought into range on load, like every other material value.
            passed &= Check(at != std::string::npos && (!accepted || (loaded.Opacity >= 0.0f && loaded.Opacity <= 1.0f
                && loaded.Transmission >= 0.0f && std::string_view(to) != "SpiralMaterial 2" && std::string_view(to) != "SpiralMaterial 4"
                && std::string_view(to) != "Transmission x")), std::string("handled: ") + to);
        }
        std::error_code ignored;
        std::filesystem::remove(path, ignored);

        MaterialTextureBindingSet bindings;
        bindings.Material = material;
        bindings.Material.AlphaMode = MaterialAlphaMode::Blend;
        SceneRasterInstance instance;
        instance.MaterialId = 1;
        instance.ModelView = instance.ModelViewProjection = Math::Mat4::Identity();
        instance.NormalTransform = instance.NormalViewTransform = Math::Mat4::Identity();
        SceneSurfaceConstants constants;
        passed &= Check(TryBuildSceneSurfaceConstants(instance, bindings, false, constants)
            && constants.BaseColorAndAlphaCutoff[3] == 0.25f && std::bit_cast<float>(constants.TextureIndices1[3]) == 0.75f,
            "a blend material sends its opacity, and its transmission, to the shader");
        bindings.Material.AlphaMode = MaterialAlphaMode::Mask;
        passed &= Check(TryBuildSceneSurfaceConstants(instance, bindings, false, constants)
            && constants.BaseColorAndAlphaCutoff[3] == bindings.Material.AlphaCutoff, "a cut-out material still sends its cutoff");
        return passed;
    }
}
