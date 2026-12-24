#include "Engine/Renderer/NVRHI/SceneTransparencySmoke.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/Application.h"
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
        constexpr u32 kLayersInStack = 12;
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

        // One see-through or solid mesh with a single part, in view space, and the same triangles
        // for the ray caster below, which knows nothing of passes, draws or depth buffers.
        struct Triangle
        {
            std::array<Math::DVec3, 3> Corners;
            Color Light {};
            double Coverage = 1.0;
            float U = 0.25f;
        };
        using Shape = std::vector<Triangle>;

        Shape Sheet(const std::array<Math::DVec3, 4>& corners, const Color& light, double coverage, float u = 0.25f)
        {
            return { { { corners[0], corners[1], corners[2] }, light, coverage, u },
                { { corners[0], corners[2], corners[3] }, light, coverage, u } };
        }

        Shape Ball(const Math::DVec3& center, double radius, const Color& light, double coverage)
        {
            constexpr int rings = 14, segments = 22;
            constexpr double pi = 3.14159265358979323846;
            const auto at = [&](int ring, int segment)
            {
                const double polar = pi * ring / rings, around = 2.0 * pi * (segment % segments) / segments + 0.1;
                return Math::DVec3 { center.X + radius * std::sin(polar) * std::cos(around),
                    center.Y + radius * std::cos(polar), center.Z + radius * std::sin(polar) * std::sin(around) };
            };
            Shape shape;
            for (int ring = 0; ring < rings; ++ring)
                for (int segment = 0; segment < segments; ++segment)
                {
                    if (ring > 0)
                        shape.push_back({ { at(ring, segment), at(ring, segment + 1), at(ring + 1, segment) }, light, coverage });
                    if (ring + 1 < rings)
                        shape.push_back({ { at(ring, segment + 1), at(ring + 1, segment + 1), at(ring + 1, segment) }, light, coverage });
                }
            return shape;
        }

        // The colour seen through one pixel centre: every surface on the ray, farthest first.
        Color Trace(const std::vector<Shape>& shapes, double x, double y, const Color& background)
        {
            struct Hit { double Depth; size_t Shape; Color Light; double Coverage; };
            std::vector<Hit> hits;
            for (size_t index = 0; index < shapes.size(); ++index)
                for (const Triangle& triangle : shapes[index])
                {
                    // The ray is (x, y, 1) * depth. Solve corner0 + s * e1 + t * e2 = ray.
                    const auto& [a, b, c] = triangle.Corners;
                    const double e1[3] { b.X - a.X, b.Y - a.Y, b.Z - a.Z }, e2[3] { c.X - a.X, c.Y - a.Y, c.Z - a.Z };
                    const double normal[3] { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
                    const double facing = normal[0] * x + normal[1] * y + normal[2];
                    if (std::abs(facing) < 1.0e-12)
                        continue;
                    const double depth = (normal[0] * a.X + normal[1] * a.Y + normal[2] * a.Z) / facing;
                    const double p[3] { x * depth - a.X, y * depth - a.Y, depth - a.Z };
                    const auto dot = [](const double (&l)[3], const double (&r)[3]) { return l[0] * r[0] + l[1] * r[1] + l[2] * r[2]; };
                    const double d11 = dot(e1, e1), d12 = dot(e1, e2), d22 = dot(e2, e2), p1 = dot(p, e1), p2 = dot(p, e2);
                    const double scale = d11 * d22 - d12 * d12;
                    const double s = (d22 * p1 - d12 * p2) / scale, t = (d11 * p2 - d12 * p1) / scale;
                    if (depth <= 0.1 || s < -1.0e-9 || t < -1.0e-9 || s + t > 1.0 + 1.0e-9)
                        continue;
                    // A ray through a shared edge hits both triangles of one surface.
                    if (std::none_of(hits.begin(), hits.end(), [&](const Hit& hit)
                        { return hit.Shape == index && std::abs(hit.Depth - depth) < 1.0e-7; }))
                        hits.push_back({ depth, index, triangle.Light, triangle.Coverage });
                }
            std::sort(hits.begin(), hits.end(), [](const Hit& left, const Hit& right) { return left.Depth > right.Depth; });
            Color result = background;
            for (const Hit& hit : hits)
                result = Mix(result, hit.Light, hit.Coverage);
            return result;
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
        const AssetHandle halfBlack = addMaterial("half-black", flat({ 0.0, 0.0, 0.0 }, MaterialAlphaMode::Blend, 0.5f));
        MaterialAsset bright = lit;
        bright.BaseColor = { 0.9f, 0.9f, 0.9f };
        const AssetHandle litBright = addMaterial("lit-bright", bright);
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
        // Half of what enters white milky glass passes through; the grey paint reflects the other half.
        MaterialAsset milky = glass;
        milky.Transmission = 0.5f;
        const AssetHandle milkyGlass = addMaterial("milky-glass", milky);
        milky.Transmission = 0.0f;
        milky.BaseColor = { 0.5f, 0.5f, 0.5f };
        const AssetHandle milkyPaint = addMaterial("milky-paint", milky);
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

        // Scenes whose layering no order of draws can get right, with the colours a ray caster gives.
        constexpr Color kPicture { 0.45, 0.4, 0.5 }, kSolid { 0.5, 0.3, 0.1 };
        const double texelLight = std::pow((180.0 / 255.0 + 0.055) / 1.055, 2.4);
        const Color kGreen { 0.0, texelLight, 0.0 }, kRed { texelLight, 0.0, 0.0 };
        const auto bothSides = [&](const char* name, const Color& color, float opacity)
        {
            MaterialAsset material = flat(color, opacity < 1.0f ? MaterialAlphaMode::Blend : MaterialAlphaMode::Opaque, opacity);
            material.TwoSided = true;
            return addMaterial(name, material);
        };
        const AssetHandle picture = bothSides("picture", kPicture, 1.0f), solidPaint = bothSides("solid", kSolid, 1.0f);
        const AssetHandle farBoth = bothSides("far-both", kFar, 0.25f), nearBoth = bothSides("near-both", kNear, 0.5f);
        MaterialAsset thin = film;
        thin.Opacity = 0.15f;
        const AssetHandle thinSides = addMaterial("thin-sides", thin);
        struct LayeredScene
        {
            std::string Name;
            SmokeScene Scene;
            std::vector<Shape> Shapes;
            std::vector<Color> Expected;
        };
        std::vector<LayeredScene> layered;
        const auto addLayered = [&](const std::string& name, const std::vector<std::pair<Shape, AssetHandle>>& objects)
        {
            LayeredScene result;
            result.Name = name;
            for (const auto& [shape, material] : objects)
            {
                const std::string meshName = name + std::to_string(result.Shapes.size());
                const AssetHandle handle = addMesh(meshName.c_str(), [&shape](MeshArtifact& mesh)
                {
                    for (const Triangle& triangle : shape)
                        for (const Math::DVec3& corner : triangle.Corners)
                        {
                            MeshArtifactVertex vertex;
                            vertex.Position[0] = static_cast<float>(corner.X);
                            vertex.Position[1] = static_cast<float>(corner.Y);
                            vertex.Position[2] = static_cast<float>(corner.Z);
                            vertex.Normal[0] = vertex.Normal[1] = 0.0f;
                            vertex.Normal[2] = -1.0f;
                            vertex.Color[0] = vertex.Color[1] = vertex.Color[2] = 1.0f;
                            vertex.UV[0] = triangle.U;
                            vertex.UV[1] = 0.5f;
                            mesh.Indices.push_back(static_cast<u32>(mesh.Vertices.size()));
                            mesh.Vertices.push_back(vertex);
                        }
                    mesh.Primitives.push_back({ 0, 0, 0, mesh.Vertices.size() * sizeof(MeshArtifactVertex),
                        0, mesh.Indices.size() * sizeof(u32), 0 });
                });
                result.Scene.Parts.push_back({ handle, { material }, {} });
                result.Shapes.push_back(shape);
            }
            const double halfAngle = std::tan(3.14159265358979323846 / 6.0);
            for (u32 y = 0; y < kSize; ++y)
                for (u32 x = 0; x < kSize; ++x)
                    result.Expected.push_back(Trace(result.Shapes, ((x + 0.5) / kSize * 2.0 - 1.0) * halfAngle,
                        (1.0 - (y + 0.5) / kSize * 2.0) * halfAngle, { 0.0, 0.0, 0.0 }));
            layered.push_back(std::move(result));
        };
        const auto upright = [](double x0, double x1, double y, double z0, double z1) -> std::array<Math::DVec3, 4>
        { return {{ { x0, -y, z0 }, { x0, y, z0 }, { x1, y, z1 }, { x1, -y, z1 } }}; };
        const std::pair<Shape, AssetHandle> wallpaper { Sheet(upright(-12.0, 12.0, 12.0, 16.0, 16.0), kPicture, 1.0), picture };
        for (int step = 0; step < 4; ++step)
        {
            // The same pair at four places: a crossing that moves by less than a pixel up to half the view.
            const double x = step == 0 ? 0.0 : step == 1 ? 0.01 : step == 2 ? 0.3 : 0.9;
            addLayered("crossing-panes-" + std::to_string(step), {
                { Sheet(upright(x - 1.6, x + 1.6, 1.5, 3.0, 5.0), kNear, 0.5), nearBoth },
                { Sheet(upright(x - 1.6, x + 1.6, 1.5, 5.0, 3.0), kFar, 0.25), farBoth }, wallpaper });
        }
        addLayered("sphere-inside-a-sphere", { { Ball({ 0.0, 0.0, 4.5 }, 1.7, kNear, 0.5), nearBoth },
            { Ball({ 0.1, 0.1, 4.5 }, 0.9, kFar, 0.25), farBoth }, wallpaper });
        addLayered("objects-inside-glass", { { Ball({ 0.0, 0.0, 4.5 }, 1.7, kNear, 0.5), nearBoth },
            { Ball({ -0.5, 0.0, 4.3 }, 0.6, kSolid, 1.0), solidPaint },
            { Sheet(upright(0.2, 1.1, 0.7, 4.0, 4.9), kFar, 0.25), farBoth }, wallpaper });
        // The long pane is centred behind both small ones, and in front of one of them.
        addLayered("long-tilted-pane", { { Sheet(upright(-1.4, 6.0, 1.6, 2.6, 15.0), kNear, 0.5), nearBoth },
            { Sheet(upright(-1.7, -0.8, 0.9, 5.0, 5.0), kFar, 0.25), farBoth },
            { Sheet(upright(0.3, 1.2, 0.9, 3.0, 3.0), kFar, 0.25), farBoth }, wallpaper });
        {
            Shape tangled = Sheet(upright(-1.0, 1.0, 1.0, 3.0, 3.0), kGreen, 0.5, 0.25f);
            for (const Triangle& triangle : Sheet(upright(-2.2, 1.0, 0.8, 5.0, 5.0), kRed, 0.5, 0.75f))
                tangled.push_back(triangle);
            for (const Triangle& triangle : Sheet(upright(-0.8, 1.9, 1.2, 4.6, 3.6), kGreen, 0.5, 0.25f))
                tangled.push_back(triangle);
            tangled.push_back({ { { { -1.5, -1.0, 2.5 }, { 0.0, 1.4, 6.0 }, { 1.5, -1.0, 3.5 } } }, kRed, 0.5, 0.75f });
            addLayered("triangles-of-one-mesh", { { tangled, twoSided }, wallpaper });
        }
        {
            // More surfaces than are ordered one by one. As parts they stay right; as one mesh in
            // the worst order each must still take its share of the light, whatever the order.
            std::vector<std::pair<Shape, AssetHandle>> stack { wallpaper };
            Shape block;
            for (int index = 0; index < static_cast<int>(kLayersInStack); ++index)
            {
                const double z = 3.0 + 0.25 * index;
                const bool green = index % 2 == 0;
                stack.push_back({ Sheet(upright(-0.8, 0.8, 0.8, z, z), green ? kGreen : kRed, 0.15, green ? 0.25f : 0.75f), thinSides });
                for (const Triangle& triangle : Sheet(upright(-0.8, 0.8, 0.8, z, z), kGreen, 0.15))
                    block.push_back(triangle);
            }
            addLayered("twelve-panes", stack);
            addLayered("twelve-sheets-of-one-mesh", { { block, thinSides }, wallpaper });
        }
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

        ClearColor background { 0.0f, 0.0f, 0.0f, 1.0f };
        u64 frameIndex = 0;
        bool rendered = true;
        u32 width = kSize, height = kSize;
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
            view.Camera.Projection = Math::PerspectiveLH(Math::DegreesToRadians(60.0f),
                static_cast<float>(width) / static_cast<float>(height), 0.1f, 1000.0f);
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
                rendered = vulkanRenderer.RenderCurrentSnapshot(width, height, background) && vulkanRenderer.ReadbackColor(picture.Data);
                return picture;
            }
#if defined(_WIN32)
            const u32 samples = ResolveSceneRenderingSettings(device.GetCapabilities()).Active.SampleCount;
            if (!depth || depth->GetDescription().SampleCount != samples || depth->GetDescription().Extent.Width != width)
            {
                device.WaitIdle();
                RHI::TextureDescription description;
                description.DebugName = "SceneTransparencyReadbackV1 Color";
                description.Extent = { width, height };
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
                rendered = Renderer::PrepareCurrentSceneRasterFrame() && d3d12.Render(*color, *depth, width, height, 0, background);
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
        // `actual` must be, in light, what `combine` makes of the scene without the front surface
        // and the scene where it is solid.
        const auto combined = [&](const char* name, const Picture& behind, const Picture& solidFront, const Picture& actual,
            const std::function<Color(const Color&, const Color&)>& combine)
        {
            int worst = -1;
            std::string where;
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
                    const std::array<int, 3> wanted = ToDisplay(combine(ToLinear(behind.At(x, y)), ToLinear(solidFront.At(x, y))));
                    if (const int difference = Difference(actual.At(x, y), wanted); difference > worst)
                    {
                        worst = difference;
                        where = " at=" + std::to_string(x) + "," + std::to_string(y) + " behind=" + text(behind.At(x, y))
                            + " solid=" + text(solidFront.At(x, y)) + " actual=" + text(actual.At(x, y)) + " expected=" + text(wanted);
                    }
                }
            report(name, checked > 100 && changed > 60 ? worst : 255, 3,
                " pixels=" + std::to_string(checked) + " covered=" + std::to_string(changed) + where);
        };
        // `front` drawn with coverage 0.5 must be the mean of both. The solid picture has the same
        // light, shadow and haze.
        const auto halfway = [&](const char* name, const SmokeScene& without, const Part& front)
        {
            SmokeScene opaque = without, blended = without;
            opaque.Parts.push_back(front);
            opaque.Parts.back().Materials = { litOpaque };
            blended.Parts.insert(blended.Parts.begin(), front);
            blended.Parts.front().Materials = { litHalf };
            const Picture behind = draw(without), solidFront = draw(opaque), actual = draw(blended);
            combined(name, behind, solidFront, actual, [](const Color& b, const Color& f) { return Mix(b, f, 0.5); });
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

            for (const LayeredScene& scene : layered)
            {
                const Picture actual = draw(scene.Scene);
                std::vector<std::array<int, 3>> wanted;
                for (const Color& light : scene.Expected)
                    wanted.push_back(ToDisplay(light));
                int worst = 0;
                u32 checked = 0, wrong = 0;
                std::string first;
                for (u32 y = 3; y < kSize - 3; ++y)
                    for (u32 x = 3; x < kSize - 3; ++x)
                    {
                        // Edges are averaged after tone mapping, which the ray caster does not model.
                        const std::array<int, 3>& expected = wanted[y * kSize + x];
                        bool inside = true;
                        for (int dy = -2; dy <= 2 && inside; ++dy)
                            for (int dx = -2; dx <= 2; ++dx)
                                inside = inside && Difference(expected, wanted[(y + dy) * kSize + x + dx]) <= 1;
                        if (!inside)
                            continue;
                        ++checked;
                        const int difference = Difference(actual.At(x, y), expected);
                        if (difference > 2 && ++wrong == 1)
                            first = " firstWrong=" + std::to_string(x) + "," + std::to_string(y) + " actual="
                                + text(actual.At(x, y)) + " expected=" + text(expected);
                        worst = std::max(worst, difference);
                    }
                report(scene.Name.c_str(), checked > 1200 ? worst : 255, 2,
                    " pixels=" + std::to_string(checked) + " wrong=" + std::to_string(wrong) + first);
            }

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

            // Ambient occlusion with see-through surfaces: a box against a wall, lit by the sky alone,
            // because the sun stands behind the wall.
            SceneRenderLight sunBehind = sun;
            sunBehind.Transform.RotationDegrees = { 40.0f, 180.0f, 0.0f };
            if (!Renderer::SetColorPipelineSettings({ 12.0 }))
                return finish(false, "exposure");
            const SmokeScene crevice { { { quad, { litBright }, { 0.0, 0.0, 6.0 }, { 6.0f, 6.0f, 1.0f } },
                { solid, { litBright }, { 0.0, 0.0, 5.9 }, { 2.0f, 2.0f, 0.6f } } }, { sunBehind }, true };
            // Within reach of the wall: a pane in the map would take the box's place there.
            const Part pane { quad, { litEmpty }, { 0.0, 0.0, 5.2 }, { 6.0f, 6.0f, 1.0f } };
            const auto withPane = [&](AssetHandle material)
            {
                SmokeScene scene = crevice;
                scene.Parts.push_back(pane);
                scene.Parts.back().Materials = { material };
                return draw(scene);
            };
            // The map is read only where the depths agree. A pane this close to the wall would take
            // the darkness around the box, so it must look like the same pane without occlusion. The
            // box is black here: where it hides the pane, light from both is zero and still adds up.
            SmokeScene darkBox = crevice;
            darkBox.Parts[1].Materials = { black };
            const auto atWall = [&](AssetHandle material)
            {
                SmokeScene scene = darkBox;
                scene.Parts.push_back(pane);
                scene.Parts.back().Materials = { material };
                scene.Parts.back().Position.Z = 5.98;
                return draw(scene);
            };
            const Picture paintAtWall = atWall(litOpaque), milkyPaintAtWall = atWall(milkyPaint);
            // Nothing but glass: there is no solid surface to take occlusion from.
            const SmokeScene glassOnly { { { quad, { litHalf }, { 0.0, 0.0, 3.0 } }, { quad, { clearGlass }, { 0.2, 0.0, 2.9 } } }, { sunBehind }, true };
            const Picture unoccluded = draw(crevice), glassWithout = draw(glassOnly);
            SceneRenderingSettings occluding = rendering;
            occluding.AmbientOcclusion = SceneAmbientOcclusion::High;
            occluding.AmbientOcclusionRadius = 2.0;
            occluding.AmbientOcclusionStrength = 2.0;
            if (!Renderer::SetSceneRenderingSettings(occluding))
                return finish(false, "ambient occlusion settings");
            // First of all, when no frame has drawn the map yet.
            report("glass-alone-has-no-occlusion", WorstDifference(glassWithout, draw(glassOnly)), 0, "");
            const Picture occluded = draw(crevice);
            atLeast("occlusion-matters", WorstDifference(unoccluded, occluded), 20);
            report("empty-pane-leaves-the-occlusion-behind-it", WorstDifference(occluded, withPane(litEmpty)), 0, "");
            halfway("half-pane-over-occlusion", crevice, pane);
            combined("clear-glass-over-occlusion", occluded, withPane(reflectionsOnly), withPane(clearGlass),
                [&](const Color& b, const Color& f)
                {
                    Color result = f;
                    for (size_t channel = 0; channel < 3; ++channel)
                        result[channel] += (1.0 - reflected) * b[channel];
                    return result;
                });
            const Picture behindAtWall = draw(darkBox);
            combined("half-pane-at-the-wall-takes-no-occlusion", behindAtWall, paintAtWall, atWall(litHalf),
                [](const Color& b, const Color& f) { return Mix(b, f, 0.5); });
            combined("milky-glass-at-the-wall-takes-no-occlusion", behindAtWall, milkyPaintAtWall, atWall(milkyGlass),
                [&](const Color& b, const Color& f)
                {
                    Color result = f;
                    for (size_t channel = 0; channel < 3; ++channel)
                        result[channel] += 0.5 * (1.0 - reflected) * b[channel];
                    return result;
                });

            // Metered exposure and a picked background: it is not light, so it keeps its colour
            // beside glass and through it, from the first frame on, however bright the light is.
            RendererColorPipelineSettings automatic;
            automatic.ExposureMode = RendererExposureMode::Automatic;
            if (!Renderer::SetColorPipelineSettings(automatic))
                return finish(false, "automatic exposure");
            background = { 0.2f, 0.4f, 0.1f, 1.0f };
            const Color picked { background.R, background.G, background.B };
            const SmokeScene lamplit { { { quad, { litOpaque }, { -1.2, 0.0, 3.0 }, { 0.5f, 1.7f, 1.0f } },
                { quad, { halfBlack }, { 0.4, 0.0, 3.0 }, { 0.8f, 1.0f, 1.0f } } }, { sun } };
            // Without light first, so that the first lit frame is corrected on the GPU.
            draw({});
            draw({});
            int worstThrough = 0, worstBeside = 0;
            std::string shown;
            for (int frame = 0; frame < 4; ++frame)
            {
                const Picture metered = draw(lamplit);
                const std::array<int, 3> through = metered.At(38, 32), beside = metered.At(60, 32), patch = metered.At(10, 32);
                worstThrough = std::max(worstThrough, Difference(through, ToDisplay(Mix(picked, {}, 0.5))));
                worstBeside = std::max(worstBeside, Difference(beside, ToDisplay(picked)));
                // Sunlight at the exposure of the other scenes would be plain white.
                if (*std::max_element(patch.begin(), patch.end()) < 40 || *std::min_element(patch.begin(), patch.end()) > 235)
                    worstThrough = 255;
                shown += " through=" + text(through) + " beside=" + text(beside) + " lit=" + text(patch);
            }
            report("picked-background-through-glass-while-metered", worstThrough, 2, shown);
            report("picked-background-while-metered", worstBeside, 2, "");
            background = { 0.0f, 0.0f, 0.0f, 1.0f };
        }
        if (Application::Get().GetSpecification().CommandLineArgs.HasFlag("--scene-transparency-cost"))
        {
            width = 2560;
            height = 1440;
            const auto measure = [&](const std::string& name, const SmokeScene& scene)
            {
                std::vector<double> costs, frames, walls;
                for (int frame = 0; frame < 60 && rendered; ++frame)
                {
                    // Recording, waiting and reading back: only the difference between scenes tells something.
                    const auto start = std::chrono::steady_clock::now();
                    draw(scene);
                    const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                    const RendererGpuTimingPublication& timing = Renderer::GetLastRenderGraphTiming();
                    if (frame < 20 || timing.Status != RendererTimingStatus::Ready)
                        continue;
                    double cost = 0.0;
                    for (const RendererPassTiming& pass : timing.Passes)
                        if (pass.Name == "Scene Viewport Graph Transparency")
                            cost = pass.GpuMilliseconds;
                    costs.push_back(cost);
                    frames.push_back(timing.GpuMilliseconds);
                    walls.push_back(wall);
                }
                std::sort(costs.begin(), costs.end());
                std::sort(frames.begin(), frames.end());
                std::sort(walls.begin(), walls.end());
                if (!costs.empty())
                    Log::Info("SceneTransparencyCostV1 backend=", backendName, " settings=", settingsName, " scene=", name,
                        " size=2560x1440 frames=", costs.size(), " passMs min=", costs.front(), " median=", costs[costs.size() / 2],
                        " p90=", costs[costs.size() * 9 / 10], " graphMs median=", frames[frames.size() / 2], " wallMs median=", walls[walls.size() / 2]);
            };
            for (const auto& [name, rendering] : settings)
            {
                settingsName = name;
                Renderer::SetSceneRenderingSettings(rendering);
                measure("none", { { layered.front().Scene.Parts.back() } });
                measure("lit-window", { { backdrop, { quad, { litHalf }, { 0.0, 0.0, 3.0 } } }, { headlight } });
                // Clear glass around a tinted ball, two crossing panes through both, all fully lit.
                SmokeScene hard { { backdrop }, { sun }, true };
                for (const LayeredScene& scene : layered)
                    if (scene.Name == "sphere-inside-a-sphere" || scene.Name == "crossing-panes-0")
                        for (size_t part = 0; part < 2; ++part)
                        {
                            hard.Parts.push_back(scene.Scene.Parts[part]);
                            hard.Parts.back().Materials = { part == 0 ? clearGlass : litHalf };
                        }
                measure("lit-hard-case", hard);
                for (const LayeredScene& scene : layered)
                    if (!scene.Name.starts_with("crossing-panes") || scene.Name.ends_with("0"))
                        measure(scene.Name, scene.Scene);
            }
            passed = passed && rendered;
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
