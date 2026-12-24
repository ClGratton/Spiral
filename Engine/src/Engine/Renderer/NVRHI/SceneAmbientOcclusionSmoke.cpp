#include "Engine/Renderer/NVRHI/SceneAmbientOcclusionSmoke.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneAmbientOcclusionPass.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/TextureRuntimePublication.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <vector>

namespace Engine
{
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kScaleY = 1.7320508;
        struct View
        {
            u32 Width, Height;
            double ScaleX() const { return kScaleY * Height / Width; }
        };
        // Odd on purpose: neither size divides into the guard band or the 4x4 pattern.
        constexpr View kSmall { 259, 193 };
        constexpr View kFull { 2560, 1440 };
        constexpr double kNear = 0.05, kFar = 2000.0;
        constexpr double kRadius = 1.0;
        constexpr u32 kTableCapacity = 8;
        constexpr u32 kRaysPerAxis = 24;

        using D3 = std::array<double, 3>;
        D3 operator+(const D3& a, const D3& b) { return { a[0] + b[0], a[1] + b[1], a[2] + b[2] }; }
        D3 operator-(const D3& a, const D3& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
        D3 operator*(const D3& a, double s) { return { a[0] * s, a[1] * s, a[2] * s }; }
        double Dot(const D3& a, const D3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        D3 Cross(const D3& a, const D3& b)
        {
            return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        }
        D3 Unit(const D3& a) { return a * (1.0 / std::sqrt(Dot(a, a))); }

        enum class Material { Opaque, CutOut, Transparent, Glass };

        // A parallelogram from a corner and two edges; `Hole` is the transparent first half along U.
        struct Patch { D3 Corner, U, V; Material Surface = Material::Opaque; };
        struct Sphere { D3 Center; double Radius; };
        struct TestScene
        {
            const char* Name;
            std::vector<Patch> Patches;
            std::optional<Sphere> Ball;
            // Mean and 95th percentile of the error allowed at Low, Medium and High.
            struct Limit { double Mean, High; };
            std::array<Limit, 3> Limits {};
        };

        std::vector<Patch> Box(const D3& low, const D3& high)
        {
            const D3 x { high[0] - low[0], 0, 0 }, y { 0, high[1] - low[1], 0 }, z { 0, 0, high[2] - low[2] };
            // The winding is mixed: a surface counts from both sides.
            return { { low, x, y }, { low, y, z }, { low, x, z }, { low + z, y, x }, { low + x, y, z }, { low + y, x, z } };
        }

        std::vector<Patch> operator|(std::vector<Patch> a, const std::vector<Patch>& b)
        {
            a.insert(a.end(), b.begin(), b.end());
            return a;
        }

        struct Hit { double Distance = 1.0e30; D3 Normal {}; };

        // The reference knows the shapes themselves, not the triangles, pixels or depths.
        Hit Trace(const TestScene& scene, const D3& origin, const D3& direction)
        {
            Hit hit;
            for (const Patch& patch : scene.Patches)
            {
                if (patch.Surface == Material::Transparent || patch.Surface == Material::Glass)
                    continue;
                const D3 normal = Cross(patch.U, patch.V);
                const double facing = Dot(normal, direction);
                if (std::abs(facing) < 1.0e-12)
                    continue;
                const double distance = Dot(normal, patch.Corner - origin) / facing;
                if (distance <= 1.0e-5 || distance >= hit.Distance)
                    continue;
                const D3 local = origin + direction * distance - patch.Corner;
                const double u = Dot(Cross(local, patch.V), normal) / Dot(normal, normal);
                const double v = Dot(Cross(patch.U, local), normal) / Dot(normal, normal);
                if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0 || (patch.Surface == Material::CutOut && u < 0.5))
                    continue;
                hit = { distance, Unit(normal) };
            }
            if (scene.Ball)
            {
                const D3 local = origin - scene.Ball->Center;
                const double a = Dot(direction, direction), b = Dot(local, direction);
                const double root = b * b - a * (Dot(local, local) - scene.Ball->Radius * scene.Ball->Radius);
                const double distance = (-b - std::sqrt(std::max(root, 0.0))) / a;
                if (root > 0.0 && distance > 1.0e-5 && distance < hit.Distance)
                    hit = { distance, Unit(local + direction * distance) };
            }
            if (Dot(hit.Normal, direction) > 0.0)
                hit.Normal = hit.Normal * -1.0;
            return hit;
        }

        D3 PixelRay(const View& view, double x, double y)
        {
            return { (x / view.Width * 2.0 - 1.0) / view.ScaleX(), (1.0 - y / view.Height * 2.0) / kScaleY, 1.0 };
        }

        // Share of a cosine-weighted hemisphere that is open. A hit counts in full near the point and
        // fades to nothing at the radius, which is what the setting promises.
        double TraceVisibility(const TestScene& scene, const D3& point, const D3& normal)
        {
            const D3 side = Unit(Cross(normal, std::abs(normal[1]) < 0.9 ? D3 { 0, 1, 0 } : D3 { 1, 0, 0 }));
            const D3 up = Cross(normal, side);
            double blocked = 0.0;
            for (u32 i = 0; i < kRaysPerAxis; ++i)
                for (u32 j = 0; j < kRaysPerAxis; ++j)
                {
                    const double r2 = (i + 0.5) / kRaysPerAxis, angle = 2.0 * kPi * (j + 0.5) / kRaysPerAxis;
                    const D3 ray = side * (std::sqrt(r2) * std::cos(angle)) + up * (std::sqrt(r2) * std::sin(angle))
                        + normal * std::sqrt(1.0 - r2);
                    const double distance = Trace(scene, point + normal * 1.0e-6, ray).Distance;
                    blocked += std::clamp((kRadius - distance) / (0.615 * kRadius), 0.0, 1.0);
                }
            return 1.0 - blocked / (kRaysPerAxis * kRaysPerAxis);
        }

        struct Batch { Material Surface; std::vector<MeshArtifactVertex> Vertices; std::vector<u32> Indices; };

        std::vector<Batch> BuildMeshes(const TestScene& scene)
        {
            std::vector<Batch> batches { { Material::Opaque }, { Material::CutOut }, { Material::Transparent }, { Material::Glass } };
            const auto vertex = [](const D3& p, double u, double v)
            {
                MeshArtifactVertex result;
                for (size_t axis = 0; axis < 3; ++axis)
                    result.Position[axis] = static_cast<float>(p[axis]);
                result.UV[0] = static_cast<float>(u);
                result.UV[1] = static_cast<float>(v);
                return result;
            };
            for (const Patch& patch : scene.Patches)
            {
                Batch& batch = batches[static_cast<size_t>(patch.Surface)];
                const u32 first = static_cast<u32>(batch.Vertices.size());
                for (const auto& [u, v] : { std::pair { 0.0, 0.0 }, { 1.0, 0.0 }, { 1.0, 1.0 }, { 0.0, 1.0 } })
                    batch.Vertices.push_back(vertex(patch.Corner + patch.U * u + patch.V * v, u, v));
                for (const u32 index : { 0u, 1u, 2u, 0u, 2u, 3u })
                    batch.Indices.push_back(first + index);
            }
            if (scene.Ball)
            {
                constexpr u32 rings = 96, segments = 192;
                Batch& batch = batches[0];
                const u32 first = static_cast<u32>(batch.Vertices.size());
                for (u32 ring = 0; ring <= rings; ++ring)
                    for (u32 segment = 0; segment <= segments; ++segment)
                    {
                        const double a = kPi * ring / rings, b = 2.0 * kPi * segment / segments;
                        batch.Vertices.push_back(vertex(scene.Ball->Center + D3 { std::sin(a) * std::cos(b), std::cos(a),
                            std::sin(a) * std::sin(b) } * scene.Ball->Radius, 0.0, 0.0));
                    }
                for (u32 ring = 0; ring < rings; ++ring)
                    for (u32 segment = 0; segment < segments; ++segment)
                    {
                        const u32 at = first + ring * (segments + 1) + segment, below = at + segments + 1;
                        batch.Indices.insert(batch.Indices.end(), { at, below, at + 1, at + 1, below, below + 1 });
                    }
            }
            std::erase_if(batches, [](const Batch& batch) { return batch.Indices.empty(); });
            return batches;
        }

        struct Picture
        {
            u32 Width = 0;
            std::vector<float> Texels;
            float Visible(u32 x, u32 y) const { return Texels[(static_cast<size_t>(y) * Width + x) * 2]; }
            float ViewZ(u32 x, u32 y) const { return Texels[(static_cast<size_t>(y) * Width + x) * 2 + 1]; }
        };

        double Percentile(std::vector<double> values, double share)
        {
            if (values.empty())
                return 1.0;
            std::sort(values.begin(), values.end());
            return values[std::min(values.size() - 1, static_cast<size_t>(share * values.size()))];
        }
    }

    bool RunSceneAmbientOcclusionSmoke(RHI::Device& device, std::string_view backendName)
    {
        const auto fail = [&](std::string_view reason)
        {
            Log::Error("SceneAmbientOcclusionReadbackV1 backend=", backendName, " result=fail reason=", reason);
            Renderer::ClearArtifactResolvers();
            return false;
        };
        std::string error;
        AssetRegistry registry;
        MaterialLibrary materials;
        // Transparent on the left, opaque on the right.
        TextureArtifact holeTexture;
        NormalizedTextureSource hole;
        hole.SourcePath = "Engine/Generated/AmbientOcclusionSmoke.rgba8";
        hole.Role = TextureRole::BaseColor;
        hole.ColorSpace = TextureColorSpace::Srgb;
        hole.Width = 2;
        hole.Height = 1;
        hole.Mips = {{ 255, 255, 255, 0, 255, 255, 255, 255 }, { 255, 255, 255, 255 }};
        if (!TextureImporter::CookNormalizedRgba8(hole, registry, TextureTargetProfile::RGBAFallback, holeTexture, error))
            return fail("texture: " + error);
        std::array<AssetHandle, 4> handles {};
        for (size_t index = 0; index < handles.size(); ++index)
        {
            MaterialAsset material;
            material.Name = "Ambient occlusion smoke " + std::to_string(index);
            if (index == static_cast<size_t>(Material::CutOut))
            {
                material.AlphaMode = MaterialAlphaMode::Mask;
                material.Textures.BaseColor = holeTexture.Asset;
                material.Samplers.BaseColor = MaterialTextureSampler::PointClamp;
            }
            else if (index == static_cast<size_t>(Material::Transparent))
                material.AlphaMode = MaterialAlphaMode::Blend;
            else if (index == static_cast<size_t>(Material::Glass))
                material.Transmission = 0.5f;
            handles[index] = registry.RegisterAsset(AssetType::Material,
                "Engine/Generated/AmbientOcclusionSmoke-" + std::to_string(index) + ".spiralmat", material.Name);
            if (!materials.Set(handles[index], material))
                return fail("material");
        }
        Renderer::PublishArtifactResolvers(registry, materials);
        const Scope<TextureRuntimePublication> runtime = TextureRuntimePublication::Create(
            device, TextureTargetProfile::RGBAFallback, 5, kTableCapacity);
        SceneAmbientOcclusionPass pass;
        if (!runtime || !pass.Initialize(device, kTableCapacity))
            return fail("setup");

        const auto upload = [&](const char* name, const void* data, u64 size, u32 stride, RHI::BufferUsage usage) -> Scope<RHI::Buffer>
        {
            RHI::BufferDescription description;
            description.DebugName = name;
            description.SizeBytes = size;
            description.StrideBytes = stride;
            description.Usage = static_cast<RHI::BufferUsage>(static_cast<u32>(usage) | static_cast<u32>(RHI::BufferUsage::CopyDest));
            Scope<RHI::Buffer> buffer = device.CreateBuffer(description);
            return buffer && device.UploadBuffer(*buffer, data, size) ? std::move(buffer) : nullptr;
        };
        const auto render = [&](const View& view, const TestScene& scene, const SceneRenderingSettings& settings, Picture& picture)
        {
            if (!pass.Resize(view.Width, view.Height))
                return false;
            struct Draw { Scope<RHI::Buffer> Vertices, Indices, Constants; u32 Count = 0; };
            std::vector<Draw> draws;
            for (const Batch& batch : BuildMeshes(scene))
            {
                SceneRasterInstance instance;
                instance.MaterialId = 1;
                instance.ModelView = Math::Mat4::Identity();
                Math::Mat4 projection = Math::Mat4::Identity();
                projection.Values[0] = static_cast<float>(view.ScaleX());
                projection.Values[5] = static_cast<float>(kScaleY);
                projection.Values[10] = static_cast<float>(kFar / (kFar - kNear));
                projection.Values[11] = 1.0f;
                projection.Values[14] = static_cast<float>(-kNear * kFar / (kFar - kNear));
                projection.Values[15] = 0.0f;
                instance.ModelViewProjection = projection;
                MaterialTextureBindingSet bindings;
                SceneSurfaceConstants constants;
                if (!BuildSceneNormalTransform({ 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, instance.NormalTransform))
                    return false;
                instance.NormalViewTransform = instance.NormalTransform;
                if (!runtime->ResolveMaterialTextures(handles[static_cast<size_t>(batch.Surface)], bindings, error)
                    || !TryBuildSceneSurfaceConstants(instance, bindings, false, constants))
                    return false;
                draws.push_back({ upload("AmbientOcclusionSmoke Vertices", batch.Vertices.data(),
                        batch.Vertices.size() * sizeof(MeshArtifactVertex), sizeof(MeshArtifactVertex), RHI::BufferUsage::Vertex),
                    upload("AmbientOcclusionSmoke Indices", batch.Indices.data(), batch.Indices.size() * sizeof(u32),
                        sizeof(u32), RHI::BufferUsage::Index),
                    upload("AmbientOcclusionSmoke Constants", &constants, sizeof(constants), 0, RHI::BufferUsage::Constant),
                    static_cast<u32>(batch.Indices.size()) });
                if (!draws.back().Vertices || !draws.back().Indices || !draws.back().Constants)
                    return false;
            }
            const Ref<RHI::Buffer> constants = pass.AcquireConstants(settings, static_cast<float>(view.ScaleX()), static_cast<float>(kScaleY));
            const Scope<RHI::CommandList> list = device.CreateCommandList(RHI::QueueType::Graphics, "SceneAmbientOcclusionReadbackV1");
            const auto drawAll = [&draws](RHI::CommandList& commands)
            {
                for (const Draw& draw : draws)
                {
                    commands.SetVertexBuffer(0, *draw.Vertices);
                    commands.SetIndexBuffer(*draw.Indices, RHI::IndexFormat::Uint32);
                    commands.SetGraphicsConstantBuffer(0, *draw.Constants);
                    commands.DrawIndexed(draw.Count, 1, 0, 0, 0);
                }
            };
            using State = RHI::ResourceState;
            RHI::TextureReadback readback;
            if (!constants || !list || !runtime->GetBindingTable() || !list->Begin()
                || !list->TransitionTexture(pass.GetGeometry(), State::RenderTarget)
                || !list->TransitionTexture(pass.GetDepth(), State::DepthWrite)
                || !pass.RecordGeometry(*list, *runtime->GetBindingTable(), drawAll)
                || !list->TransitionTexture(pass.GetGeometry(), State::ShaderResource)
                || !list->TransitionTexture(pass.GetOcclusion(), State::RenderTarget)
                || !pass.RecordOcclusion(*list, *constants)
                || !list->TransitionTexture(pass.GetOcclusion(), State::ShaderResource)
                || !list->TransitionTexture(pass.GetVisibility(), State::RenderTarget)
                || !pass.RecordDenoise(*list, *constants)
                || !list->TransitionTexture(pass.GetVisibility(), State::CopySource) || !list->End()
                || !device.SubmitAndWait(*list) || !device.ReadbackTexture(pass.GetVisibility(), readback)
                || readback.Data.size() < static_cast<size_t>(readback.RowPitchBytes) * (view.Height - 1) + view.Width * 4)
                return false;
            picture.Width = view.Width;
            picture.Texels.resize(static_cast<size_t>(view.Width) * view.Height * 2);
            for (u32 y = 0; y < view.Height; ++y)
                for (u32 x = 0; x < view.Width * 2; ++x)
                {
                    u16 half = 0;
                    std::memcpy(&half, readback.Data.data() + static_cast<size_t>(y) * readback.RowPitchBytes + x * 2, 2);
                    // Never negative, and values under 2^-14 may read as zero.
                    picture.Texels[(static_cast<size_t>(y) * view.Width) * 2 + x] = half < 0x400 ? 0.0f
                        : std::ldexp(1.0f + (half & 0x3FF) / 1024.0f, (half >> 10) - 15);
                }
            return true;
        };

        const Patch floor { { -40, -1, 0.02 }, { 80, 0, 0 }, { 0, 0, 80 } };
        const Patch wall { { -40, -1, 4 }, { 80, 0, 0 }, { 0, 40, 0 } };
        const Sphere ball { { 0, -0.5, 3 }, 0.5 };
        // The allowed errors are about a quarter above what the method measures, and every scene is
        // dark enough for a map that does nothing to fail.
        const auto makeScenes = [&](const View& view) { return std::vector<TestScene> {
            { "corner", { floor, wall, { { -1.2, -1, 0.02 }, { 0, 0, 40 }, { 0, 40, 0 } } }, {},
                {{ { 0.018, 0.09 }, { 0.0085, 0.040 }, { 0.006, 0.040 } }} },
            { "box-on-floor", std::vector<Patch> { floor } | Box({ -0.6, -1, 2.4 }, { 0.5, -0.1, 3.4 }), {},
                {{ { 0.015, 0.06 }, { 0.0085, 0.032 }, { 0.0065, 0.030 } }} },
            { "sphere-on-floor", { floor }, ball, {{ { 0.014, 0.09 }, { 0.0055, 0.023 }, { 0.004, 0.015 } }} },
            // The side wall stands just outside the picture; the band inside it must still darken.
            { "wall-outside-border", { floor, wall, { { 4.0 / view.ScaleX() + 0.05, -1, 0.02 }, { 0, 0, 40 }, { 0, 40, 0 } } }, {},
                view.Width == kFull.Width ? std::array<TestScene::Limit, 3> {{ { 0.098, 0.153 }, { 0.059, 0.088 }, { 0.05, 0.076 } }}
                    : std::array<TestScene::Limit, 3> {{ { 0.075, 0.145 }, { 0.041, 0.07 }, { 0.032, 0.06 } }} },
            // Panels standing against the wall: one with its front half cut away, one transparent, one of glass.
            { "cut-out-and-transparent", { floor, wall, { { -0.5, -1, 2.4 }, { 0, 0, 1.6 }, { 0, 1.5, 0 }, Material::CutOut },
                { { 0.6, -1, 2.4 }, { 0, 0, 1.6 }, { 0, 1.5, 0 }, Material::Transparent },
                { { 1.2, -1, 2.4 }, { 0, 0, 1.6 }, { 0, 1.5, 0 }, Material::Glass } }, {},
                {{ { 0.018, 0.105 }, { 0.0095, 0.06 }, { 0.005, 0.026 } }} }
        }; };
        bool passed = true;
        SceneRenderingSettings settings = NewProjectSceneRenderingSettings();
        settings.AmbientOcclusionRadius = kRadius;
        settings.AmbientOcclusionStrength = 1.0;
        constexpr std::array qualities { SceneAmbientOcclusion::Low, SceneAmbientOcclusion::Medium, SceneAmbientOcclusion::High };
        for (const View& view : { kSmall, kFull })
        for (const TestScene& scene : makeScenes(view))
        {
            const u32 unit = view.Width / kSmall.Width;
            struct Sample { u32 X, Y; double Visible, ViewZ; };
            std::vector<Sample> samples;
            const bool border = std::string_view(scene.Name) == "wall-outside-border";
            for (u32 y = 1; y < view.Height; y += 7 * unit)
                for (u32 x = border ? view.Width - 12 * unit : 1; x < view.Width; x += border ? unit : 7 * unit)
                {
                    const D3 ray = PixelRay(view, x + 0.5, y + 0.5);
                    const Hit hit = Trace(scene, {}, ray);
                    if (hit.Distance < kFar)
                        samples.push_back({ x, y, TraceVisibility(scene, ray * hit.Distance, hit.Normal), hit.Distance });
                }
            for (const SceneAmbientOcclusion quality : qualities)
            {
                settings.AmbientOcclusion = quality;
                Picture picture;
                if (!render(view, scene, settings, picture))
                    return fail(std::string(scene.Name) + " " + error);
                std::vector<double> errors;
                double sum = 0.0, bias = 0.0, untouched = 0.0;
                u32 wrongDepth = 0;
                for (const Sample& sample : samples)
                {
                    const double difference = picture.Visible(sample.X, sample.Y) - sample.Visible;
                    errors.push_back(std::abs(difference));
                    sum += std::abs(difference);
                    bias += difference;
                    untouched += 1.0 - sample.Visible;
                    wrongDepth += std::abs(picture.ViewZ(sample.X, sample.Y) / sample.ViewZ - 1.0) > 0.002 ? 1 : 0;
                }
                const double count = static_cast<double>(samples.size());
                const TestScene::Limit& limit = scene.Limits[static_cast<size_t>(quality) - 1];
                const double high = Percentile(errors, 0.95);
                const bool matches = !samples.empty() && sum / count <= limit.Mean && high <= limit.High
                    && untouched / count > 1.4 * limit.Mean && wrongDepth <= samples.size() / 100;
                passed = passed && matches;
                Log::Info("SceneAmbientOcclusionCaseV1 backend=", backendName, " case=", scene.Name, " quality=", ToString(quality),
                    " size=", view.Width, "x", view.Height, " points=", samples.size(), " meanError=", sum / count, " p95Error=", high, " bias=", bias / count,
                    " meanDarkness=", untouched / count, " wrongDepth=", wrongDepth, " result=", matches ? "pass" : "fail");
            }
        }

        // Nothing near: an open floor from a hand's width to the horizon, and a wall far behind a ball.
        settings.AmbientOcclusion = SceneAmbientOcclusion::Medium;
        const TestScene open { "open-floor", { { { -200, -0.1, 0.01 }, { 400, 0, 0 }, { 0, 0, 1900 } } }, {} };
        const TestScene behind { "far-wall", { { { -40, -40, 12 }, { 80, 0, 0 }, { 0, 80, 0 } } }, Sphere { { 0, 0, 2 }, 0.4 } };
        for (const TestScene* scene : { &open, &behind })
        {
            Picture picture;
            if (!render(kSmall, *scene, settings, picture))
                return fail(scene->Name);
            float darkest = 1.0f;
            u32 surfaces = 0, worstX = 0, worstY = 0;
            for (u32 y = 0; y < kSmall.Height; ++y)
                for (u32 x = 0; x < kSmall.Width; ++x)
                    if (picture.ViewZ(x, y) > (scene == &behind ? 11.0f : 0.0f))
                    {
                        if (picture.Visible(x, y) < darkest)
                        {
                            darkest = picture.Visible(x, y);
                            worstX = x;
                            worstY = y;
                        }
                        ++surfaces;
                    }
            const bool matches = surfaces > kSmall.Width * kSmall.Height / 4 && darkest >= 0.995f;
            passed = passed && matches;
            Log::Info("SceneAmbientOcclusionCaseV1 backend=", backendName, " case=", scene->Name, " darkest=", darkest,
                " at=", worstX, ",", worstY, " viewZ=", picture.ViewZ(worstX, worstY), " pixels=", surfaces, " result=", matches ? "pass" : "fail");
        }

        // Strength is an exponent: none leaves white, two squares.
        {
            Picture one, none, two;
            const TestScene corner = makeScenes(kSmall).front();
            SceneRenderingSettings changed = settings;
            changed.AmbientOcclusionStrength = 0.0;
            const bool first = render(kSmall, corner, settings, one) && render(kSmall, corner, changed, none);
            changed.AmbientOcclusionStrength = 2.0;
            if (!first || !render(kSmall, corner, changed, two))
                return fail("strength");
            bool matches = true;
            for (u32 y = 0; y < kSmall.Height; ++y)
                for (u32 x = 0; x < kSmall.Width; ++x)
                    matches = matches && none.Visible(x, y) == 1.0f
                        && std::abs(two.Visible(x, y) - one.Visible(x, y) * one.Visible(x, y)) < 1.0e-3f;
            passed = passed && matches;
            Log::Info("SceneAmbientOcclusionCaseV1 backend=", backendName, " case=strength result=", matches ? "pass" : "fail");
        }

        // The camera slides a few tenths of a pixel to a few pixels a frame past the ball and box. The
        // darkness of a fixed point of the floor must not shimmer.
        for (const View& view : { kSmall, kFull })
        {
        std::vector<std::vector<double>> traced;
        for (const SceneAmbientOcclusion quality : qualities)
        {
            settings.AmbientOcclusion = quality;
            constexpr u32 frames = 12;
            std::vector<std::vector<double>> tracks;
            std::vector<D3> points;
            for (double z = 1.8; z < 5.0; z += 0.05)
                for (double x = -1.5; x <= 1.5; x += 0.05)
                    points.push_back({ x, -1.0, z });
            tracks.resize(points.size());
            const bool tracing = traced.empty();
            traced.resize(points.size());
            std::vector<bool> beside(points.size());
            for (u32 frame = 0; frame < frames; ++frame)
            {
                const D3 camera = D3 { 0.0043, 0.0021, 0.0057 } * static_cast<double>(frame);
                TestScene moved { "motion", { floor }, ball };
                moved.Patches = moved.Patches | Box({ 0.7, -1, 2.6 }, { 1.3, -0.3, 3.2 });
                for (Patch& patch : moved.Patches)
                    patch.Corner = patch.Corner - camera;
                moved.Ball->Center = moved.Ball->Center - camera;
                Picture picture;
                if (!render(view, moved, settings, picture))
                    return fail("motion");
                for (size_t index = 0; index < points.size(); ++index)
                {
                    const D3 point = points[index] - camera;
                    const double x = (point[0] * view.ScaleX() / point[2] * 0.5 + 0.5) * view.Width - 0.5;
                    const double y = (0.5 - point[1] * kScaleY / point[2] * 0.5) * view.Height - 0.5;
                    if (x < 1 || y < 1 || x >= view.Width - 2 || y >= view.Height - 2)
                        continue;
                    const u32 left = static_cast<u32>(x), top = static_cast<u32>(y);
                    const double fx = x - left, fy = y - top;
                    double value = 0.0, exact = 0.0;
                    const bool compared = tracing && index % 23 == 0;
                    bool seen = true;
                    for (u32 corner = 0; corner < 4; ++corner)
                    {
                        const u32 px = left + (corner & 1), py = top + (corner >> 1);
                        // Only where all four pixels show the floor.
                        const D3 ray = PixelRay(view, px + 0.5, py + 0.5);
                        const double expected = point[1] / ray[1];
                        seen = seen && std::abs(picture.ViewZ(px, py) / expected - 1.0) < 0.002;
                        const double share = ((corner & 1) ? fx : 1.0 - fx) * ((corner >> 1) ? fy : 1.0 - fy);
                        value += picture.Visible(px, py) * share;
                        if (compared && seen)
                            exact += TraceVisibility(moved, ray * expected, { 0, 1, 0 }) * share;
                    }
                    if (!seen)
                        continue;
                    for (int dy = -3; dy <= 4; ++dy)
                        for (int dx = -3; dx <= 4; ++dx)
                        {
                            const int nx = std::clamp<int>(left + dx, 0, view.Width - 1), ny = std::clamp<int>(top + dy, 0, view.Height - 1);
                            const double expected = point[1] / PixelRay(view, nx + 0.5, ny + 0.5)[1];
                            if (std::abs(picture.ViewZ(nx, ny) / expected - 1.0) >= 0.002)
                                beside[index] = true;
                        }
                    tracks[index].push_back(value);
                    if (compared)
                        traced[index].push_back(exact);
                }
            }
            std::vector<double> changes;
            double darkest = 1.0, largest = 0.0;
            D3 worstAt {};
            for (size_t index = 0; index < tracks.size(); ++index)
                if (const std::vector<double>& track = tracks[index]; track.size() == frames)
                    for (u32 frame = 1; frame < frames; ++frame)
                    {
                        changes.push_back(std::abs(track[frame] - track[frame - 1]));
                        if (changes.back() > largest)
                        {
                            largest = changes.back();
                            worstAt = points[index];
                        }
                        darkest = std::min(darkest, track[frame]);
                    }
            // Reading a slope between pixels moves the reference a little too; the rest is flicker.
            std::vector<double> flicker, slope, openFlicker;
            for (size_t index = 0; index < traced.size(); ++index)
                if (traced[index].size() == frames && tracks[index].size() == frames)
                    for (u32 frame = 1; frame < frames; ++frame)
                    {
                        const double reference = traced[index][frame] - traced[index][frame - 1];
                        slope.push_back(std::abs(reference));
                        flicker.push_back(std::abs(tracks[index][frame] - tracks[index][frame - 1] - reference));
                        if (!beside[index])
                            openFlicker.push_back(flicker.back());
                    }
            const double typical = Percentile(changes, 0.5), high = Percentile(changes, 0.99), worst = Percentile(changes, 1.0);
            const bool matches = changes.size() > 10000 && darkest < 0.6 && typical <= 0.0004
                && !flicker.empty() && Percentile(flicker, 0.99) <= 0.033
                && (view.Width != kFull.Width || high <= std::array { 0.024, 0.0195, 0.0135 }[static_cast<size_t>(quality) - 1]);
            passed = passed && matches;
            Log::Info("SceneAmbientOcclusionMotionV1 backend=", backendName, " quality=", ToString(quality),
                " size=", view.Width, "x", view.Height, " changes=", changes.size(), " medianChange=", typical, " p99Change=", high, " worstChange=", worst,
                " tracedP99=", Percentile(slope, 0.99), " flickerP99=", Percentile(flicker, 0.99), " openFlickerP99=", Percentile(openFlicker, 0.99), " open=", openFlicker.size(), " compared=", flicker.size(),
                " worstAt=", worstAt[0], ",", worstAt[2],
                " darkest=", darkest, " result=", matches ? "pass" : "fail");
        }
        }
        device.WaitIdle();
        runtime->ReleaseAfterDeviceIdle();
        pass.Shutdown();
        Renderer::ClearArtifactResolvers();
        std::error_code ignored;
        std::filesystem::remove(GetCookedTextureArtifactPath(holeTexture.Asset, TextureTargetProfile::RGBAFallback), ignored);
        Log::Info("SceneAmbientOcclusionReadbackV1 backend=", backendName, " scenes=", makeScenes(kSmall).size(),
            " reference=cpu-ray-traced result=", passed ? "pass" : "fail");
        return passed;
    }
}
