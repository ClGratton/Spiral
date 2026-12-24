#include "SurfaceTangentTests.h"

#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Renderer/SceneRasterPreparation.h"
#include "Engine/Renderer/SceneSurfaceConstants.h"
#include "Engine/Renderer/TextureRuntimePublication.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

namespace
{
    using namespace Engine;

    bool Check(bool condition, std::string_view message)
    {
        if (!condition)
            std::cerr << "Surface tangent test failed: " << message << '\n';
        return condition;
    }

    std::filesystem::path TestFile(std::string_view name)
    {
        return std::filesystem::temp_directory_path() / ("SurfaceTangent-"
            + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::string(name));
    }

    std::string ReadText(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    }

    MeshArtifactPrimitive WholeMesh(const MeshArtifact& mesh)
    {
        MeshArtifactPrimitive primitive;
        primitive.VertexByteSize = mesh.Vertices.size() * sizeof(MeshArtifactVertex);
        primitive.IndexByteSize = mesh.Indices.size() * sizeof(u32);
        return primitive;
    }

    // Unit quad in the XY plane facing +Z.
    MeshArtifact Quad(const std::array<std::array<float, 2>, 4>& uv)
    {
        MeshArtifact mesh;
        mesh.Asset = 7;
        mesh.SourcePath = "Assets/TangentQuad.gltf";
        const float corners[4][2] { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        for (size_t index = 0; index < 4; ++index)
        {
            MeshArtifactVertex vertex;
            vertex.Position[0] = corners[index][0];
            vertex.Position[1] = corners[index][1];
            vertex.Normal[2] = 1.0f;
            vertex.UV[0] = uv[index][0];
            vertex.UV[1] = uv[index][1];
            mesh.Vertices.push_back(vertex);
        }
        mesh.Indices = { 0, 1, 2, 0, 2, 3 };
        mesh.Primitives = { WholeMesh(mesh) };
        return mesh;
    }

    bool NearTangent(const MeshArtifactVertex& vertex, const std::array<double, 4>& expected)
    {
        for (size_t component = 0; component < 4; ++component)
            if (std::abs(vertex.Tangent[component] - expected[component]) > 1.0e-5)
                return false;
        return true;
    }

    bool AllTangents(const MeshArtifact& mesh, const std::array<double, 4>& expected)
    {
        for (const MeshArtifactVertex& vertex : mesh.Vertices)
            if (!NearTangent(vertex, expected))
                return false;
        return !mesh.Vertices.empty();
    }
}

namespace SpiralTests
{
    // Oracle: tangent = dP/dU and bitangent = -dP/dV written down by hand for each surface.
    bool TestGeneratedTangentsMatchAnalyticFrames()
    {
        bool passed = true;
        std::string error;
        struct Case { const char* Name; std::array<std::array<float, 2>, 4> Uv; std::array<double, 4> Expected; };
        const Case cases[] {
            // V runs down the image, so -dP/dV = +Y = cross(+Z, +X): positive handedness.
            { "upright", {{ { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } }}, { 1, 0, 0, 1 } },
            { "mirrored U", {{ { 1, 1 }, { 0, 1 }, { 0, 0 }, { 1, 0 } }}, { -1, 0, 0, -1 } },
            { "mirrored V", {{ { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } }}, { 1, 0, 0, -1 } },
            // U climbs +Y and -dP/dV = -X = cross(+Z, +Y).
            { "quarter turn", {{ { 0, 0 }, { 0, 1 }, { 1, 1 }, { 1, 0 } }}, { 0, 1, 0, 1 } }
        };
        for (const Case& test : cases)
        {
            MeshArtifact mesh = Quad(test.Uv);
            passed &= Check(EnsureMeshArtifactTangents(mesh, error) && mesh.Vertices.size() == 4
                && AllTangents(mesh, test.Expected) && ValidateMeshArtifact(mesh, error), std::string(test.Name) + " quad " + error);
        }

        // Left and right halves mirror the texture about the shared middle edge, whose two
        // vertices therefore need one copy per side.
        MeshArtifact halves = Quad(cases[0].Uv);
        for (size_t index = 0; index < 4; ++index)
            halves.Vertices[index].UV[0] = 0.0f;
        for (const float y : { 0.0f, 1.0f })
        {
            MeshArtifactVertex middle;
            middle.Position[0] = 0.5f;
            middle.Position[1] = y;
            middle.Normal[2] = 1.0f;
            middle.UV[0] = 1.0f;
            middle.UV[1] = 1.0f - y;
            halves.Vertices.push_back(middle);
        }
        halves.Indices = { 0, 4, 5, 0, 5, 3, 4, 1, 2, 4, 2, 5 };
        halves.Primitives = { WholeMesh(halves) };
        const MeshArtifact before = halves;
        passed &= Check(EnsureMeshArtifactTangents(halves, error) && halves.Vertices.size() == 8
            && halves.Primitives[0].VertexByteSize == 8 * sizeof(MeshArtifactVertex)
            && ValidateMeshArtifact(halves, error), "mirrored seam splits exactly its two vertices " + error);
        for (size_t corner = 0; corner < halves.Indices.size(); ++corner)
        {
            const MeshArtifactVertex& vertex = halves.Vertices[halves.Indices[corner]];
            const MeshArtifactVertex& original = before.Vertices[before.Indices[corner]];
            passed &= Check(std::memcmp(vertex.Position, original.Position, offsetof(MeshArtifactVertex, Tangent)) == 0,
                "a split corner keeps its position, normal, colour and UV");
            passed &= Check(NearTangent(vertex, corner < 6 ? std::array<double, 4> { 1, 0, 0, 1 }
                : std::array<double, 4> { -1, 0, 0, -1 }), "each half of the mirrored seam keeps its own frame");
        }

        // Smooth open cylinder about Y: dP/dU is the direction of increasing angle everywhere.
        MeshArtifact cylinder;
        cylinder.Asset = 7;
        cylinder.SourcePath = "Assets/TangentCylinder.gltf";
        constexpr u32 segments = 24;
        for (u32 step = 0; step <= segments; ++step)
            for (const float y : { 0.0f, 1.0f })
            {
                const double angle = 6.283185307179586 * step / segments;
                MeshArtifactVertex vertex;
                vertex.Position[0] = vertex.Normal[0] = static_cast<float>(std::cos(angle));
                vertex.Position[2] = vertex.Normal[2] = static_cast<float>(-std::sin(angle));
                vertex.Position[1] = y;
                vertex.UV[0] = static_cast<float>(step) / segments * 3.0f;
                vertex.UV[1] = 1.0f - y;
                cylinder.Vertices.push_back(vertex);
            }
        for (u32 step = 0; step < segments; ++step)
        {
            const u32 low = step * 2;
            cylinder.Indices.insert(cylinder.Indices.end(), { low, low + 2, low + 3, low, low + 3, low + 1 });
        }
        cylinder.Primitives = { WholeMesh(cylinder) };
        passed &= Check(EnsureMeshArtifactTangents(cylinder, error) && cylinder.Vertices.size() == (segments + 1) * 2,
            "a smooth cylinder needs no split " + error);
        for (u32 index = 0; index < cylinder.Vertices.size(); ++index)
        {
            const double angle = 6.283185307179586 * (index / 2) / segments;
            passed &= Check(NearTangent(cylinder.Vertices[index], { -std::sin(angle), 0.0, -std::cos(angle), 1.0 }),
                "cylinder tangent follows the angle");
        }

        // No usable UVs: any unit tangent across the normal will do, but there must be one.
        MeshArtifact flat = Quad({});
        passed &= Check(EnsureMeshArtifactTangents(flat, error) && ValidateMeshArtifact(flat, error)
            && std::abs(flat.Vertices[0].Tangent[2]) < 1.0e-6, "a mesh without UVs gets a frame across its normal " + error);

        MeshArtifact authored = Quad(cases[0].Uv);
        for (MeshArtifactVertex& vertex : authored.Vertices)
        {
            vertex.Tangent[0] = 0.6f;
            vertex.Tangent[1] = 0.8f;
            vertex.Tangent[3] = -1.0f;
        }
        passed &= Check(EnsureMeshArtifactTangents(authored, error) && authored.Vertices.size() == 4
            && AllTangents(authored, { 0.6, 0.8, 0, -1 }), "valid authored tangents are not replaced " + error);

        for (const AssetHandle handle : { AssetHandle { 9 } })
        {
            MeshArtifact cube;
            passed &= Check(CreateDefaultSceneMeshArtifact(handle, cube, error) && cube.Vertices.size() == 24,
                "the default cube keeps its 24 vertices " + error);
        }
        return passed;
    }

    bool TestOldMeshArtifactsGainTangentsWithoutBeingRewritten()
    {
        bool passed = true;
        std::string error;
        // Two primitives. The first is a pair of triangles sharing an edge with mirrored UVs.
        const auto text = [](int version)
        {
            const std::string normal = version == 1 ? "" : "0 0 1 ";
            const u64 stride = version == 1 ? 32 : 44;
            std::string result = "SpiralMeshArtifact " + std::to_string(version) + "\nSource \"Assets/Old.gltf\"\nMeshAsset 18\n"
                + "VertexLayout " + (version == 1 ? "PositionColorUV32F" : "PositionNormalColorUV32F") + "\nVertexStrideBytes "
                + std::to_string(stride) + "\nVertexCount 7\nIndexFormat UInt32\nIndexStrideBytes 4\nIndexCount 9\nPrimitiveCount 2\n"
                + "Primitive 3 0 0 " + std::to_string(stride * 4) + " 0 24\n"
                + "Primitive 4 1 " + std::to_string(stride * 4) + " " + std::to_string(stride * 3) + " 24 12\nVertices\n";
            const char* vertices[7][2] {
                { "-1 0 0 ", "0 1" }, { "0 0 0 ", "1 1" }, { "0 1 0 ", "1 0" }, { "1 0 0 ", "0 1" },
                { "5 0 0 ", "0 1" }, { "6 0 0 ", "1 1" }, { "5 1 0 ", "0 0" } };
            for (const auto& vertex : vertices)
                result += std::string(vertex[0]) + normal + "1 0.5 0.25 " + vertex[1] + "\n";
            return result + "Indices\n0\n1\n2\n1\n3\n2\n4\n5\n6\nEnd\n";
        };
        for (const int version : { 1, 2 })
        {
            const std::string label = "version " + std::to_string(version) + ": ";
            const std::filesystem::path path = TestFile("v" + std::to_string(version) + ".spiralmesh");
            std::ofstream(path, std::ios::binary) << text(version);
            MeshArtifact mesh;
            const bool loaded = LoadMeshArtifact(path, mesh, error);
            passed &= Check(loaded, label + "opens: " + error);
            if (!loaded)
                continue;
            passed &= Check(ReadText(path) == text(version), label + "the file on disk is untouched");
            passed &= Check(mesh.Asset == 18 && mesh.Vertices.size() == 9 && mesh.Indices.size() == 9
                && mesh.Primitives.size() == 2 && mesh.Primitives[0].SourceMeshIndex == 3
                && mesh.Primitives[1].SourcePrimitiveIndex == 1
                && mesh.Primitives[1].VertexByteOffset == 6 * sizeof(MeshArtifactVertex),
                label + "identity survives and only the mirrored edge is split");
            const std::array<double, 4> right { 1, 0, 0, 1 }, left { -1, 0, 0, -1 };
            const double x[9] { -1, 0, 0, 0, 1, 0, 5, 6, 5 };
            for (size_t corner = 0; corner < mesh.Indices.size(); ++corner)
            {
                const MeshArtifactVertex& vertex = mesh.Vertices[mesh.Indices[corner]];
                passed &= Check(vertex.Position[0] == x[corner] && vertex.Normal[2] == 1.0f && vertex.Color[1] == 0.5f
                    && NearTangent(vertex, corner / 3 == 1 ? left : right), label + "corner data and frame");
            }
            const std::filesystem::path saved = TestFile("v3.spiralmesh");
            MeshArtifact again;
            passed &= Check(StoreMeshArtifact(saved, mesh, error) && LoadMeshArtifact(saved, again, error)
                && again.Indices == mesh.Indices && again.Vertices.size() == mesh.Vertices.size()
                && std::memcmp(again.Vertices.data(), mesh.Vertices.data(), mesh.Vertices.size() * sizeof(MeshArtifactVertex)) == 0,
                label + "tangents round trip bit for bit through the current format " + error);
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
            std::filesystem::remove(saved, ignored);
        }
        return passed;
    }

    bool TestInvalidMeshTangentsAreRejected()
    {
        bool passed = true;
        std::string error;
        MeshArtifact valid = Quad({{ { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } }});
        passed &= Check(EnsureMeshArtifactTangents(valid, error) && ValidateMeshArtifact(valid, error), "valid base " + error);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float infinity = std::numeric_limits<float>::infinity();
        const std::array<float, 4> invalid[] {
            { nan, 0, 0, 1 }, { infinity, 0, 0, 1 }, { 1, 0, 0, nan }, { 2, 0, 0, 1 }, { 0.5f, 0, 0, 1 },
            { 1, 0, 0, 0 }, { 1, 0, 0, 0.5f }, { 1, 0, 0, 2 }, { 0, 0, 1, 1 }, { 0, 0, -1, 1 }, { 0, 0, 0, 1 }, { 0, 0, 0, 0 } };
        const std::filesystem::path path = TestFile("invalid.spiralmesh");
        for (const auto& tangent : invalid)
        {
            MeshArtifact mesh = valid;
            std::memcpy(mesh.Vertices[2].Tangent, tangent.data(), sizeof(mesh.Vertices[2].Tangent));
            const MeshArtifact before = mesh;
            const std::string label = "tangent " + std::to_string(tangent[0]) + " " + std::to_string(tangent[2]) + " " + std::to_string(tangent[3]);
            passed &= Check(!ValidateMeshArtifact(mesh, error) && error.find("tangent") != std::string::npos
                && !StoreMeshArtifact(path, mesh, error) && !std::filesystem::exists(path), label + " is not stored");
            passed &= Check(!EnsureMeshArtifactTangents(mesh, error) && std::memcmp(mesh.Vertices.data(), before.Vertices.data(),
                mesh.Vertices.size() * sizeof(MeshArtifactVertex)) == 0, label + " is not silently repaired");
        }
        passed &= Check(StoreMeshArtifact(path, valid, error), "valid mesh stores " + error);
        std::string text = ReadText(path);
        const size_t handedness = text.find(" 1\n", text.find("Vertices\n"));
        text.replace(handedness, 3, " 0\n");
        std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
        MeshArtifact loaded = valid;
        passed &= Check(!LoadMeshArtifact(path, loaded, error) && error.find("tangent") != std::string::npos
            && loaded.Vertices.size() == 4, "a stored handedness of zero is refused on load");
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        return passed;
    }

    bool TestSurfaceFlagsFollowMaterialAndTransform()
    {
        bool passed = true;
        struct Case { Math::Vec3 Scale; bool TwoSided; u32 Flags; };
        for (const Case& test : { Case { { 1, 1, 1 }, false, 0 }, Case { { 1, 1, 1 }, true, 1 }, Case { { -1, 1, 1 }, false, 2 },
            Case { { 2, -3, 0.5f }, true, 3 }, Case { { -1, -1, 1 }, false, 0 }, Case { { -1, -2, -3 }, false, 2 },
            Case { { -0.001f, 0.001f, 0.001f }, false, 2 } })
        {
            SceneRasterInstance instance;
            instance.MaterialId = 1;
            const Math::Vec3 rotation { 20.0f, 130.0f, -40.0f };
            instance.ModelView = Math::Multiply(Math::Scale(test.Scale), Math::RotationYawPitchRoll(2.2f, 0.3f, -0.7f));
            instance.ModelViewProjection = instance.ModelView;
            MaterialTextureBindingSet bindings;
            bindings.Material.TwoSided = test.TwoSided;
            SceneSurfaceConstants constants;
            passed &= Check(BuildSceneNormalTransform(test.Scale, rotation, instance.NormalTransform), "normal transform");
            instance.NormalViewTransform = instance.NormalTransform;
            passed &= Check(TryBuildSceneSurfaceConstants(instance, bindings, false, constants)
                && constants.TextureIndices1[2] == test.Flags && constants.TextureIndices1[3] == 0,
                "surface flags for scale " + std::to_string(test.Scale.X) + " " + std::to_string(test.Scale.Y));
        }
        return passed;
    }
}
