#include "Engine/Renderer/NVRHI/SceneNormalMapSmoke.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/Log.h"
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
        std::vector<Draw> draws;
        for (size_t index = 0; index < cases.size(); ++index)
        {
            const SurfaceCase& surface = cases[index];
            MeshArtifact mesh = MakeQuad(surface);
            MaterialTextureBindingSet bindings;
            if (!EnsureMeshArtifactTangents(mesh, error) || !runtime->ResolveMaterialTextures(materialHandles[index], bindings, error))
                return fail(std::string(surface.Name) + ": " + error);
            SceneRasterInstance instance;
            instance.MaterialId = 1;
            const Math::Vec3& degrees = surface.RotationDegrees;
            instance.ModelView = Math::Multiply(Math::Multiply(Math::Scale(surface.Scale),
                Math::RotationYawPitchRoll(Math::DegreesToRadians(degrees.Y), Math::DegreesToRadians(degrees.X),
                    Math::DegreesToRadians(degrees.Z))), Math::Translation({ 0.0f, 0.0f, 2.0f }));
            // The view is the identity, so world and view space coincide. Depth only has to stay in range.
            Math::Mat4 projection = Math::Mat4::Identity();
            projection.Values[10] = 0.02f;
            projection.Values[14] = 0.5f;
            instance.ModelViewProjection = Math::Multiply(instance.ModelView, projection);
            SceneSurfaceConstants constants;
            if (!BuildSceneNormalTransform(surface.Scale, degrees, instance.NormalTransform))
                return fail("normal transform");
            instance.NormalViewTransform = instance.NormalTransform;
            if (!TryBuildSceneSurfaceConstants(instance, bindings, false, constants))
                return fail("constants");
            Draw draw;
            draw.Vertices = upload("NormalMapSmoke Vertices", mesh.Vertices.data(),
                mesh.Vertices.size() * sizeof(MeshArtifactVertex), sizeof(MeshArtifactVertex), RHI::BufferUsage::Vertex);
            draw.Indices = upload("NormalMapSmoke Indices", mesh.Indices.data(), mesh.Indices.size() * sizeof(u32),
                sizeof(u32), RHI::BufferUsage::Index);
            draw.Constants = upload("NormalMapSmoke Constants", &constants, sizeof(constants), 0, RHI::BufferUsage::Constant);
            if (!draw.Vertices || !draw.Indices || !draw.Constants)
                return fail("buffers");
            const double offset = (kCell / 2 + 0.5) / kCell * 2.0 - 1.0;
            draw.Expected = ExpectedRadiance(surface, mesh, instance.ModelView, offset, -offset, 1.0);
            draw.WrongHandedness = ExpectedRadiance(surface, mesh, instance.ModelView, offset, -offset, -1.0);
            draws.push_back(std::move(draw));
        }

        RHI::TextureDescription colorDescription;
        colorDescription.DebugName = "SceneNormalMapReadbackV1 Color";
        colorDescription.Extent = { kCell * static_cast<u32>(cases.size()), kCell };
        colorDescription.TextureFormat = RHI::Format::R8G8B8A8Unorm;
        colorDescription.Usage = static_cast<RHI::TextureUsage>(static_cast<u32>(RHI::TextureUsage::RenderTarget)
            | static_cast<u32>(RHI::TextureUsage::CopySource));
        RHI::TextureDescription depthDescription = colorDescription;
        depthDescription.DebugName = "SceneNormalMapReadbackV1 Depth";
        depthDescription.TextureFormat = RHI::Format::D32Float;
        depthDescription.Usage = RHI::TextureUsage::DepthStencil;
        const Scope<RHI::Texture> color = device.CreateTexture(colorDescription);
        const Scope<RHI::Texture> depth = device.CreateTexture(depthDescription);
        const Scope<RHI::CommandList> list = color && depth
            ? device.CreateCommandList(RHI::QueueType::Graphics, "SceneNormalMapReadbackV1") : nullptr;
        RHI::ViewportClear clear;
        clear.Color[0] = clear.Color[1] = clear.Color[2] = 1.0f;
        if (!list || !list->Begin() || !list->BindViewportOutputs(*color, depth.get())
            || !list->TransitionTexture(*color, RHI::ResourceState::RenderTarget)
            || !list->TransitionTexture(*depth, RHI::ResourceState::DepthWrite)
            || !list->ClearViewportOutputs(clear)
            || !list->TransitionTexture(*color, RHI::ResourceState::RenderTarget)
            || !list->TransitionTexture(*depth, RHI::ResourceState::DepthWrite))
            return fail("recording");
        list->SetGraphicsPipeline(*pipeline);
        if (!runtime->GetBindingTable() || !list->BindGraphicsSampledTextureTable(*runtime->GetBindingTable()))
            return fail("texture table");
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
        RHI::TextureReadback readback;
        if (!list->TransitionTexture(*color, RHI::ResourceState::CopySource) || !list->End()
            || !device.SubmitAndWait(*list) || !device.ReadbackTexture(*color, readback))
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
        device.WaitIdle();
        runtime->ReleaseAfterDeviceIdle();
        Renderer::ClearArtifactResolvers();
        std::error_code ignored;
        for (const AssetHandle texture : { normalTexture.Asset, wrongRoleTexture.Asset })
            std::filesystem::remove(GetCookedTextureArtifactPath(texture, TextureTargetProfile::RGBAFallback), ignored);
        Log::Info("SceneNormalMapReadbackV1 backend=", backendName, " cases=", cases.size(),
            " oracle=positions-and-uvs result=", passed ? "pass" : "fail");
        return passed;
    }
}
