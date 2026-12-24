#include "Engine/Renderer/NVRHI/SceneTransparencySmoke.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/NVRHI/NVRHIVulkanViewportSceneRenderer.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneRenderingSettings.h"
#include "Engine/Scene/SceneRenderSnapshot.h"
// Last: it brings in Windows.h, whose DeviceCapabilities macro breaks the engine type.
#include "Engine/Renderer/NVRHI/NVRHID3D12ViewportSceneRenderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

namespace Engine
{
    namespace
    {
        constexpr u32 kSize = 64;
        using Color = std::array<double, 3>;

        Color Mix(const Color& behind, const Color& front, double coverage)
        {
            Color result {};
            for (size_t channel = 0; channel < 3; ++channel)
                result[channel] = behind[channel] * (1.0 - coverage) + front[channel] * coverage;
            return result;
        }

        // Khronos PBR Neutral below its highlight shoulder, then sRGB, and the way back.
        std::array<int, 3> ToDisplay(const Color& linear)
        {
            const double lowest = std::min({ linear[0], linear[1], linear[2] });
            const double offset = lowest < 0.08 ? lowest - 6.25 * lowest * lowest : 0.04;
            std::array<int, 3> result {};
            for (size_t channel = 0; channel < 3; ++channel)
            {
                const double value = linear[channel] - offset;
                if (value >= 0.76)
                    return { -99, -99, -99 }; // the shoulder is not modelled here
                result[channel] = static_cast<int>(std::lround(255.0
                    * (value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055)));
            }
            return result;
        }

        Color ToLinear(const std::array<int, 3>& display)
        {
            Color result {};
            for (size_t channel = 0; channel < 3; ++channel)
            {
                const double value = display[channel] / 255.0;
                result[channel] = value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
            }
            const double lowest = std::min({ result[0], result[1], result[2] });
            const double offset = lowest >= 0.04 ? 0.04 : std::sqrt(lowest / 6.25) - lowest;
            for (double& value : result)
                value += offset;
            return result;
        }

        struct Picture
        {
            RHI::TextureReadback Data;

            std::array<int, 3> At(u32 x, u32 y) const
            {
                const size_t offset = static_cast<size_t>(y) * Data.RowPitchBytes + static_cast<size_t>(x) * 4;
                if (offset + 3 >= Data.Data.size())
                    return { -1, -1, -1 };
                return { Data.Data[offset], Data.Data[offset + 1], Data.Data[offset + 2] };
            }
        };

        int Difference(const std::array<int, 3>& left, const std::array<int, 3>& right)
        {
            return std::max({ std::abs(left[0] - right[0]), std::abs(left[1] - right[1]), std::abs(left[2] - right[2]) });
        }

        int WorstDifference(const Picture& left, const Picture& right)
        {
            int worst = 0;
            for (u32 y = 0; y < kSize; ++y)
                for (u32 x = 0; x < kSize; ++x)
                    worst = std::max(worst, Difference(left.At(x, y), right.At(x, y)));
            return worst;
        }

        struct Part
        {
            AssetHandle Mesh = kInvalidAssetHandle;
            std::vector<AssetHandle> Materials;
            Math::DVec3 Position;
            Math::Vec3 Scale { 1.0f, 1.0f, 1.0f };
            bool CastsShadows = false;
        };

        struct SmokeScene
        {
            std::vector<Part> Parts;
            std::vector<SceneRenderLight> Lights;
            bool Sky = false;
            float HazeStrength = 0.0f;
        };

        void AddQuad(MeshArtifact& mesh, float z, bool facesViewer, float u, u32 slot)
        {
            const u32 first = static_cast<u32>(mesh.Vertices.size());
            for (const auto& [x, y] : { std::pair { -1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, -1.0f } })
            {
                MeshArtifactVertex vertex;
                vertex.Position[0] = x;
                vertex.Position[1] = y;
                vertex.Position[2] = z;
                vertex.Normal[0] = vertex.Normal[1] = 0.0f;
                vertex.Normal[2] = facesViewer ? -1.0f : 1.0f;
                vertex.Color[0] = vertex.Color[1] = vertex.Color[2] = 1.0f;
                vertex.UV[0] = u;
                vertex.UV[1] = 0.5f;
                mesh.Vertices.push_back(vertex);
            }
            mesh.Primitives.push_back({ 0, static_cast<u32>(mesh.Primitives.size()), first * sizeof(MeshArtifactVertex),
                4 * sizeof(MeshArtifactVertex), mesh.Indices.size() * sizeof(u32), 6 * sizeof(u32), slot });
            for (const u32 corner : facesViewer ? std::array<u32, 6> { 0, 1, 2, 0, 2, 3 } : std::array<u32, 6> { 0, 2, 1, 0, 3, 2 })
                mesh.Indices.push_back(first + corner);
        }
    }

    bool RunSceneTransparencySmoke(RHI::Device& device, std::string_view backendName)
    {
        const bool vulkan = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHIVulkan;
        const RendererColorPipelineSettings previousColor = Renderer::GetColorPipelineSettings();
        const SceneRenderingSettings previousRendering = Renderer::GetSceneRenderingSettings();
        const SceneDebugVisualizationSettings previousDebug = Renderer::GetSceneDebugVisualization().Settings;
        std::vector<std::filesystem::path> cookedFiles;
        const auto finish = [&](bool passed, std::string_view reason)
        {
            device.WaitIdle();
            Renderer::SetColorPipelineSettings(previousColor);
            Renderer::SetSceneRenderingSettings(previousRendering);
            Renderer::SetSceneDebugVisualization(previousDebug);
            Renderer::ClearArtifactResolvers();
            std::error_code ignored;
            for (const std::filesystem::path& path : cookedFiles)
                std::filesystem::remove(path, ignored);
            if (!passed)
                Log::Error("SceneTransparencyReadbackV1 backend=", backendName, " result=fail reason=", reason);
            return passed;
        };

        AssetRegistry registry;
        MaterialLibrary materials;
        std::string error;
        bool assetsReady = true;
        const auto addMesh = [&](const char* name, const std::function<void(MeshArtifact&)>& build)
        {
            MeshArtifact mesh;
            mesh.SourcePath = std::string("Engine/Generated/TransparencySmoke-") + name + ".mesh";
            mesh.Asset = registry.RegisterAsset(AssetType::Mesh, mesh.SourcePath, name);
            build(mesh);
            cookedFiles.push_back(GetCookedMeshArtifactPath(mesh.Asset));
            assetsReady = assetsReady && EnsureMeshArtifactTangents(mesh, error) && StoreMeshArtifact(cookedFiles.back(), mesh, error);
            return mesh.Asset;
        };
        const auto addMaterial = [&](const char* name, const MaterialAsset& values)
        {
            MaterialAsset material = values;
            material.Name = name;
            const AssetHandle handle = registry.RegisterAsset(AssetType::Material,
                std::string("Engine/Generated/TransparencySmoke-") + name + ".spiralmat", name);
            assetsReady = assetsReady && materials.Set(handle, material);
            return handle;
        };
        const AssetHandle quad = addMesh("quad", [](MeshArtifact& mesh) { AddQuad(mesh, 0.0f, true, 0.25f, 0); });
        // Nearest part first, so drawing in file order would be wrong.
        const AssetHandle twoParts = addMesh("two-parts", [](MeshArtifact& mesh)
        {
            AddQuad(mesh, -0.5f, true, 0.25f, 0);
            AddQuad(mesh, 0.5f, true, 0.25f, 1);
        });
        // One part that is both sides of a shell: the side facing the viewer comes first in the file.
        const AssetHandle shell = addMesh("shell", [](MeshArtifact& mesh)
        {
            AddQuad(mesh, -0.2f, true, 0.25f, 0);
            AddQuad(mesh, 0.2f, false, 0.75f, 0);
            mesh.Primitives = {{ 0, 0, 0, mesh.Vertices.size() * sizeof(MeshArtifactVertex), 0, mesh.Indices.size() * sizeof(u32), 0 }};
        });
        AssetHandle solid = kInvalidAssetHandle;
        if (!EnsureDefaultSceneMeshArtifact(registry, solid, error))
            return finish(false, "default mesh: " + error);

        TextureArtifact sides;
        NormalizedTextureSource source;
        source.SourcePath = "Engine/Generated/TransparencySmoke.rgba8";
        source.Role = TextureRole::BaseColor;
        source.ColorSpace = TextureColorSpace::Srgb;
        source.Width = 2;
        source.Height = 1;
        source.Mips = {{ 0, 180, 0, 255, 180, 0, 0, 255 }, { 0, 0, 0, 255 }};
        if (!TextureImporter::CookNormalizedRgba8(source, registry, TextureTargetProfile::RGBAFallback, sides, error))
            return finish(false, "texture: " + error);
        cookedFiles.push_back(GetCookedTextureArtifactPath(sides.Asset, TextureTargetProfile::RGBAFallback));

        const auto flat = [](const Color& color, MaterialAlphaMode mode, float opacity)
        {
            MaterialAsset material;
            material.ShadingModel = MaterialShadingModel::Unlit;
            material.BaseColor = { static_cast<float>(color[0]), static_cast<float>(color[1]), static_cast<float>(color[2]) };
            material.AlphaMode = mode;
            material.Opacity = opacity;
            return material;
        };
        constexpr Color kBack { 0.6, 0.0, 0.2 }, kFar { 0.0, 0.5, 0.4 }, kNear { 0.1, 0.0, 0.7 };
        constexpr double kFarCoverage = 0.25, kNearCoverage = 0.5;
        const AssetHandle back = addMaterial("back", flat(kBack, MaterialAlphaMode::Opaque, 1.0f));
        const AssetHandle farFilm = addMaterial("far", flat(kFar, MaterialAlphaMode::Blend, 0.25f));
        const AssetHandle nearFilm = addMaterial("near", flat(kNear, MaterialAlphaMode::Blend, 0.5f));
        MaterialAsset lit;
        lit.BaseColor = { 0.5f, 0.4f, 0.3f };
        lit.Roughness = 0.5f;
        const AssetHandle litOpaque = addMaterial("lit-opaque", lit);
        lit.AlphaMode = MaterialAlphaMode::Blend;
        const AssetHandle litFull = addMaterial("lit-full", lit);
        lit.Opacity = 0.0f;
        const AssetHandle litEmpty = addMaterial("lit-empty", lit);
        lit.Opacity = 0.5f;
        const AssetHandle litHalf = addMaterial("lit-half", lit);
        MaterialAsset glass;
        glass.Roughness = 0.5f;
        glass.Transmission = 1.0f;
        // Solid black with the same reflections as clear glass, and solid black with none.
        MaterialAsset blackGlass = glass;
        blackGlass.Transmission = 0.0f;
        blackGlass.BaseColor = { 0.0f, 0.0f, 0.0f };
        const AssetHandle reflectionsOnly = addMaterial("reflections-only", blackGlass);
        const AssetHandle black = addMaterial("black", flat({ 0.0, 0.0, 0.0 }, MaterialAlphaMode::Opaque, 1.0f));
        const AssetHandle clearGlass = addMaterial("clear-glass", glass);
        glass.AlphaMode = MaterialAlphaMode::Blend;
        glass.Opacity = 0.5f;
        const AssetHandle thinGlass = addMaterial("half-there-glass", glass);
        glass.AlphaMode = MaterialAlphaMode::Opaque;
        glass.BaseColor = { 0.5f, 0.5f, 0.5f };
        const AssetHandle greyGlass = addMaterial("grey-glass", glass);
        MaterialAsset film = flat({ 1.0, 1.0, 1.0 }, MaterialAlphaMode::Blend, 0.5f);
        film.Textures.BaseColor = sides.Asset;
        film.Samplers.BaseColor = MaterialTextureSampler::PointClamp;
        const AssetHandle oneSided = addMaterial("one-sided", film);
        film.TwoSided = true;
        const AssetHandle twoSided = addMaterial("two-sided", film);
        if (!assetsReady)
            return finish(false, "assets: " + error);
        Renderer::PublishArtifactResolvers(registry, materials);

#if defined(_WIN32)
        NVRHID3D12ViewportSceneRenderer d3d12;
        Scope<RHI::Texture> color, depth;
        if (!vulkan && !d3d12.Initialize(&device))
            return finish(false, "D3D12 renderer");
#endif
        NVRHIVulkanViewportSceneRenderer vulkanRenderer;
        if (vulkan && !vulkanRenderer.Initialize(&device))
            return finish(false, "Vulkan renderer");

        const ClearColor background { 0.0f, 0.0f, 0.0f, 1.0f };
        u64 frameIndex = 0;
        bool rendered = true;
        const auto draw = [&](const SmokeScene& scene)
        {
            Picture picture;
            SceneRenderSnapshot snapshot;
            snapshot.FrameIndex = ++frameIndex;
            snapshot.Environment.SkyEnabled = scene.Sky;
            snapshot.Environment.HazeEnabled = scene.HazeStrength > 0.0f;
            snapshot.Environment.HazeStrength = scene.HazeStrength;
            SceneRenderView view;
            view.Camera.Valid = true;
            view.Camera.View = Math::Mat4::Identity();
            view.Camera.Projection = Math::PerspectiveLH(Math::DegreesToRadians(60.0f), 1.0f, 0.1f, 1000.0f);
            view.Camera.ViewProjection = view.Camera.Projection;
            snapshot.Views.push_back(view);
            snapshot.Lights = scene.Lights;
            for (const Part& part : scene.Parts)
            {
                SceneRenderMesh mesh;
                mesh.SourceEntity = static_cast<EntityId>(100 + snapshot.Meshes.size());
                mesh.MeshAsset = part.Mesh;
                mesh.MaterialAsset = part.Materials.front();
                mesh.ExtraMaterialAssets.assign(part.Materials.begin() + 1, part.Materials.end());
                mesh.Transform.Scale = part.Scale;
                mesh.CastsShadows = part.CastsShadows;
                rendered = rendered && Math::TryDecomposeWorldPosition(part.Position, snapshot.WorldGridPolicy, mesh.Transform.Position);
                snapshot.Meshes.push_back(std::move(mesh));
            }
            Renderer::PublishSceneRenderSnapshot(std::move(snapshot));
            rendered = rendered && Renderer::PrepareCurrentSceneRasterFrame();
            if (!rendered)
                return picture;
            if (vulkan)
            {
                rendered = vulkanRenderer.RenderCurrentSnapshot(kSize, kSize, background) && vulkanRenderer.ReadbackColor(picture.Data);
                return picture;
            }
#if defined(_WIN32)
            const u32 samples = ResolveSceneRenderingSettings(device.GetCapabilities()).Active.SampleCount;
            if (!depth || depth->GetDescription().SampleCount != samples)
            {
                device.WaitIdle();
                RHI::TextureDescription description;
                description.DebugName = "SceneTransparencyReadbackV1 Color";
                description.Extent = { kSize, kSize };
                description.TextureFormat = RHI::Format::R8G8B8A8Unorm;
                description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::ShaderResource)
                    | static_cast<u32>(RHI::TextureUsage::RenderTarget) | static_cast<u32>(RHI::TextureUsage::CopySource)
                    | static_cast<u32>(RHI::TextureUsage::UnorderedAccess));
                description.InitialState = RHI::ResourceState::ShaderResource;
                color = device.CreateTexture(description);
                description.DebugName = "SceneTransparencyReadbackV1 Depth";
                description.TextureFormat = RHI::Format::D32Float;
                description.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::DepthStencil)
                    | static_cast<u32>(RHI::TextureUsage::ShaderResource));
                description.InitialState = RHI::ResourceState::DepthWrite;
                description.SampleCount = samples;
                depth = device.CreateTexture(description);
            }
            rendered = color && depth;
            // The first frames wait for the shaders, which compile on a worker.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
            for (bool ready = false; rendered && !ready;)
            {
                device.WaitIdle();
                rendered = Renderer::PrepareCurrentSceneRasterFrame() && d3d12.Render(*color, *depth, kSize, kSize, 0, background);
                const std::shared_ptr<const SceneRasterFrame> last = Renderer::GetLastSceneRasterFrame();
                ready = last && last->RasterAvailability == SceneRasterFrame::Availability::Ready;
                if (!ready)
                {
                    rendered = rendered && std::chrono::steady_clock::now() < deadline;
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }
            const Scope<RHI::CommandList> list = rendered
                ? device.CreateCommandList(RHI::QueueType::Graphics, "SceneTransparencyReadbackV1") : nullptr;
            rendered = list && list->Begin() && list->TransitionTexture(*color, RHI::ResourceState::CopySource) && list->End()
                && device.SubmitAndWait(*list) && device.ReadbackTexture(*color, picture.Data);
#endif
            return picture;
        };

        bool passed = true;
        std::string settingsName;
        const auto report = [&](const char* name, int worst, int allowed, const std::string& detail)
        {
            const bool matches = rendered && worst <= allowed;
            passed = passed && matches;
            Log::Info("SceneTransparencyCaseV1 backend=", backendName, " settings=", settingsName, " case=", name,
                " difference=", worst, " allowed=", allowed, detail, " result=", matches ? "pass" : "fail");
        };
        const auto text = [](const std::array<int, 3>& pixel)
        { return std::to_string(pixel[0]) + "," + std::to_string(pixel[1]) + "," + std::to_string(pixel[2]); };
        const auto center = [&](const char* name, const SmokeScene& scene, const Color& expected)
        {
            const std::array<int, 3> actual = draw(scene).At(kSize / 2, kSize / 2), wanted = ToDisplay(expected);
            report(name, Difference(actual, wanted), 2, " actual=" + text(actual) + " expected=" + text(wanted));
        };
        const auto atLeast = [&](const char* name, int difference, int needed)
        { report(name, difference >= needed ? 0 : 255, 0, " measured=" + std::to_string(difference)); };
        // `front` drawn with coverage 0.5 must be the mean, in light, of the scene without it and
        // the scene where it is solid. The solid picture has the same light, shadow and haze.
        const auto halfway = [&](const char* name, const SmokeScene& without, const Part& front)
        {
            SmokeScene opaque = without, blended = without;
            opaque.Parts.push_back(front);
            opaque.Parts.back().Materials = { litOpaque };
            blended.Parts.insert(blended.Parts.begin(), front);
            blended.Parts.front().Materials = { litHalf };
            const Picture behind = draw(without), solidFront = draw(opaque), actual = draw(blended);
            int worst = 0;
            u32 checked = 0, changed = 0;
            for (u32 y = 2; y < kSize - 2; y += 3)
                for (u32 x = 2; x < kSize - 2; x += 3)
                {
                    // Edges are averaged after tone mapping, which this check does not model.
                    int contrast = 0;
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx)
                            for (const Picture* picture : { &behind, &solidFront })
                                contrast = std::max(contrast, Difference(picture->At(x, y), picture->At(x + dx, y + dy)));
                    if (contrast > 20)
                        continue;
                    ++checked;
                    changed += Difference(behind.At(x, y), solidFront.At(x, y)) > 20 ? 1 : 0;
                    worst = std::max(worst, Difference(actual.At(x, y),
                        ToDisplay(Mix(ToLinear(behind.At(x, y)), ToLinear(solidFront.At(x, y)), 0.5))));
                }
            report(name, checked > 100 && changed > 60 ? worst : 255, 3,
                " pixels=" + std::to_string(checked) + " covered=" + std::to_string(changed));
        };

        const Part backdrop { quad, { back }, { 0.0, 0.0, 9.0 }, { 9.0f, 9.0f, 1.0f } };
        const Part farPart { quad, { farFilm }, { 0.0, 0.0, 6.0 }, { 3.0f, 3.0f, 1.0f } };
        const Part nearPart { quad, { nearFilm }, { 0.0, 0.0, 3.0 }, { 1.5f, 1.5f, 1.0f } };
        const Color oneLayer = Mix(kBack, kFar, kFarCoverage);
        const Color twoLayers = Mix(oneLayer, kNear, kNearCoverage);
        SceneRenderLight headlight;
        headlight.SourceEntity = 2;
        headlight.PhotometricValue = 3.0;
        headlight.CastsShadows = false;
        SceneRenderLight sun = headlight;
        sun.PhotometricValue = 30000.0;
        sun.Transform.RotationDegrees = { 40.0f, 0.0f, 0.0f };
        sun.CastsShadows = true;

        const std::pair<const char*, SceneRenderingSettings> settings[] {
            { "msaa4-cmaa2", {} },
            { "fxaa", { .SampleCount = 1, .Cleanup = SceneEdgeCleanup::Fxaa } },
            { "none", { .SampleCount = 1, .Cleanup = SceneEdgeCleanup::None } } };
        for (const auto& [name, rendering] : settings)
        {
            settingsName = name;
            if (!Renderer::SetSceneRenderingSettings(rendering) || !Renderer::SetColorPipelineSettings({ 0.0 })
                || !Renderer::SetSceneDebugVisualization({ SceneDebugView::Lit, kInvalidEntityId, false }))
                return finish(false, "settings");

            center("one-layer", { { backdrop, farPart } }, oneLayer);
            center("two-layers-near-first", { { nearPart, farPart, backdrop } }, twoLayers);
            center("two-layers-far-first", { { backdrop, farPart, nearPart } }, twoLayers);
            center("two-parts-of-one-mesh", { { { twoParts, { nearFilm, farFilm }, { 0.0, 0.0, 3.0 }, { 1.5f, 1.5f, 1.0f } }, backdrop } }, twoLayers);
            const double texel = std::pow((180.0 / 255.0 + 0.055) / 1.055, 2.4);
            const Color green { 0.0, texel, 0.0 }, red { texel, 0.0, 0.0 };
            const Part shellPart { shell, { twoSided }, { 0.0, 0.0, 3.0 }, { 1.5f, 1.5f, 1.0f } };
            const Color throughShell = Mix(Mix(kBack, red, 0.5), green, 0.5);
            center("two-sided-back-first", { { shellPart, backdrop } }, throughShell);
            Part mirroredShell = shellPart;
            mirroredShell.Scale.X = -1.5f;
            center("two-sided-mirrored", { { mirroredShell, backdrop } }, throughShell);
            Part oneSidedShell = shellPart;
            oneSidedShell.Materials = { oneSided };
            center("one-sided-front-only", { { oneSidedShell, backdrop } }, Mix(kBack, green, 0.5));

            const Part wall { quad, { back }, { 0.0, 0.0, 3.0 }, { 1.0f, 1.0f, 1.0f } };
            report("behind-an-opaque-object", Difference(draw({ { wall, farPart } }).At(kSize / 2, kSize / 2), ToDisplay(kBack)), 1, "");

            const Part litPart { quad, { litEmpty }, { 0.0, 0.0, 3.0 }, { 1.0f, 1.0f, 1.0f } };
            SmokeScene without { { backdrop }, { headlight } }, with { { backdrop, litPart }, { headlight } };
            report("zero-opacity-leaves-no-film", WorstDifference(draw(without), draw(with)), 0, "");
            with.Parts[1].Materials = { litFull };
            const Picture full = draw(with);
            with.Parts[1].Materials = { litOpaque };
            const Picture opaque = draw(with);
            report("full-opacity-is-solid", WorstDifference(full, opaque), 1, "");
            atLeast("full-opacity-is-visible", WorstDifference(full, draw(without)), 40);
            with.Parts[1] = { solid, { litFull }, { 0.0, 0.0, 4.0 } };
            const Picture fullSolid = draw(with);
            with.Parts[1].Materials = { litOpaque };
            report("full-opacity-default-mesh", WorstDifference(fullSolid, draw(with)), 1, "");

            // A mirror-like view of the light: N = V = L = H. GGX and Smith at that point, F0 0.04.
            constexpr double alpha = 0.5 * 0.5, pi = 3.14159265358979323846;
            constexpr double highlight = 3.0 * 0.04 * 0.25 / (pi * alpha * alpha);
            // Karis' fit of the share of ambient light a surface at roughness 0.5 reflects head on.
            const double r0 = 0.5, r1 = 0.5 * -0.0275 + 0.0425, r2 = 0.5 * -0.572 + 1.04, r3 = 0.5 * 0.022 - 0.04;
            const double fit = std::min(r0 * r0, std::exp2(-9.28)) * r0 + r1;
            const double reflected = 0.04 * (-1.04 * fit + r2) + 1.04 * fit + r3;
            const auto throughGlass = [&](double tint)
            {
                Color result = kBack;
                for (double& channel : result)
                    channel = channel * tint * (1.0 - reflected) + highlight;
                return result;
            };
            SmokeScene glassScene { { backdrop, { quad, { clearGlass }, { 0.0, 0.0, 3.0 } } }, { headlight } };
            // An unlit backdrop keeps the light from the headlight out of the comparison.
            center("clear-glass-keeps-its-highlight", glassScene, throughGlass(1.0));
            glassScene.Parts[1].Materials = { greyGlass };
            Color grey = throughGlass(0.5);
            center("grey-glass-darkens", glassScene, grey);
            glassScene.Parts[1].Materials = { thinGlass };
            center("half-there-glass", glassScene, Mix(kBack, throughGlass(1.0), 0.5));

            if (!Renderer::SetColorPipelineSettings({ 14.0 }))
                return finish(false, "exposure");
            halfway("in-front-of-the-sky", { {}, { sun }, true }, { quad, {}, { 0.0, 1.0, 3.0 }, { 1.4f, 1.4f, 1.0f } });
            SceneRenderLight lamp;
            lamp.SourceEntity = 3;
            lamp.Type = LightType::Point;
            lamp.PhotometricUnit = LightPhotometricUnit::Lumens;
            lamp.PhotometricValue = 3.0e6;
            lamp.Range = 40.0f;
            lamp.Color = { 1.0f, 0.3f, 0.2f };
            lamp.CastsShadows = false;
            SmokeScene outdoors { { { quad, { litOpaque }, { 0.0, 0.0, 400.0 }, { 400.0f, 400.0f, 1.0f } },
                { quad, { litOpaque }, { 0.0, 12.0, 50.0 }, { 6.0f, 6.0f, 1.0f }, true } }, { sun, lamp }, true, 20.0f };
            rendered = rendered && Math::TryDecomposeWorldPosition({ -12.0, -12.0, 54.0 }, Math::WorldGridPolicy {}, outdoors.Lights[1].Transform.Position);
            const Part window { quad, { litHalf }, { 0.0, 0.0, 60.0 }, { 30.0f, 30.0f, 1.0f } };
            halfway("sun-lamp-shadow-sky-light-haze", outdoors, window);
            {
                // Haze lies in front of the glass and behind it. Solid renders give each share: the
                // black pane is the haze in front, `behind` holds all of it.
                const auto withPane = [&](AssetHandle material)
                {
                    SmokeScene scene = outdoors;
                    scene.Parts.push_back(window);
                    scene.Parts.back().Materials = { material };
                    return draw(scene);
                };
                const Picture behind = draw(outdoors), haze = withPane(black), front = withPane(reflectionsOnly), actual = withPane(clearGlass);
                int worst = 0;
                for (u32 y = 12; y < kSize - 12; y += 4)
                {
                    const u32 x = kSize / 2;
                    const Color b = ToLinear(behind.At(x, y)), h = ToLinear(haze.At(x, y)), f = ToLinear(front.At(x, y));
                    Color expected {};
                    for (size_t channel = 0; channel < 3; ++channel)
                        expected[channel] = f[channel] + (1.0 - reflected) * (b[channel] - h[channel]);
                    worst = std::max(worst, Difference(actual.At(x, y), ToDisplay(expected)));
                }
                report("clear-glass-in-haze", worst, 4, " hazeInFront=" + text(haze.At(kSize / 2, kSize / 2)));
            }
            // Each ingredient must matter in that picture, or the comparison proves nothing about it.
            SmokeScene complete = outdoors;
            complete.Parts.push_back(window);
            const Picture reference = draw(complete);
            const auto withoutOne = [&](const char* ingredient, const std::function<void(SmokeScene&)>& remove)
            {
                SmokeScene changed = complete;
                remove(changed);
                atLeast(ingredient, WorstDifference(reference, draw(changed)), 8);
            };
            withoutOne("haze-matters", [](SmokeScene& scene) { scene.HazeStrength = 0.0f; });
            withoutOne("shadow-matters", [](SmokeScene& scene) { scene.Parts[1].CastsShadows = false; });
            withoutOne("lamp-matters", [](SmokeScene& scene) { scene.Lights.pop_back(); });
            withoutOne("window-matters", [](SmokeScene& scene) { scene.Parts.pop_back(); });
        }
        device.WaitIdle();
        vulkanRenderer.Shutdown();
#if defined(_WIN32)
        d3d12.Shutdown();
        color.reset();
        depth.reset();
#endif
        Log::Info("SceneTransparencyReadbackV1 backend=", backendName,
            " settings=msaa4-cmaa2,fxaa,none oracle=hand-computed-and-opaque-renders result=", passed ? "pass" : "fail");
        return finish(passed, "a case above failed");
    }
}
