#include "Engine/Renderer/NVRHI/SceneNormalMapSmoke.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/Log.h"
#include "Engine/Renderer/MeshGpuResourceCache.h"
#include "Engine/Renderer/Renderer.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/ShaderLibrary.h"
#include "Engine/Renderer/SlangShaderCompiler.h"
#include "Engine/Renderer/TextureRuntimePublication.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

namespace Engine
{
    namespace
    {
        constexpr u32 kCell = 8;
        constexpr u32 kTableCapacity = 8;
        constexpr std::array<u8, 4> kNormalTexel { 190, 96, 224, 255 };
        constexpr float kAlbedo = 0.5f;

        // One mesh, three materials: an opaque part, a cut-out part whose left half is
        // transparent, and a two-sided normal-mapped part seen from behind.
        constexpr u32 kParts = 3;
        constexpr std::array<std::array<float, 3>, kParts> kPartGlow {{ { 0.2f, 0, 0 }, { 0, 0.2f, 0 }, { 0, 0, 0.2f } }};

        enum class NormalMap { None, Tilted, Broken };

        struct SurfaceCase
        {
            const char* Name;
            NormalMap Map = NormalMap::Tilted;
            Math::Vec3 Scale { 1.0f, 1.0f, 1.0f };
            Math::Vec3 RotationDegrees { 0.0f, 0.0f, 35.0f };
            bool MirroredUv = false;
            bool TwoSided = false;
            float NormalScale = 1.0f;
            // Turns the quad about its own up axis before the model transform.
            double ObjectTiltDegrees = 0.0;
        };

        using D3 = std::array<double, 3>;
        D3 Sub(const D3& a, const D3& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
        D3 Mul(const D3& a, double s) { return { a[0] * s, a[1] * s, a[2] * s }; }
        D3 Add(const D3& a, const D3& b) { return { a[0] + b[0], a[1] + b[1], a[2] + b[2] }; }
        double Dot(const D3& a, const D3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        D3 Unit(const D3& a) { return Mul(a, 1.0 / std::sqrt(Dot(a, a))); }
        D3 Cross(const D3& a, const D3& b)
        {
            return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        }

        MeshArtifact MakeQuad(const SurfaceCase& surface)
        {
            const double tilt = surface.ObjectTiltDegrees * 3.14159265358979323846 / 180.0;
            const D3 right { std::cos(tilt), 0.0, std::sin(tilt) };
            const D3 up { 0.0, 1.0, 0.0 };
            const D3 normal = Cross(up, right);
            MeshArtifact mesh;
            mesh.Asset = 1;
            mesh.SourcePath = "Engine/Generated/NormalMapSmoke.mesh";
            // Bottom-left, top-left, top-right, bottom-right; image V runs downwards.
            const double corners[4][2] { { -1, -1 }, { -1, 1 }, { 1, 1 }, { 1, -1 } };
            for (const auto& corner : corners)
            {
                const D3 position = Add(Mul(right, corner[0] * 6.0), Mul(up, corner[1] * 6.0));
                MeshArtifactVertex vertex;
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    vertex.Position[axis] = static_cast<float>(position[axis]);
                    vertex.Normal[axis] = static_cast<float>(normal[axis]);
                }
                const double u = corner[0] * 0.5 + 0.5;
                vertex.UV[0] = static_cast<float>(surface.MirroredUv ? 1.0 - u : u);
                vertex.UV[1] = static_cast<float>(0.5 - corner[1] * 0.5);
                mesh.Vertices.push_back(vertex);
            }
            mesh.Indices = { 0, 1, 2, 0, 2, 3 };
            mesh.Primitives = {{ 0, 0, 0, 4 * sizeof(MeshArtifactVertex), 0, 6 * sizeof(u32) }};
            return mesh;
        }

        double DirectBrdf(const D3& n, const D3& v, const D3& l)
        {
            // Roughness 1, dielectric, grey albedo, illuminance 4: the shader's preview light.
            const double nv = Dot(n, v), nl = Dot(n, l);
            if (nv <= 0.0 || nl <= 0.0)
                return 0.0;
            constexpr double pi = 3.14159265358979323846;
            const D3 h = Unit(Add(v, l));
            const double vh = Dot(v, h);
            // GGX with alpha 1 has a constant distribution and Smith visibility 0.5/(nv+nl).
            const double fresnel = 0.04 + 0.96 * std::pow(1.0 - vh, 5.0);
            const double specular = 1.0 / pi * 0.5 / (nl + nv) * fresnel;
            const double fd90 = 0.5 + 2.0 * vh * vh;
            const double diffuse = kAlbedo / pi * (1.0 + (fd90 - 1.0) * std::pow(1.0 - nl, 5.0))
                * (1.0 + (fd90 - 1.0) * std::pow(1.0 - nv, 5.0));
            return (diffuse + specular) * 4.0 * nl;
        }

        // `bitangentSign` -1 gives the value a wrong handedness would produce.
        double ExpectedRadiance(const SurfaceCase& surface, const MeshArtifact& mesh, const Math::Mat4& modelView,
            double x, double y, double bitangentSign)
        {
            const auto transform = [&](const D3& p)
            {
                const float* m = modelView.Values;
                D3 result {};
                for (size_t axis = 0; axis < 3; ++axis)
                    result[axis] = p[0] * m[axis] + p[1] * m[4 + axis] + p[2] * m[8 + axis] + m[12 + axis];
                return result;
            };
            const auto position = [&](size_t index)
            {
                const float* p = mesh.Vertices[index].Position;
                return D3 { p[0], p[1], p[2] };
            };
            const auto uv = [&](size_t index, size_t axis) { return static_cast<double>(mesh.Vertices[index].UV[axis]); };
            const D3 p0 = transform(position(0));
            const D3 e1 = Sub(transform(position(1)), p0), e2 = Sub(transform(position(2)), p0);
            const double du1 = uv(1, 0) - uv(0, 0), dv1 = uv(1, 1) - uv(0, 1);
            const double du2 = uv(2, 0) - uv(0, 0), dv2 = uv(2, 1) - uv(0, 1);
            const double area = du1 * dv2 - du2 * dv1;
            const D3 alongU = Unit(Mul(Sub(Mul(e1, dv2), Mul(e2, dv1)), 1.0 / area));
            const D3 alongV = Unit(Mul(Sub(Mul(e2, du1), Mul(e1, du2)), 1.0 / area));
            // Outward is the side where a point lifted along the object normal ends up.
            const float* n = mesh.Vertices[0].Normal;
            const D3 lifted = Sub(transform(Add(position(0), D3 { n[0], n[1], n[2] })), p0);
            D3 normal = Unit(Cross(e1, e2));
            if (Dot(normal, lifted) < 0.0)
                normal = Mul(normal, -1.0);
            const D3 point { x, y, p0[2] - (normal[0] * (x - p0[0]) + normal[1] * (y - p0[1])) / normal[2] };
            const D3 view = Unit(Mul(point, -1.0));
            const double side = surface.TwoSided && Dot(normal, view) < 0.0 ? -1.0 : 1.0;
            D3 shading = normal;
            if (surface.Map == NormalMap::Tilted)
            {
                const double tx = (kNormalTexel[0] / 255.0 * 2.0 - 1.0) * surface.NormalScale;
                const double ty = (kNormalTexel[1] / 255.0 * 2.0 - 1.0) * surface.NormalScale;
                const double tz = kNormalTexel[2] / 255.0 * 2.0 - 1.0;
                shading = Unit(Add(Add(Mul(alongU, tx), Mul(alongV, -ty * bitangentSign)), Mul(normal, tz)));
            }
            return DirectBrdf(Mul(shading, side), view, Unit({ 0.96, 0.0, -0.28 }));
        }
    }

    namespace
    {
        // The same dome modelled, and as a normal map on flat quads. The picture of the modelled one
        // is the reference: it uses no tangent, no texture and no normal map convention.
        constexpr u32 kReliefSize = 64;
        constexpr double kReliefHalf = 0.6;
        enum class ReliefUv { Upright, MirroredV, MirroredU, QuarterTurn };
        struct ReliefCell
        {
            const char* Name;
            bool Modelled = false;
            ReliefUv Uv = ReliefUv::Upright;
            float ScaleX = 1.0f;
            // Control: a map with its green channel upside down must not look like the dome.
            bool WrongGreen = false;
        };
        constexpr ReliefCell kReliefCells[] {
            { .Name = "modelled", .Modelled = true },
            { .Name = "mapped" },
            { .Name = "mapped-mirrored-v", .Uv = ReliefUv::MirroredV },
            { .Name = "mapped-mirrored-u", .Uv = ReliefUv::MirroredU },
            { .Name = "mapped-quarter-turn", .Uv = ReliefUv::QuarterTurn },
            { .Name = "mapped-negative-scale", .ScaleX = -1.0f },
            { .Name = "control-wrong-green", .WrongGreen = true }
        };

        // Unit sphere cap over a square, seen along +Z with +X right and +Y up. A dome looks the
        // same mirrored or turned, so one map serves every UV layout.
        MeshArtifact MakeRelief(const ReliefCell& cell)
        {
            const u32 steps = cell.Modelled ? 64 : 1;
            MeshArtifact mesh;
            mesh.Asset = 1;
            mesh.SourcePath = "Engine/Generated/ReliefSmoke.mesh";
            for (u32 row = 0; row <= steps; ++row)
                for (u32 column = 0; column <= steps; ++column)
                {
                    const double u = static_cast<double>(column) / steps, v = static_cast<double>(row) / steps;
                    const double x = (u * 2.0 - 1.0) * kReliefHalf, y = (1.0 - v * 2.0) * kReliefHalf;
                    const double height = std::sqrt(1.0 - x * x - y * y);
                    MeshArtifactVertex vertex;
                    vertex.Position[0] = static_cast<float>(x);
                    vertex.Position[1] = static_cast<float>(y);
                    vertex.Position[2] = cell.Modelled ? static_cast<float>(-height) : 0.0f;
                    vertex.Normal[0] = cell.Modelled ? static_cast<float>(x) : 0.0f;
                    vertex.Normal[1] = cell.Modelled ? static_cast<float>(y) : 0.0f;
                    vertex.Normal[2] = cell.Modelled ? static_cast<float>(-height) : -1.0f;
                    vertex.UV[0] = static_cast<float>(cell.Uv == ReliefUv::QuarterTurn ? v : cell.Uv == ReliefUv::MirroredU ? 1.0 - u : u);
                    vertex.UV[1] = static_cast<float>(cell.Uv == ReliefUv::QuarterTurn ? 1.0 - u : cell.Uv == ReliefUv::MirroredV ? 1.0 - v : v);
                    mesh.Vertices.push_back(vertex);
                }
            for (u32 row = 0; row < steps; ++row)
                for (u32 column = 0; column < steps; ++column)
                {
                    const u32 first = row * (steps + 1) + column, below = first + steps + 1;
                    mesh.Indices.insert(mesh.Indices.end(), { below, first, first + 1, below, first + 1, below + 1 });
                }
            mesh.Primitives = {{ 0, 0, 0, mesh.Vertices.size() * sizeof(MeshArtifactVertex), 0, mesh.Indices.size() * sizeof(u32) }};
            return mesh;
        }

        // glTF 2.0: red points right in the image, green up, blue out of it.
        std::vector<u8> MakeReliefMap(bool wrongGreen)
        {
            std::vector<u8> texels;
            const auto encode = [](double value) { return static_cast<u8>(std::lround((value * 0.5 + 0.5) * 255.0)); };
            for (u32 row = 0; row < kReliefSize; ++row)
                for (u32 column = 0; column < kReliefSize; ++column)
                {
                    const double right = ((column + 0.5) / kReliefSize * 2.0 - 1.0) * kReliefHalf;
                    const double up = (1.0 - (row + 0.5) / kReliefSize * 2.0) * kReliefHalf;
                    texels.insert(texels.end(), { encode(right), encode(wrongGreen ? -up : up),
                        encode(std::sqrt(1.0 - right * right - up * up)), 255 });
                }
            return texels;
        }

        // Moves a 12x12 case quad into the unit cell of one part; `back` turns it about Y.
        MeshArtifact MakePart(const SurfaceCase& surface, u32 part, bool back)
        {
            MeshArtifact mesh = MakeQuad(surface);
            const float turn = back ? -1.0f : 1.0f;
            for (MeshArtifactVertex& vertex : mesh.Vertices)
            {
                vertex.Position[0] = vertex.Position[0] * turn / 6.0f + 2.0f * static_cast<float>(part) - 2.0f;
                vertex.Position[1] /= 6.0f;
                vertex.Position[2] *= turn / 6.0f;
                vertex.Normal[0] *= turn;
                vertex.Normal[2] *= turn;
            }
            return mesh;
        }
    }

    bool RunSceneNormalMapSmoke(RHI::Device& device, std::string_view backendName)
    {
        const std::vector<SurfaceCase> cases {
            { .Name = "no-map", .Map = NormalMap::None },
            { .Name = "map" },
            { .Name = "map-half-scale", .NormalScale = 0.5f },
            // Half a turn puts the reversed relief back towards the light; unlit cases prove nothing.
            { .Name = "mirrored-uv", .RotationDegrees = { 0.0f, 0.0f, 215.0f }, .MirroredUv = true },
            { .Name = "negative-scale", .Scale = { -1.0f, 1.0f, 1.0f }, .RotationDegrees = { 0.0f, 0.0f, 215.0f } },
            { .Name = "nonuniform-scale", .Scale = { 2.0f, 0.7f, 1.0f }, .ObjectTiltDegrees = 30.0 },
            { .Name = "negative-nonuniform", .Scale = { 1.0f, -0.7f, 2.0f }, .ObjectTiltDegrees = 30.0 },
            { .Name = "back-two-sided", .RotationDegrees = { 0.0f, 180.0f, 35.0f }, .TwoSided = true },
            { .Name = "back-two-sided-no-map", .Map = NormalMap::None, .RotationDegrees = { 0.0f, 180.0f, 35.0f }, .TwoSided = true },
            { .Name = "back-two-sided-negative-scale", .Scale = { 1.0f, 1.0f, -1.0f }, .RotationDegrees = { 0.0f, 0.0f, 215.0f }, .TwoSided = true },
            { .Name = "back-one-sided", .Map = NormalMap::None, .RotationDegrees = { 0.0f, 180.0f, 35.0f } },
            { .Name = "front-two-sided", .TwoSided = true },
            { .Name = "broken-map", .Map = NormalMap::Broken }
        };
        const bool vulkan = device.GetCapabilities().ActiveBackend == RHI::Backend::NVRHIVulkan;
        const auto fail = [&](std::string_view reason)
        {
            Log::Error("SceneNormalMapReadbackV1 backend=", backendName, " result=fail reason=", reason);
            Renderer::ClearArtifactResolvers();
            return false;
        };

        const ShaderSourceFile source = ShaderLibrary::LoadSource("Engine/Shaders/EditorViewport.hlsl", "Normal map readback");
        if (source.Status != ShaderSourceStatus::Loaded)
            return fail("shader source");
        // Same constants shape every other EditorViewport client declares.
        const std::string constantsShape =
            "struct{ViewProjection:float32x4x4:row-major@0,NormalTransform:float32x4x4:row-major@64,BaseColorAndAlphaCutoff:float32x4@128,EmissiveAndStrength:float32x4@144,SurfaceFactors:float32x4@160,CallistoFactors:float32x4@176,TextureIndices0:uint32x4@192,TextureIndices1:uint32x4@208,TextureState:uint32x4@224,MaterialState:uint32x4@240,ModelView:float32x4x4:row-major@256,NormalViewTransform:float32x4x4:row-major@320,ShadowViewProjection:float32x4x4:row-major@384,ShadowParameters:float32x4@448,ShadowState:uint32x4@464,SkyIrradianceUpper:float32x4@480,SkyIrradianceLower:float32x4@496}";
        SlangShaderCompiler compiler(std::filesystem::path("output") / "cache" / "shaders");
        std::string error;
        const auto createShader = [&](RHI::ShaderStage stage, const char* entry) -> Scope<RHI::Shader>
        {
            PortableShaderRequest request;
            request.SourceName = source.ResolvedPath.string();
            request.Source = source.Source;
            request.EntryPoint = entry;
            request.Stage = stage;
            request.Defines = { "GE_READ_ONLY_TEXTURE_CAPACITY=" + std::to_string(kTableCapacity) };
#ifdef _WIN32
            request.Targets = { PortableShaderTarget::Dxil, PortableShaderTarget::Spirv };
            request.DownstreamCompilerPackageHash = GE_DXC_PACKAGE_SHA256;
#else
            request.Targets = { PortableShaderTarget::Spirv };
#endif
            request.CompilerIdentity = "Slang";
            request.CompilerVersion = "2026.13.1";
            request.CompilerPackageHash = GE_SLANG_PACKAGE_SHA256;
            request.ExpectedLayout = {
                { "ViewportConstants", 'b', 0, 0, stage, "ConstantBuffer", constantsShape, 1, 512, 0, 0 },
                { "ReadOnlySamplers", 's', 0, 1, stage, "SamplerState", "sampler", kTableCapacity, 0, 0, 0 },
                { "ReadOnlyTextures", 't', 0, 1, stage, "Texture2D", "float32x4", kTableCapacity, 0, 1, 4 }
            };
            if (stage == RHI::ShaderStage::Vertex)
                request.ExpectedVertexInputs = {
                    { "Position", "POSITION", 0, 0, "float32x3", 12, 1, 3 },
                    { "Normal", "NORMAL", 0, 1, "float32x3", 12, 1, 3 },
                    { "Color", "COLOR", 0, 2, "float32x3", 12, 1, 3 },
                    { "UV", "TEXCOORD", 0, 3, "float32x2", 8, 1, 2 },
                    { "Tangent", "TANGENT", 0, 4, "float32x4", 16, 1, 4 }
                };
            const PortableShaderPackage package = compiler.Compile(request);
            for (const PortableShaderDiagnostic& diagnostic : package.Diagnostics)
                Log::Error("SceneNormalMapReadbackV1 ", entry, " diagnostic: ", diagnostic.Message);
            if (!PortableShaderContract::ValidatePackage(request, package, error))
                return nullptr;
            RHI::ShaderDescription description;
            description.DebugName = std::string("SceneNormalMapReadbackV1 ") + entry;
            description.SourceName = request.SourceName;
            description.EntryPoint = vulkan ? "main" : entry;
            description.Stage = stage;
            description.BinaryFormat = vulkan ? RHI::ShaderBinaryFormat::Spirv : RHI::ShaderBinaryFormat::Dxil;
            description.Binary = vulkan ? package.Spirv : package.Dxil;
            description.Reflection = package.Reflection;
            return device.CreateShader(description);
        };
        const Scope<RHI::Shader> vertexShader = createShader(RHI::ShaderStage::Vertex, "VSMain");
        const Scope<RHI::Shader> pixelShader = vertexShader ? createShader(RHI::ShaderStage::Pixel, "PSMain") : nullptr;
        if (!pixelShader)
            return fail("shaders: " + error);

        RHI::PipelineDescription pipelineDescription;
        pipelineDescription.DebugName = "SceneNormalMapReadbackV1 Pipeline";
        pipelineDescription.VertexShader = vertexShader.get();
        pipelineDescription.PixelShader = pixelShader.get();
        pipelineDescription.VertexInputs = {
            { "POSITION", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Position) },
            { "NORMAL", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Normal) },
            { "COLOR", 0, RHI::Format::R32G32B32Float, 0, offsetof(MeshArtifactVertex, Color) },
            { "TEXCOORD", 0, RHI::Format::R32G32Float, 0, offsetof(MeshArtifactVertex, UV) },
            { "TANGENT", 0, RHI::Format::R32G32B32A32Float, 0, offsetof(MeshArtifactVertex, Tangent) }
        };
        pipelineDescription.VertexStrideBytes = sizeof(MeshArtifactVertex);
        pipelineDescription.ConstantBufferBindings = {{ 0, 0, RHI::ShaderStage::AllGraphics }};
        pipelineDescription.SampledTextureTable = RHI::SampledTextureTableBinding { kTableCapacity };
        pipelineDescription.ColorFormat = RHI::Format::R8G8B8A8Unorm;
        pipelineDescription.DepthFormat = RHI::Format::D32Float;
        pipelineDescription.RasterCullMode = RHI::CullMode::None;
        const Scope<RHI::Pipeline> pipeline = device.CreatePipeline(pipelineDescription);
        if (!pipeline)
            return fail("pipeline");

        AssetRegistry registry;
        MaterialLibrary materials;
        TextureArtifact normalTexture, wrongRoleTexture;
        NormalizedTextureSource texel;
        texel.SourcePath = "Engine/Generated/NormalMapSmoke.rgba8";
        texel.Role = TextureRole::Normal;
        texel.ColorSpace = TextureColorSpace::Linear;
        texel.Width = texel.Height = 1;
        texel.Mips = {{ kNormalTexel.begin(), kNormalTexel.end() }};
        NormalizedTextureSource wrongRole = texel;
        wrongRole.SourcePath = "Engine/Generated/NormalMapSmokeWrongRole.rgba8";
        wrongRole.Role = TextureRole::Orm;
        if (!TextureImporter::CookNormalizedRgba8(texel, registry, TextureTargetProfile::RGBAFallback, normalTexture, error)
            || !TextureImporter::CookNormalizedRgba8(wrongRole, registry, TextureTargetProfile::RGBAFallback, wrongRoleTexture, error))
            return fail("texture: " + error);
        std::vector<AssetHandle> materialHandles;
        for (const SurfaceCase& surface : cases)
        {
            MaterialAsset material;
            material.Name = surface.Name;
            material.BaseColor = { kAlbedo, kAlbedo, kAlbedo };
            material.Roughness = 1.0f;
            material.NormalScale = surface.NormalScale;
            material.TwoSided = surface.TwoSided;
            if (surface.Map != NormalMap::None)
                material.Textures.Normal = surface.Map == NormalMap::Tilted ? normalTexture.Asset : wrongRoleTexture.Asset;
            materialHandles.push_back(registry.RegisterAsset(AssetType::Material,
                std::string("Engine/Generated/NormalMapSmoke-") + surface.Name + ".spiralmat", surface.Name));
            if (!materials.Set(materialHandles.back(), material))
                return fail("material");
        }
        // No map, the dome's map, and the same map with its green channel upside down.
        std::array<TextureArtifact, 2> reliefTextures;
        std::array<AssetHandle, 3> reliefMaterials {};
        for (size_t index = 0; index < reliefMaterials.size(); ++index)
        {
            MaterialAsset material;
            material.Name = "Relief " + std::to_string(index);
            material.BaseColor = { kAlbedo, kAlbedo, kAlbedo };
            material.Roughness = 1.0f;
            if (index > 0)
            {
                NormalizedTextureSource map = texel;
                map.SourcePath = "Engine/Generated/ReliefSmoke-" + std::to_string(index) + ".rgba8";
                map.Width = map.Height = kReliefSize;
                map.Mips = { MakeReliefMap(index == 2) };
                if (!TextureImporter::CookNormalizedRgba8(map, registry, TextureTargetProfile::RGBAFallback, reliefTextures[index - 1], error))
                    return fail("relief texture: " + error);
                material.Textures.Normal = reliefTextures[index - 1].Asset;
            }
            reliefMaterials[index] = registry.RegisterAsset(AssetType::Material,
                "Engine/Generated/ReliefSmoke-" + std::to_string(index) + ".spiralmat", material.Name);
            if (!materials.Set(reliefMaterials[index], material))
                return fail("relief material");
        }
        const std::array<SurfaceCase, kParts> parts {{ { .Name = "part-opaque", .Map = NormalMap::None },
            { .Name = "part-cut-out", .Map = NormalMap::None }, { .Name = "part-two-sided-mapped", .TwoSided = true } }};
        TextureArtifact cutOutTexture;
        NormalizedTextureSource cutOut;
        cutOut.SourcePath = "Engine/Generated/MaterialSlotSmoke.rgba8";
        cutOut.Role = TextureRole::BaseColor;
        cutOut.ColorSpace = TextureColorSpace::Srgb;
        cutOut.Width = 2;
        cutOut.Height = 1;
        cutOut.Mips = {{ 255, 255, 255, 0, 255, 255, 255, 255 }, { 255, 255, 255, 255 }};
        if (!TextureImporter::CookNormalizedRgba8(cutOut, registry, TextureTargetProfile::RGBAFallback, cutOutTexture, error))
            return fail("cut-out texture: " + error);
        SceneRenderMesh partMesh;
        partMesh.SourceEntity = 1;
        partMesh.MeshAsset = 1;
        for (u32 part = 0; part < kParts; ++part)
        {
            MaterialAsset material;
            material.Name = parts[part].Name;
            material.BaseColor = { kAlbedo, kAlbedo, kAlbedo };
            material.Roughness = 1.0f;
            material.EmissiveColor = { kPartGlow[part][0], kPartGlow[part][1], kPartGlow[part][2] };
            material.EmissiveStrength = 1.0f;
            material.TwoSided = parts[part].TwoSided;
            if (part == 1)
            {
                material.AlphaMode = MaterialAlphaMode::Mask;
                material.Textures.BaseColor = cutOutTexture.Asset;
                material.Samplers.BaseColor = MaterialTextureSampler::PointClamp;
            }
            if (part == 2)
                material.Textures.Normal = normalTexture.Asset;
            const AssetHandle handle = registry.RegisterAsset(AssetType::Material,
                std::string("Engine/Generated/MaterialSlotSmoke-") + parts[part].Name + ".spiralmat", parts[part].Name);
            if (!materials.Set(handle, material))
                return fail("part material");
            if (part == 0)
                partMesh.MaterialAsset = handle;
            else
                partMesh.ExtraMaterialAssets.push_back(handle);
        }
        Renderer::PublishArtifactResolvers(registry, materials);
        const Scope<TextureRuntimePublication> runtime = TextureRuntimePublication::Create(
            device, TextureTargetProfile::RGBAFallback, 5, kTableCapacity);
        if (!runtime)
            return fail("texture runtime");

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
        struct Draw { Scope<RHI::Buffer> Vertices, Indices, Constants; double Expected = 0.0, WrongHandedness = 0.0; };
        // Fills the buffers of one draw at `depth`; `zoom` maps half the picture to 1 / zoom units.
        const auto prepareDraw = [&](const SurfaceCase& surface, MeshArtifact& mesh, AssetHandle material,
            float depth, float zoom, SceneRasterInstance& instance, Draw& draw)
        {
            MaterialTextureBindingSet bindings;
            if (!EnsureMeshArtifactTangents(mesh, error) || !runtime->ResolveMaterialTextures(material, bindings, error))
                return false;
            instance.MaterialId = 1;
            const Math::Vec3& degrees = surface.RotationDegrees;
            instance.ModelView = Math::Multiply(Math::Multiply(Math::Scale(surface.Scale),
                Math::RotationYawPitchRoll(Math::DegreesToRadians(degrees.Y), Math::DegreesToRadians(degrees.X),
                    Math::DegreesToRadians(degrees.Z))), Math::Translation({ 0.0f, 0.0f, depth }));
            // The view is the identity, so world and view space coincide. Depth only has to stay in range.
            Math::Mat4 projection = Math::Mat4::Identity();
            projection.Values[0] = projection.Values[5] = zoom;
            projection.Values[10] = 0.02f;
            projection.Values[14] = 0.5f;
            instance.ModelViewProjection = Math::Multiply(instance.ModelView, projection);
            SceneSurfaceConstants constants;
            if (!BuildSceneNormalTransform(surface.Scale, degrees, instance.NormalTransform))
                return false;
            instance.NormalViewTransform = instance.NormalTransform;
            if (!TryBuildSceneSurfaceConstants(instance, bindings, false, constants))
                return false;
            draw.Vertices = upload("NormalMapSmoke Vertices", mesh.Vertices.data(),
                mesh.Vertices.size() * sizeof(MeshArtifactVertex), sizeof(MeshArtifactVertex), RHI::BufferUsage::Vertex);
            draw.Indices = upload("NormalMapSmoke Indices", mesh.Indices.data(), mesh.Indices.size() * sizeof(u32),
                sizeof(u32), RHI::BufferUsage::Index);
            draw.Constants = upload("NormalMapSmoke Constants", &constants, sizeof(constants), 0, RHI::BufferUsage::Constant);
            return draw.Vertices && draw.Indices && draw.Constants;
        };
        std::vector<Draw> draws;
        for (size_t index = 0; index < cases.size(); ++index)
        {
            const SurfaceCase& surface = cases[index];
            MeshArtifact mesh = MakeQuad(surface);
            SceneRasterInstance instance;
            Draw draw;
            if (!prepareDraw(surface, mesh, materialHandles[index], 2.0f, 1.0f, instance, draw))
                return fail(std::string(surface.Name) + " draw: " + error);
            const double offset = (kCell / 2 + 0.5) / kCell * 2.0 - 1.0;
            draw.Expected = ExpectedRadiance(surface, mesh, instance.ModelView, offset, -offset, 1.0);
            draw.WrongHandedness = ExpectedRadiance(surface, mesh, instance.ModelView, offset, -offset, -1.0);
            draws.push_back(std::move(draw));
        }

        struct ReliefDraw { Draw Buffers; u32 IndexCount = 0; };
        std::vector<ReliefDraw> reliefDraws;
        for (const ReliefCell& cell : kReliefCells)
        {
            MeshArtifact mesh = MakeRelief(cell);
            // Turned so that the light, which has no Y of its own, tells up from down. Far away, so
            // that the height of the modelled dome does not change the view direction.
            SurfaceCase surface { .Name = cell.Name, .Scale = { cell.ScaleX, 1.0f, 1.0f } };
            SceneRasterInstance instance;
            ReliefDraw draw;
            draw.IndexCount = static_cast<u32>(mesh.Indices.size());
            const size_t material = cell.Modelled ? 0 : cell.WrongGreen ? 2 : 1;
            if (!prepareDraw(surface, mesh, reliefMaterials[material], 20.0f, 1.0f / 0.42f, instance, draw.Buffers))
                return fail(std::string(cell.Name) + " draw: " + error);
            reliefDraws.push_back(std::move(draw));
        }

        // The parts go through the same preparation, mesh upload and slot test as a real scene.
        std::array<MeshArtifact, kParts> partMeshes;
        MeshArtifact combined;
        combined.Asset = 1;
        combined.SourcePath = "Engine/Generated/MaterialSlotSmoke.mesh";
        for (u32 part = 0; part < kParts; ++part)
        {
            partMeshes[part] = MakePart(parts[part], part, part == 2);
            const u32 firstVertex = static_cast<u32>(combined.Vertices.size());
            combined.Primitives.push_back({ 0, part, firstVertex * sizeof(MeshArtifactVertex), 4 * sizeof(MeshArtifactVertex),
                combined.Indices.size() * sizeof(u32), 6 * sizeof(u32), part });
            combined.Vertices.insert(combined.Vertices.end(), partMeshes[part].Vertices.begin(), partMeshes[part].Vertices.end());
            for (const u32 index : partMeshes[part].Indices)
                combined.Indices.push_back(firstVertex + index);
        }
        SceneRenderSnapshot snapshot;
        SceneRenderView view;
        view.Camera.Valid = true;
        view.Camera.View = Math::Mat4::Identity();
        view.Camera.Projection = Math::Mat4::Identity();
        // Three unit cells side by side fill the strip.
        view.Camera.Projection.Values[0] = 1.0f / static_cast<float>(kParts);
        view.Camera.Projection.Values[10] = 0.02f;
        view.Camera.Projection.Values[14] = 0.5f;
        view.Camera.ViewProjection = view.Camera.Projection;
        snapshot.Views.push_back(view);
        if (!Math::TryDecomposeWorldPosition({ 0.0, 0.0, 2.0 }, snapshot.WorldGridPolicy, partMesh.Transform.Position))
            return fail("part position");
        snapshot.Meshes.push_back(partMesh);
        const SceneRasterFrame partFrame = PrepareSceneRasterFrame(snapshot);
        MeshGpuResourceCache meshCache(1);
        Ref<const MeshGpuResourceBundle> partBundle;
        if (!EnsureMeshArtifactTangents(combined, error) || !meshCache.Acquire(device, combined, partBundle, error))
            return fail("part mesh: " + error);
        struct PartDraw { MeshGpuPrimitiveRange Range; Scope<RHI::Buffer> Constants; };
        std::vector<PartDraw> partDraws;
        for (const SceneRasterInstance& instance : partFrame.Instances)
        {
            MaterialTextureBindingSet bindings;
            SceneSurfaceConstants constants;
            if (!runtime->ResolveMaterialTextures(instance.MaterialAsset, bindings, error)
                || !TryBuildSceneSurfaceConstants(instance, bindings, false, constants))
                return fail("part constants: " + error);
            for (const MeshGpuPrimitiveRange& range : partBundle->Primitives)
                if (instance.DrawsMaterialSlot(range.MaterialSlot))
                    partDraws.push_back({ range, upload("MaterialSlotSmoke Constants", &constants, sizeof(constants), 0, RHI::BufferUsage::Constant) });
        }
        if (partDraws.size() != kParts || !std::all_of(partDraws.begin(), partDraws.end(), [](const PartDraw& draw) { return draw.Constants != nullptr; }))
            return fail("part draws");

        RHI::TextureDescription colorDescription;
        colorDescription.DebugName = "SceneNormalMapReadbackV1 Color";
        colorDescription.Extent = { kCell * (static_cast<u32>(cases.size()) + kParts), kCell };
        colorDescription.TextureFormat = RHI::Format::R8G8B8A8Unorm;
        colorDescription.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget)
            | static_cast<u32>(RHI::TextureUsage::CopySource));
        RHI::TextureDescription depthDescription = colorDescription;
        depthDescription.DebugName = "SceneNormalMapReadbackV1 Depth";
        depthDescription.TextureFormat = RHI::Format::D32Float;
        depthDescription.Usage = RHI::TextureUsage::DepthStencil;
        const Scope<RHI::Texture> color = device.CreateTexture(colorDescription);
        const Scope<RHI::Texture> depth = device.CreateTexture(depthDescription);
        colorDescription.DebugName = "SceneReliefReadbackV1 Color";
        colorDescription.Extent = { kReliefSize * static_cast<u32>(std::size(kReliefCells)), kReliefSize };
        depthDescription.DebugName = "SceneReliefReadbackV1 Depth";
        depthDescription.Extent = colorDescription.Extent;
        const Scope<RHI::Texture> reliefColor = device.CreateTexture(colorDescription);
        const Scope<RHI::Texture> reliefDepth = device.CreateTexture(depthDescription);
        const Scope<RHI::CommandList> list = color && depth && reliefColor && reliefDepth
            ? device.CreateCommandList(RHI::QueueType::Graphics, "SceneNormalMapReadbackV1") : nullptr;
        RHI::ViewportClear clear;
        clear.Color[0] = clear.Color[1] = clear.Color[2] = 1.0f;
        const auto beginTarget = [&](RHI::Texture& target, RHI::Texture& targetDepth)
        {
            if (!list->BindViewportOutputs(target, &targetDepth)
                || !list->TransitionTexture(target, RHI::ResourceState::RenderTarget)
                || !list->TransitionTexture(targetDepth, RHI::ResourceState::DepthWrite)
                || !list->ClearViewportOutputs(clear)
                || !list->TransitionTexture(target, RHI::ResourceState::RenderTarget)
                || !list->TransitionTexture(targetDepth, RHI::ResourceState::DepthWrite))
                return false;
            list->SetGraphicsPipeline(*pipeline);
            return runtime->GetBindingTable() && list->BindGraphicsSampledTextureTable(*runtime->GetBindingTable());
        };
        if (!list || !list->Begin() || !beginTarget(*color, *depth))
            return fail("recording");
        for (size_t index = 0; index < draws.size(); ++index)
        {
            const int left = static_cast<int>(index * kCell);
            list->SetViewport({ static_cast<float>(left), 0.0f, static_cast<float>(kCell), static_cast<float>(kCell), 0.0f, 1.0f });
            list->SetScissorRect({ left, 0, left + static_cast<int>(kCell), static_cast<int>(kCell) });
            list->SetVertexBuffer(0, *draws[index].Vertices);
            list->SetIndexBuffer(*draws[index].Indices, RHI::IndexFormat::Uint32);
            list->SetGraphicsConstantBuffer(0, *draws[index].Constants);
            list->DrawIndexed(6, 1, 0, 0, 0);
        }
        const u32 partsLeft = kCell * static_cast<u32>(cases.size());
        list->SetViewport({ static_cast<float>(partsLeft), 0.0f, static_cast<float>(kCell * kParts), static_cast<float>(kCell), 0.0f, 1.0f });
        list->SetScissorRect({ static_cast<int>(partsLeft), 0, static_cast<int>(partsLeft + kCell * kParts), static_cast<int>(kCell) });
        list->SetVertexBuffer(0, *partBundle->VertexBuffer);
        list->SetIndexBuffer(*partBundle->IndexBuffer, RHI::IndexFormat::Uint32);
        for (const PartDraw& draw : partDraws)
        {
            list->SetGraphicsConstantBuffer(0, *draw.Constants);
            list->DrawIndexed(draw.Range.IndexCount, 1, draw.Range.FirstIndex, draw.Range.BaseVertex, 0);
        }
        if (!beginTarget(*reliefColor, *reliefDepth))
            return fail("relief recording");
        for (size_t index = 0; index < reliefDraws.size(); ++index)
        {
            const int left = static_cast<int>(index * kReliefSize);
            constexpr int size = static_cast<int>(kReliefSize);
            list->SetViewport({ static_cast<float>(left), 0.0f, static_cast<float>(size), static_cast<float>(size), 0.0f, 1.0f });
            list->SetScissorRect({ left, 0, left + size, size });
            list->SetVertexBuffer(0, *reliefDraws[index].Buffers.Vertices);
            list->SetIndexBuffer(*reliefDraws[index].Buffers.Indices, RHI::IndexFormat::Uint32);
            list->SetGraphicsConstantBuffer(0, *reliefDraws[index].Buffers.Constants);
            list->DrawIndexed(reliefDraws[index].IndexCount, 1, 0, 0, 0);
        }
        RHI::TextureReadback readback, reliefReadback;
        if (!list->TransitionTexture(*color, RHI::ResourceState::CopySource)
            || !list->TransitionTexture(*reliefColor, RHI::ResourceState::CopySource) || !list->End()
            || !device.SubmitAndWait(*list) || !device.ReadbackTexture(*color, readback)
            || !device.ReadbackTexture(*reliefColor, reliefReadback)
            || reliefReadback.Data.size() < static_cast<size_t>(reliefReadback.RowPitchBytes) * (kReliefSize - 1)
                + std::size(kReliefCells) * kReliefSize * 4)
            return fail("submission");

        bool passed = true;
        for (size_t index = 0; index < cases.size(); ++index)
        {
            const size_t offset = (kCell / 2) * static_cast<size_t>(readback.RowPitchBytes) + (index * kCell + kCell / 2) * 4;
            const int actual = offset < readback.Data.size() ? readback.Data[offset] : -1;
            const double expected = draws[index].Expected * 255.0;
            const double wrong = draws[index].WrongHandedness * 255.0;
            // A case whose wrong answer is as good as the right one would prove nothing.
            const bool discriminates = cases[index].Map != NormalMap::Tilted || std::abs(expected - wrong) > 8.0;
            const bool matches = std::abs(actual - expected) <= 2.0 && expected < 250.0 && discriminates;
            passed = passed && matches;
            Log::Info("SceneNormalMapCaseV1 backend=", backendName, " case=", cases[index].Name, " actual=", actual,
                " expected=", expected, " wrongHandedness=", wrong, " result=", matches ? "pass" : "fail");
        }
        bool partsPassed = true;
        Math::Mat4 partView = Math::Translation({ 0.0f, 0.0f, 2.0f });
        // Texel columns 2 and 5 of a cell lie in the left and right half of its quad.
        for (u32 part = 0; part < kParts; ++part)
            for (const u32 column : { 2u, 5u })
            {
                const u32 x = part * kCell + column;
                const size_t offset = (kCell / 2) * static_cast<size_t>(readback.RowPitchBytes) + static_cast<size_t>(partsLeft + x) * 4;
                const double worldX = ((x + 0.5) / (kCell * kParts) * 2.0 - 1.0) * kParts;
                const double radiance = ExpectedRadiance(parts[part], partMeshes[part], partView, worldX, -(1.0 / kCell), 1.0);
                const bool hole = part == 1 && column == 2;
                std::array<int, 3> actual { -1, -1, -1 }, expected {};
                for (size_t channel = 0; channel < 3; ++channel)
                {
                    if (offset + channel < readback.Data.size())
                        actual[channel] = readback.Data[offset + channel];
                    // The clear color is white, which no part reaches.
                    expected[channel] = hole ? 255 : static_cast<int>(std::lround((radiance + kPartGlow[part][channel]) * 255.0));
                    partsPassed = partsPassed && std::abs(actual[channel] - expected[channel]) <= 2 && (hole || expected[channel] < 250)
                        && (hole || radiance > 0.05);
                }
                Log::Info("SceneMaterialSlotCaseV1 backend=", backendName, " part=", parts[part].Name, " column=", column,
                    " actual=", actual[0], ",", actual[1], ",", actual[2], " expected=", expected[0], ",", expected[1], ",", expected[2]);
            }
        bool reliefPassed = true;
        const auto reliefPixel = [&](size_t cell, u32 x, u32 y)
        {
            return static_cast<int>(reliefReadback.Data[static_cast<size_t>(y) * reliefReadback.RowPitchBytes
                + (cell * kReliefSize + x) * 4]);
        };
        for (size_t cell = 1; cell < std::size(kReliefCells); ++cell)
        {
            int worst = 0, brightest = 0;
            u32 outside = 0;
            for (u32 y = 0; y < kReliefSize; ++y)
                for (u32 x = 0; x < kReliefSize; ++x)
                {
                    const int reference = reliefPixel(0, x, y);
                    const int difference = std::abs(reliefPixel(cell, x, y) - reference);
                    worst = std::max(worst, difference);
                    brightest = std::max(brightest, reference);
                    // 8-bit normals and output: two steps of the map plus one of rounding.
                    outside += difference > 3 ? 1 : 0;
                }
            const bool matches = (kReliefCells[cell].WrongGreen ? outside > kReliefSize * kReliefSize / 4 : outside == 0)
                && brightest > 100 && brightest < 250;
            reliefPassed = reliefPassed && matches;
            Log::Info("SceneReliefCaseV1 backend=", backendName, " case=", kReliefCells[cell].Name, " worst=", worst,
                " pixelsOutside=", outside, " brightest=", brightest, " result=", matches ? "pass" : "fail");
        }
        passed = passed && partsPassed && reliefPassed;
        device.WaitIdle();
        partDraws.clear();
        partBundle.reset();
        runtime->ReleaseAfterDeviceIdle();
        Renderer::ClearArtifactResolvers();
        std::error_code ignored;
        for (const AssetHandle texture : { normalTexture.Asset, wrongRoleTexture.Asset, cutOutTexture.Asset,
            reliefTextures[0].Asset, reliefTextures[1].Asset })
            std::filesystem::remove(GetCookedTextureArtifactPath(texture, TextureTargetProfile::RGBAFallback), ignored);
        Log::Info("SceneNormalMapReadbackV1 backend=", backendName, " cases=", cases.size(),
            " oracle=positions-and-uvs result=", passed ? "pass" : "fail");
        Log::Info("SceneMaterialSlotReadbackV1 backend=", backendName, " mesh=one materials=opaque,cut-out,two-sided-mapped result=",
            partsPassed ? "pass" : "fail");
        Log::Info("SceneReliefReadbackV1 backend=", backendName, " cases=", std::size(kReliefCells) - 1,
            " reference=modelled-dome result=", reliefPassed ? "pass" : "fail");
        return passed;
    }
}
