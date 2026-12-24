#include "Engine/Assets/FabGltfCook.h"

#include "Engine/Assets/GltfBounds.h"
#include "Engine/Core/FloatText.h"
#include "Engine/Core/Sha256.h"

#include "cgltf.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <span>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace Engine
{
    namespace
    {
        constexpr std::string_view kMeshRole = "mesh.main";
        constexpr std::string_view kMaterialRole = "material.main";

        struct TextureRoleSpec
        {
            std::string_view SemanticRole;
            std::string_view Label;
            TextureRole Role;
            TextureColorSpace ColorSpace;
            MaterialTextureSlot Slot;
        };

        constexpr std::array<TextureRoleSpec, 4> kTextureRoles { {
            { "texture.base-color", "Base Color", TextureRole::BaseColor, TextureColorSpace::Srgb, MaterialTextureSlot::BaseColor },
            { "texture.orm", "ORM", TextureRole::Orm, TextureColorSpace::Linear, MaterialTextureSlot::Orm },
            { "texture.normal", "Normal", TextureRole::Normal, TextureColorSpace::Linear, MaterialTextureSlot::Normal },
            { "texture.emissive", "Emissive", TextureRole::Emissive, TextureColorSpace::Srgb, MaterialTextureSlot::Emissive }
        } };

        const TextureRoleSpec& GetRoleSpec(TextureRole role)
        {
            for (const TextureRoleSpec& spec : kTextureRoles)
                if (spec.Role == role)
                    return spec;
            return kTextureRoles[0];
        }

        bool IsLowerHex64(std::string_view value)
        {
            return value.size() == 64 && std::all_of(value.begin(), value.end(), [](unsigned char character)
            {
                return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
            });
        }

        std::string SanitizeName(std::string_view value, std::string_view fallback)
        {
            std::string result;
            for (const char character : value)
            {
                if (result.size() >= 128)
                    break;
                const unsigned char byte = static_cast<unsigned char>(character);
                result.push_back(byte >= 0x20 && byte <= 0x7e ? character : '_');
            }
            return result.empty() ? std::string(fallback) : result;
        }

        // The material writer streams six significant digits. Quantizing here
        // makes the in-memory candidate equal to what a reload reads back.
        float QuantizeToMaterialPrecision(float value)
        {
            std::array<char, 48> text {};
            const auto written = std::to_chars(text.data(), text.data() + text.size(), value,
                std::chars_format::general, 6);
            float result = value;
            if (written.ec == std::errc {})
                ParseFloatingPoint({ text.data(), written.ptr }, result);
            return result;
        }

        std::string LogicalPathForRole(std::string_view role)
        {
            std::string path(role);
            const size_t dot = path.find('.');
            if (dot != std::string::npos)
                path[dot] = '/';
            return path;
        }

        const char* ArtifactExtension(AssetType type)
        {
            return type == AssetType::Mesh ? ".spiralmesh"
                : type == AssetType::Material ? ".spiralmat" : ".rgba-fallback.spiraltexture";
        }

        const char* ArtifactDirectory(AssetType type)
        {
            return type == AssetType::Mesh ? "meshes" : type == AssetType::Material ? "materials" : "textures";
        }

        struct PrimitiveInstance
        {
            const cgltf_node* Node = nullptr;
            u32 MeshIndex = 0;
            u32 PrimitiveIndex = 0;
            const cgltf_accessor* Position = nullptr;
            const cgltf_accessor* Normal = nullptr;
            const cgltf_accessor* Tangent = nullptr;
            const cgltf_accessor* Uv = nullptr;
            const cgltf_accessor* Color = nullptr;
            const cgltf_accessor* Indices = nullptr;
            u32 VertexCount = 0;
            // Indices in the file, and after strips and fans became separate triangles.
            u32 SourceIndexCount = 0;
            u32 IndexCount = 0;
            u32 MaterialSlot = 0;
        };

        // Which TEXCOORD set a texture reads and its KHR_texture_transform.
        struct UvMapping
        {
            int Set = 0;
            float Offset[2] { 0.0f, 0.0f };
            float Rotation = 0.0f;
            float Scale[2] { 1.0f, 1.0f };

            bool operator==(const UvMapping&) const = default;
        };

        UvMapping ReadUvMapping(const cgltf_texture_view& view)
        {
            UvMapping mapping;
            mapping.Set = view.texcoord;
            if (view.has_transform)
            {
                const cgltf_texture_transform& transform = view.transform;
                if (transform.has_texcoord)
                    mapping.Set = transform.texcoord;
                std::copy(std::begin(transform.offset), std::end(transform.offset), mapping.Offset);
                mapping.Rotation = transform.rotation;
                std::copy(std::begin(transform.scale), std::end(transform.scale), mapping.Scale);
            }
            return mapping;
        }

        struct ViewInfo
        {
            const cgltf_image* Image = nullptr;
            MaterialTextureSampler Sampler = MaterialTextureSampler::LinearWrap;
        };

        // Vertex colours met by one material. The engine material has one colour, so it gets
        // their value when they are all equal and their average otherwise.
        struct VertexTint
        {
            std::array<double, 3> Sum { 0.0, 0.0, 0.0 };
            std::array<float, 3> Lowest { 1.0f, 1.0f, 1.0f };
            std::array<float, 3> Highest { 0.0f, 0.0f, 0.0f };
            u64 Count = 0;
        };

        // One material slot; no source means the glTF default material.
        struct MaterialSlotSource
        {
            const cgltf_material* Source = nullptr;
            ViewInfo BaseColor, Emissive, Normal, MetallicRoughness, Occlusion;
            // A metallic-roughness image the vertex UVs cannot address; its average is used.
            ViewInfo AveragedMetallicRoughness;
            float AverageMetallic = 1.0f;
            float AverageRoughness = 1.0f;
            // The one mapping baked into the vertex UVs of this material.
            UvMapping Uv;
            VertexTint Tint;
            bool Textured = false;
        };

        // "material.main" is slot 0 and "material.slot-2" slot 2, so a package with one
        // material keeps the roles and handles it always had.
        std::string RoleForSlot(std::string_view mainRole, u32 slot)
        {
            const size_t dot = mainRole.find('.');
            std::string role(mainRole);
            if (slot != 0)
                role = std::string(mainRole.substr(0, dot + 1)) + "slot-" + std::to_string(slot)
                    + (mainRole == kMaterialRole ? "" : std::string(mainRole.substr(dot)));
            return role;
        }

        bool IsNearestFilterFamily(cgltf_filter_type filter)
        {
            return filter == cgltf_filter_type_nearest || filter == cgltf_filter_type_nearest_mipmap_nearest
                || filter == cgltf_filter_type_nearest_mipmap_linear;
        }

        bool IsLinearFilterFamily(cgltf_filter_type filter)
        {
            return filter == cgltf_filter_type_linear || filter == cgltf_filter_type_linear_mipmap_nearest
                || filter == cgltf_filter_type_linear_mipmap_linear;
        }

        bool HasExtension(char* const* names, cgltf_size count, std::string_view wanted)
        {
            return std::any_of(names, names + count,
                [wanted](const char* name) { return name && wanted == name; });
        }

        // Extensions that are implemented, or that a static model loses nothing visible without.
        bool IsHandledExtension(std::string_view name)
        {
            return name == "KHR_texture_transform" || name == "KHR_mesh_quantization"
                || name == "KHR_lights_punctual" || name == "KHR_animation_pointer"
                || name == "KHR_xmp" || name == "KHR_xmp_json_ld" || name.starts_with("KHR_materials_");
        }

        // Extensions that only add a second copy of data the file also holds in plain form.
        bool IsAlternativeStorageExtension(std::string_view name)
        {
            return name == "KHR_draco_mesh_compression" || name == "EXT_meshopt_compression"
                || name == "KHR_meshopt_compression" || name == "KHR_texture_basisu"
                || name == "EXT_texture_webp" || name == "EXT_texture_avif" || name == "MSFT_texture_dds";
        }

        const char* ExplainRequiredExtension(std::string_view name)
        {
            if (name == "KHR_draco_mesh_compression" || name.ends_with("_meshopt_compression"))
                return "the geometry is compressed; use a download or export without mesh compression";
            if (IsAlternativeStorageExtension(name))
                return "the textures are in a format Spiral cannot read; use a download with PNG or JPEG textures";
            if (name == "EXT_mesh_gpu_instancing")
                return "parts of the model are stored once and repeated by the graphics card";
            return "the file says it cannot be shown correctly without this feature";
        }

        double LinearDeterminant(const std::array<double, 16>& m)
        {
            return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2])
                + m[8] * (m[1] * m[6] - m[5] * m[2]);
        }

        bool IsTriangleType(cgltf_primitive_type type)
        {
            return type == cgltf_primitive_type_triangles || type == cgltf_primitive_type_triangle_strip
                || type == cgltf_primitive_type_triangle_fan;
        }

        // Area-weighted normals for the primitives that have none, for meshes the strict shared
        // rule refuses: a triangle without area adds nothing, and a vertex whose triangles cancel
        // out takes the direction of one of them. False when no triangle has any area.
        bool DeriveTolerantNormals(MeshArtifact& mesh)
        {
            bool anyVisible = false;
            for (const MeshArtifactPrimitive& primitive : mesh.Primitives)
            {
                MeshArtifactVertex* vertices = mesh.Vertices.data() + primitive.VertexByteOffset / sizeof(MeshArtifactVertex);
                const u32 firstVertex = static_cast<u32>(primitive.VertexByteOffset / sizeof(MeshArtifactVertex));
                const size_t vertexCount = static_cast<size_t>(primitive.VertexByteSize / sizeof(MeshArtifactVertex));
                const u32* indices = mesh.Indices.data() + primitive.IndexByteOffset / sizeof(u32);
                const size_t indexCount = static_cast<size_t>(primitive.IndexByteSize / sizeof(u32));
                if (vertices[0].Normal[0] != 0.0f || vertices[0].Normal[1] != 0.0f || vertices[0].Normal[2] != 0.0f)
                {
                    anyVisible = true;
                    continue;
                }
                std::vector<std::array<double, 3>> sums(vertexCount), faces(vertexCount);
                for (size_t index = 0; index < indexCount; index += 3)
                {
                    const float* a = vertices[indices[index] - firstVertex].Position;
                    const float* b = vertices[indices[index + 1] - firstVertex].Position;
                    const float* c = vertices[indices[index + 2] - firstVertex].Position;
                    const double ab[3] { double(b[0]) - a[0], double(b[1]) - a[1], double(b[2]) - a[2] };
                    const double ac[3] { double(c[0]) - a[0], double(c[1]) - a[1], double(c[2]) - a[2] };
                    const std::array<double, 3> face { ab[1] * ac[2] - ab[2] * ac[1],
                        ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0] };
                    if (face[0] == 0.0 && face[1] == 0.0 && face[2] == 0.0)
                        continue;
                    anyVisible = true;
                    for (size_t corner = 0; corner < 3; ++corner)
                    {
                        const size_t vertex = indices[index + corner] - firstVertex;
                        faces[vertex] = face;
                        for (size_t axis = 0; axis < 3; ++axis)
                            sums[vertex][axis] += face[axis];
                    }
                }
                for (size_t vertex = 0; vertex < vertexCount; ++vertex)
                {
                    const auto length = [](const std::array<double, 3>& value)
                    {
                        return std::sqrt(value[0] * value[0] + value[1] * value[1] + value[2] * value[2]);
                    };
                    std::array<double, 3> normal = sums[vertex];
                    if (length(normal) <= 1e-6 * length(faces[vertex]))
                        normal = faces[vertex];
                    double scale = length(normal);
                    // Only triangles without area use this vertex, so its normal is never seen.
                    if (scale == 0.0)
                    {
                        normal = { 0.0, 1.0, 0.0 };
                        scale = 1.0;
                    }
                    for (size_t axis = 0; axis < 3; ++axis)
                        vertices[vertex].Normal[axis] = static_cast<float>(normal[axis] / scale);
                }
            }
            return anyVisible;
        }

        class PrepareSession
        {
        public:
            PrepareSession(const LocalPackageSnapshot& snapshot, const FabImportReceipt& declaration,
                const FabGltfPrepareOptions& options)
                : m_Snapshot(snapshot), m_Declaration(declaration), m_Options(options), m_Data(nullptr, cgltf_free)
            {
            }

            // A file on the user's disk: no receipt, and its folder stands in for the package.
            void UseLocalFile(const std::filesystem::path& file) { m_LocalFile = file; }

            bool Run(FabGltfPreparedPackage& out, std::string& error)
            {
                try
                {
                    if (!Execute(out))
                    {
                        error = m_Error.empty() ? "Fab glTF preparation failed" : m_Error;
                        return false;
                    }
                }
                catch (...)
                {
                    error = "Fab glTF preparation failed on an exception or allocation failure";
                    return false;
                }
                error.clear();
                return true;
            }

        private:
            bool Fail(std::string message)
            {
                if (m_Error.empty())
                    m_Error = std::move(message);
                return false;
            }

            // One line for the user about something ignored or approximated. The same text on
            // several materials becomes one line that names them.
            void Note(std::string_view text, const cgltf_material* material = nullptr)
            {
                auto known = std::find_if(m_Notes.begin(), m_Notes.end(),
                    [text](const auto& note) { return note.first == text; });
                if (known == m_Notes.end())
                    known = m_Notes.insert(m_Notes.end(), { std::string(text), {} });
                if (!material)
                    return;
                std::string name = "\"" + SanitizeName(material->name ? material->name : "", "unnamed") + "\"";
                if (std::find(known->second.begin(), known->second.end(), name) == known->second.end())
                    known->second.push_back(std::move(name));
            }

            std::vector<std::string> DescribeNotes() const
            {
                constexpr size_t kNamed = 6;
                std::vector<std::string> lines;
                for (const auto& [text, names] : m_Notes)
                {
                    std::string line = text;
                    for (size_t index = 0; index < std::min(names.size(), kNamed); ++index)
                        line += (index == 0 ? ": " : ", ") + names[index];
                    if (names.size() > kNamed)
                        line += " and " + std::to_string(names.size() - kNamed) + " more";
                    lines.push_back(std::move(line));
                }
                return lines;
            }

            bool Poll()
            {
                if (m_Options.IsCancelled && m_Options.IsCancelled())
                {
                    if (m_Error.empty())
                        m_Error = "Fab glTF preparation was cancelled";
                    return true;
                }
                return false;
            }

            bool Checkpoint(FabGltfStage stage, std::string_view label)
            {
                if (m_Options.TestHook)
                    m_Options.TestHook(stage, label);
                return !Poll();
            }

            bool Execute(FabGltfPreparedPackage& out)
            {
                if (!Checkpoint(FabGltfStage::Started, {}))
                    return false;
                if (!(m_LocalFile.empty() ? CheckDeclaration() : OpenLocalFile()) || !ReadRoot() || !Checkpoint(FabGltfStage::RootRead, {})
                    || !Parse() || !Checkpoint(FabGltfStage::Parsed, {})
                    || !AttachBuffers() || !Checkpoint(FabGltfStage::BuffersLoaded, {})
                    || !CheckDocumentPolicy() || !CollectInstances() || !ResolveMaterials() || !ValidateInstances())
                    return false;

                FabGltfPreparedPackage local;
                if (!BakeGeometry(local.Mesh) || !Checkpoint(FabGltfStage::GeometryBaked, {})
                    || !BuildMaterials(local) || !Checkpoint(FabGltfStage::MaterialBuilt, {})
                    || !AssembleAssets(local))
                    return false;
                local.VertexCount = static_cast<u32>(local.Mesh.Vertices.size());
                local.TriangleCount = static_cast<u32>(m_TotalIndices / 3);
                local.PrimitiveInstanceCount = static_cast<u32>(m_Instances.size());
                local.Notices = DescribeNotes();
                if (!Checkpoint(FabGltfStage::Completed, {}))
                    return false;
                out = std::move(local);
                return true;
            }

            bool CheckDeclaration()
            {
                if (!m_Snapshot.IsValid() || m_Snapshot.GetRootRelativePath().empty())
                    return Fail("local package snapshot is not valid");
                m_RootPath = m_Snapshot.GetRootRelativePath();
                const std::string& rootPath = m_Snapshot.GetRootRelativePath();
                const size_t dot = rootPath.rfind('.');
                std::string extension = dot == std::string::npos ? std::string() : rootPath.substr(dot);
                for (char& character : extension)
                    if (character >= 'A' && character <= 'Z')
                        character = static_cast<char>(character + ('a' - 'A'));
                m_IsGlb = extension == ".glb";
                const FabPackageFormat rootFormat = m_IsGlb ? FabPackageFormat::Glb
                    : extension == ".gltf" ? FabPackageFormat::Gltf : FabPackageFormat::Unknown;
                if (rootFormat == FabPackageFormat::Unknown || m_Declaration.PackageFormat != rootFormat)
                    return Fail("declared package format does not match the snapshot root extension");

                m_StreamId = ComputeFabStreamId(m_Declaration.ProductIdentity,
                    m_Declaration.VersionOrDownloadLabel, m_Declaration.PackageFormat);
                if (m_StreamId.empty())
                    return Fail("Fab product identity, version label or format cannot form a stream id");
                m_GenerationId = ComputeFabGenerationId(m_StreamId, m_Declaration.SourceSha256,
                    m_Snapshot.GetTreeSha256());
                if (m_GenerationId.empty())
                    return Fail("source or expanded-tree SHA-256 cannot form a generation id");
                const auto agrees = [](const std::string& supplied, std::string_view computed)
                {
                    return supplied.empty() || supplied == computed;
                };
                if (!agrees(m_Declaration.StreamId, m_StreamId) || !agrees(m_Declaration.GenerationId, m_GenerationId)
                    || !agrees(m_Declaration.ExpandedTreeSha256, m_Snapshot.GetTreeSha256())
                    || !agrees(m_Declaration.ImporterVersion, kFabGltfImporterVersion)
                    || !agrees(m_Declaration.CookerVersion, kFabGltfCookerVersion)
                    || !m_Declaration.Assets.empty())
                    return Fail("receipt declaration contains values owned by the cook");

                // Exercise every declaration rule now with a single placeholder asset.
                FabImportReceipt probe = m_Declaration;
                probe.StreamId = m_StreamId;
                probe.GenerationId = m_GenerationId;
                probe.ExpandedTreeSha256 = m_Snapshot.GetTreeSha256();
                probe.ImporterVersion = std::string(kFabGltfImporterVersion);
                probe.CookerVersion = std::string(kFabGltfCookerVersion);
                probe.Relation = FabGenerationRelation::Initial;
                probe.RelatedStreamId.clear();
                probe.RelatedGenerationId.clear();
                FabImportedAssetRecord record;
                record.Type = AssetType::Mesh;
                record.SemanticRole = std::string(kMeshRole);
                record.Handle = ComputeFabStableAssetHandle(m_StreamId, record.Type, record.SemanticRole);
                record.LogicalPath = LogicalPathForRole(kMeshRole);
                record.GenerationRelativeCookedPath = "meshes/x";
                record.ArtifactSha256 = std::string(64, '0');
                probe.Assets.push_back(std::move(record));
                std::string declarationError;
                if (!ValidateFabImportReceipt(probe, declarationError))
                    return Fail("receipt declaration is invalid: " + declarationError);

                for (const LocalPackageSnapshotEntry& entry : m_Snapshot.GetEntries())
                    m_Files.emplace(entry.RelativePath, entry.SizeBytes);
                return true;
            }

            bool OpenLocalFile()
            {
                std::string extension = m_LocalFile.extension().string();
                for (char& character : extension)
                    if (character >= 'A' && character <= 'Z')
                        character = static_cast<char>(character + ('a' - 'A'));
                m_IsGlb = extension == ".glb";
                m_RootPath = m_LocalFile.filename().generic_string();
                // Handles from this stream are placeholders; the caller assigns the project's own.
                m_StreamId = std::string(64, '0');
                if (!AddLocalMember(m_RootPath))
                    return Fail("the file could not be read: " + m_RootPath);
                return true;
            }

            bool AddLocalMember(const std::string& relativePath)
            {
                std::error_code error;
                const std::uintmax_t size = std::filesystem::file_size(LocalPath(relativePath), error);
                if (error)
                    return false;
                m_Files.emplace(relativePath, size);
                return true;
            }

            std::filesystem::path LocalPath(std::string_view relativePath) const
            {
                return m_LocalFile.parent_path() / std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
            }

            bool StreamLocalFile(std::string_view relativePath,
                const std::function<bool(std::span<const u8>)>& consume, std::string& error) const
            {
                std::ifstream file(LocalPath(relativePath), std::ios::binary);
                std::vector<u8> chunk(1u << 20);
                while (file)
                {
                    file.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
                    if (file.gcount() > 0 && !consume({ chunk.data(), static_cast<size_t>(file.gcount()) }))
                        break;
                }
                if (file.eof())
                    return true;
                error = "the file could not be read";
                return false;
            }

            bool ReadMember(std::string_view path, std::vector<u8>& bytes)
            {
                const auto found = m_Files.find(std::string(path));
                if (found == m_Files.end())
                    return Fail("glTF dependency is not a member of the snapshot");
                const u64 expected = found->second;
                bytes.clear();
                bytes.reserve(static_cast<size_t>(expected));
                bool cancelled = false;
                std::string readError;
                const std::function<bool(std::span<const u8>)> consume = [&](std::span<const u8> chunk)
                {
                    if (Poll())
                    {
                        cancelled = true;
                        return false;
                    }
                    if (chunk.size() > expected - bytes.size())
                        return false;
                    bytes.insert(bytes.end(), chunk.begin(), chunk.end());
                    return true;
                };
                const bool read = m_LocalFile.empty() ? m_Snapshot.StreamFile(path, consume, readError)
                    : StreamLocalFile(path, consume, readError);
                if (cancelled)
                    return false;
                if (!read || bytes.size() != expected)
                    return Fail((m_LocalFile.empty() ? "snapshot member could not be read: " : "a file of the model could not be read: ")
                        + readError);
                return true;
            }

            bool ReadRoot()
            {
                const auto found = m_Files.find(m_RootPath);
                if (found == m_Files.end() || found->second == 0 || found->second > m_Options.Limits.MaximumRootBytes)
                    return Fail("glTF root is missing, empty or exceeds the configured size limit");
                return ReadMember(m_RootPath, m_Root);
            }

            bool Parse()
            {
                cgltf_options parseOptions {};
                cgltf_data* raw = nullptr;
                const cgltf_result result = cgltf_parse(&parseOptions, m_Root.data(), m_Root.size(), &raw);
                m_Data.reset(raw);
                if (result != cgltf_result_success || !raw)
                    return Fail(m_IsGlb ? "GLB payload is corrupt" : "glTF JSON is corrupt");
                if (raw->file_type != (m_IsGlb ? cgltf_file_type_glb : cgltf_file_type_gltf)
                    || !raw->asset.version || std::strcmp(raw->asset.version, "2.0") != 0)
                    return Fail("glTF container type or asset version is not supported");
                return true;
            }

            static std::string DecodeUri(const char* raw)
            {
                std::string uri(raw);
                const cgltf_size decoded = cgltf_decode_string(uri.data());
                uri.resize(decoded);
                return uri;
            }

            bool ResolveUri(const char* raw, std::string& relativePath)
            {
                const std::string uri = DecodeUri(raw);
                if (uri.find('\0') != std::string::npos)
                    return Fail("glTF dependency URI decodes to an embedded NUL byte");
                std::string resolveError;
                if (!ResolveGltfDependencyUri(m_RootPath, uri, LocalPackageSnapshotLimits {},
                    relativePath, resolveError))
                    return Fail((m_LocalFile.empty() ? "" : "a file the model names is not allowed: ") + resolveError);
                if (!m_LocalFile.empty() && !AddLocalMember(relativePath))
                    return Fail("the model needs a file that is missing: put \"" + relativePath
                        + "\" next to it, or download the model again");
                return true;
            }

            // A .gltf "with embedded files" carries them as base64 inside the JSON.
            // A local file keeps its author's names in any language; a package name stays ASCII.
            std::string ReadableName(const char* raw, const std::string& fallback) const
            {
                if (m_LocalFile.empty())
                    return SanitizeName(raw, fallback);
                std::string name = DecodeUri(raw);
                std::replace_if(name.begin(), name.end(),
                    [](char character) { return static_cast<unsigned char>(character) < 0x20; }, ' ');
                return name.empty() ? fallback : name;
            }

            bool DecodeDataUri(const char* uri, std::vector<u8>& bytes)
            {
                const std::string_view text(uri);
                const size_t comma = text.find(";base64,");
                if (comma == std::string_view::npos)
                    return Fail("a file embedded in the glTF is not base64; export the model again");
                std::string_view encoded = text.substr(comma + 8);
                while (!encoded.empty() && encoded.back() == '=')
                    encoded.remove_suffix(1);
                const size_t size = encoded.size() * 3 / 4;
                if (size == 0 || size > m_Options.Limits.MaximumTotalBufferBytes)
                    return Fail("a file embedded in the glTF is empty or exceeds the size limit");
                cgltf_options options {};
                void* decoded = nullptr;
                if (cgltf_load_buffer_base64(&options, size, encoded.data(), &decoded) != cgltf_result_success)
                    return Fail("a file embedded in the glTF is damaged; export the model again");
                bytes.assign(static_cast<u8*>(decoded), static_cast<u8*>(decoded) + size);
                std::free(decoded);
                return true;
            }

            bool AttachBuffers()
            {
                cgltf_data& data = *m_Data;
                m_BufferStorage.reserve(data.buffers_count);
                std::unordered_map<std::string, size_t> loaded;
                u64 totalBytes = 0;
                for (cgltf_size index = 0; index < data.buffers_count; ++index)
                {
                    cgltf_buffer& buffer = data.buffers[index];
                    buffer.data_free_method = cgltf_data_free_method_none;
                    if (!buffer.uri)
                    {
                        if (!m_IsGlb || index != 0 || !data.bin || data.bin_size < buffer.size)
                            return Fail("glTF buffer has no valid GLB binary chunk or external dependency URI");
                        buffer.data = const_cast<void*>(data.bin);
                        continue;
                    }
                    if (!m_LocalFile.empty() && std::string_view(buffer.uri).starts_with("data:"))
                    {
                        m_BufferStorage.emplace_back();
                        if (!DecodeDataUri(DecodeUri(buffer.uri).c_str(), m_BufferStorage.back()))
                            return false;
                        if (m_BufferStorage.back().size() < buffer.size)
                            return Fail("glTF buffer dependency is missing or shorter than its declared byteLength");
                        buffer.data = m_BufferStorage.back().data();
                        continue;
                    }
                    std::string relativePath;
                    if (!ResolveUri(buffer.uri, relativePath))
                        return false;
                    const auto cached = loaded.find(relativePath);
                    if (cached == loaded.end())
                    {
                        const auto member = m_Files.find(relativePath);
                        if (member == m_Files.end() || member->second < buffer.size)
                            return Fail("glTF buffer dependency is missing or shorter than its declared byteLength");
                        if (member->second > m_Options.Limits.MaximumTotalBufferBytes - totalBytes)
                            return Fail("glTF buffers exceed the configured aggregate size limit");
                        totalBytes += member->second;
                        m_BufferStorage.emplace_back();
                        if (!ReadMember(relativePath, m_BufferStorage.back()))
                            return false;
                        loaded.emplace(relativePath, m_BufferStorage.size() - 1);
                        buffer.data = m_BufferStorage.back().data();
                    }
                    else
                        buffer.data = m_BufferStorage[cached->second].data();
                }
                // The overflow-checked bounds authority runs first: cgltf_validate itself scans
                // index data through unchecked arithmetic.
                std::string boundsError;
                if (!ValidateGltfBufferBounds(*m_Data, boundsError))
                    return Fail(std::move(boundsError));
                if (ValidateGltfStructure(*m_Data) != cgltf_result_success)
                    return Fail("glTF structure is invalid");
                return true;
            }

            bool CheckDocumentPolicy()
            {
                const cgltf_data& data = *m_Data;
                for (cgltf_size index = 0; index < data.extensions_required_count; ++index)
                {
                    const std::string_view name = data.extensions_required[index] ? data.extensions_required[index] : "?";
                    if (!IsHandledExtension(name))
                        return Fail("required glTF extension is not supported: " + SanitizeName(name, "?") + " ("
                            + ExplainRequiredExtension(name) + ")");
                }
                const bool used = HasExtension(data.extensions_used, data.extensions_used_count, "KHR_mesh_quantization");
                const bool required = HasExtension(data.extensions_required, data.extensions_required_count,
                    "KHR_mesh_quantization");
                // A package may leave one of the two declarations out; a local file follows the specification.
                m_Quantized = m_LocalFile.empty() ? used || required : used && required;
                if (data.nodes_count > m_Options.Limits.MaximumNodeCount)
                    return Fail("glTF node count exceeds the configured limit");
                // The file must carry a plain copy of geometry whose compression it only lists as used.
                for (cgltf_size index = 0; index < data.meshes_count; ++index)
                    for (cgltf_size primitive = 0; primitive < data.meshes[index].primitives_count; ++primitive)
                    {
                        const cgltf_primitive& source = data.meshes[index].primitives[primitive];
                        const auto absent = [](const cgltf_accessor* accessor) { return accessor && !accessor->buffer_view; };
                        if (source.has_draco_mesh_compression
                            && (absent(source.indices) || std::any_of(source.attributes, source.attributes + source.attributes_count,
                                [&absent](const cgltf_attribute& attribute) { return absent(attribute.data); })))
                            return Fail("compressed geometry is not supported; use a download or export without mesh compression");
                    }
                if (data.animations_count > 0)
                    Note("animations are left out; the model keeps its rest pose");
                if (data.variants_count > 0)
                    Note("alternative looks (material variants) are left out; the default one is used");
                for (cgltf_size index = 0; index < data.extensions_used_count; ++index)
                    if (const std::string_view name = data.extensions_used[index] ? data.extensions_used[index] : "?";
                        !IsHandledExtension(name) && !IsAlternativeStorageExtension(name))
                        Note("an extra feature of the file is ignored: " + SanitizeName(name, "?"));
                return true;
            }

            bool CollectInstances()
            {
                cgltf_data& data = *m_Data;
                const cgltf_scene* scene = data.scene;
                if (!scene)
                {
                    if (data.scenes_count == 0)
                        return Fail("glTF has no default scene and contains no scene; export the model again with a scene");
                    scene = &data.scenes[0];
                }
                if (data.scenes_count > 1)
                    Note("the file holds several scenes; only its main one is imported");
                bool skippedEmptySize = false;
                bool skippedLines = false;
                std::vector<u8> visited(data.nodes_count, 0);
                m_NodeWorld.assign(data.nodes_count, std::array<double, 16> {});
                // Each entry carries the parent it was reached through; that, not node->parent, is
                // the ancestor whose world matrix is composed.
                std::vector<std::pair<const cgltf_node*, const cgltf_node*>> stack;
                for (cgltf_size index = scene->nodes_count; index > 0; --index)
                    stack.emplace_back(scene->nodes[index - 1], nullptr);
                while (!stack.empty())
                {
                    const auto [node, reachedFrom] = stack.back();
                    stack.pop_back();
                    const size_t nodeIndex = static_cast<size_t>(node - data.nodes);
                    if (visited[nodeIndex])
                        return Fail("glTF node is reachable twice");
                    visited[nodeIndex] = 1;
                    if (Poll())
                        return false;
                    // World = parentWorld * local, computed once per node so a deep chain costs O(n)
                    // instead of walking every ancestor for every primitive instance. A parent is
                    // always visited before its children.
                    {
                        cgltf_float local[16];
                        cgltf_node_transform_local(node, local);
                        std::array<double, 16>& world = m_NodeWorld[nodeIndex];
                        if (reachedFrom)
                        {
                            const std::array<double, 16>& parent = m_NodeWorld[static_cast<size_t>(reachedFrom - data.nodes)];
                            for (size_t column = 0; column < 4; ++column)
                                for (size_t row = 0; row < 4; ++row)
                                {
                                    double sum = 0.0;
                                    for (size_t inner = 0; inner < 4; ++inner)
                                        sum += parent[inner * 4 + row] * static_cast<double>(local[column * 4 + inner]);
                                    world[column * 4 + row] = sum;
                                }
                        }
                        else
                            // glTF is right-handed and the engine left-handed. Mirroring X keeps the
                            // model's up (+Y) and front (+Z); the negative determinant this gives every
                            // node makes the bake turn the winding and tangents around with it.
                            for (size_t index = 0; index < 16; ++index)
                                world[index] = index % 4 == 0 ? -local[index] : local[index];
                    }
                    if (node->skin)
                        return Fail("skins are not supported: this model is rigged to a skeleton; use a static version");
                    if (node->has_mesh_gpu_instancing)
                        return Fail("EXT_mesh_gpu_instancing is not supported: most copies of a repeated part would be missing");
                    if (node->light || node->camera)
                        Note("lights and cameras in the file are left out");
                    const double determinant = LinearDeterminant(m_NodeWorld[nodeIndex]);
                    if (node->mesh && !std::isfinite(determinant))
                        return Fail("node transform is singular or not finite");
                    if (node->mesh && determinant == 0.0)
                    {
                        skippedEmptySize = true;
                        Note("parts scaled to zero size are left out");
                    }
                    else if (node->mesh)
                    {
                        const u32 meshIndex = static_cast<u32>(node->mesh - data.meshes);
                        for (cgltf_size primitive = 0; primitive < node->mesh->primitives_count; ++primitive)
                        {
                            if (!IsTriangleType(node->mesh->primitives[primitive].type))
                            {
                                skippedLines = true;
                                Note("loose points and lines are left out");
                                continue;
                            }
                            if (node->mesh->primitives[primitive].targets_count > 0)
                                Note("shape changes (morph targets) are left out; the base shape is used");
                            if (m_Instances.size() >= m_Options.Limits.MaximumPrimitiveInstances)
                                return Fail("primitive instance count exceeds the configured limit");
                            PrimitiveInstance instance;
                            instance.Node = node;
                            instance.MeshIndex = meshIndex;
                            instance.PrimitiveIndex = static_cast<u32>(primitive);
                            m_Instances.push_back(instance);
                        }
                    }
                    for (cgltf_size child = node->children_count; child > 0; --child)
                        stack.emplace_back(node->children[child - 1], node);
                }
                if (m_Instances.empty())
                    return Fail(skippedEmptySize ? "node transform is singular: every part is scaled to zero size"
                        : skippedLines ? "only triangle primitives are supported; the model holds only points or lines"
                        : "selected glTF scene contains no renderable mesh");
                return true;
            }

            bool MapSampler(const cgltf_sampler* sampler, const cgltf_material& material, MaterialTextureSampler& mapped)
            {
                if (!sampler)
                {
                    mapped = MaterialTextureSampler::LinearWrap;
                    return true;
                }
                for (const cgltf_wrap_mode mode : { sampler->wrap_s, sampler->wrap_t })
                    if (mode != cgltf_wrap_mode_repeat && mode != cgltf_wrap_mode_clamp_to_edge
                        && mode != cgltf_wrap_mode_mirrored_repeat)
                        return Fail("unsupported texture sampler wrap mode");
                const cgltf_filter_type magnify = sampler->mag_filter;
                const cgltf_filter_type minify = sampler->min_filter;
                if (magnify != cgltf_filter_type_undefined && magnify != cgltf_filter_type_nearest
                    && magnify != cgltf_filter_type_linear)
                    return Fail("unsupported texture sampler filter");
                if (minify != cgltf_filter_type_undefined && !IsNearestFilterFamily(minify) && !IsLinearFilterFamily(minify))
                    return Fail("unsupported texture sampler filter combination");
                const bool clamp = sampler->wrap_s == cgltf_wrap_mode_clamp_to_edge
                    && sampler->wrap_t == cgltf_wrap_mode_clamp_to_edge;
                if (sampler->wrap_s == cgltf_wrap_mode_mirrored_repeat || sampler->wrap_t == cgltf_wrap_mode_mirrored_repeat)
                    Note("mirrored texture tiling is drawn as plain tiling", &material);
                else if (sampler->wrap_s != sampler->wrap_t)
                    Note("textures that tile in one direction only are tiled in both", &material);
                const bool point = magnify == cgltf_filter_type_nearest;
                if (magnify != cgltf_filter_type_undefined
                    && (point ? IsLinearFilterFamily(minify) : IsNearestFilterFamily(minify)))
                    Note("mixed sharp and smooth texture filtering is simplified", &material);
                mapped = point ? (clamp ? MaterialTextureSampler::PointClamp : MaterialTextureSampler::PointWrap)
                    : (clamp ? MaterialTextureSampler::LinearClamp : MaterialTextureSampler::LinearWrap);
                return true;
            }

            bool ReadView(const cgltf_texture_view& view, const cgltf_material& material, std::string_view what, ViewInfo& info)
            {
                if (!view.texture)
                    return true;
                if (!view.texture->image)
                    return Fail(std::string(what) + " texture has no PNG or JPEG image source");
                info.Image = view.texture->image;
                if (!MapSampler(view.texture->sampler, material, info.Sampler))
                {
                    m_Error = std::string(what) + " texture: " + m_Error;
                    return false;
                }
                return true;
            }

            bool ResolveMaterials()
            {
                for (PrimitiveInstance& instance : m_Instances)
                {
                    const cgltf_material* material =
                        m_Data->meshes[instance.MeshIndex].primitives[instance.PrimitiveIndex].material;
                    const auto known = std::find_if(m_Materials.begin(), m_Materials.end(),
                        [material](const MaterialSlotSource& slot) { return slot.Source == material; });
                    instance.MaterialSlot = static_cast<u32>(known - m_Materials.begin());
                    if (known != m_Materials.end())
                        continue;
                    if (m_Materials.size() >= kMaxMeshMaterialSlots)
                        return Fail("the model uses more than " + std::to_string(kMaxMeshMaterialSlots) + " materials");
                    m_Materials.push_back({ material });
                }
                for (MaterialSlotSource& slot : m_Materials)
                    if (slot.Source && !ResolveMaterial(slot))
                    {
                        if (m_Materials.size() > 1)
                            m_Error = "material \"" + SanitizeName(slot.Source->name ? slot.Source->name : "", "unnamed")
                                + "\": " + m_Error;
                        return false;
                    }
                return true;
            }

            // Names what the engine material cannot express; settings that change nothing stay silent.
            void NoteMaterialExtensions(const cgltf_material& material)
            {
                const auto differs = [](const float (&color)[3], float neutral)
                {
                    return color[0] != neutral || color[1] != neutral || color[2] != neutral;
                };
                const cgltf_specular& specular = material.specular;
                const std::pair<bool, const char*> ignored[] = {
                    { material.has_clearcoat && material.clearcoat.clearcoat_factor > 0.0f, "the clear coat layer is not drawn" },
                    { material.has_transmission && !material.unlit && material.transmission.transmission_factor > 0.0f, kGltfGlassNotice },
                    { material.has_transmission && !material.unlit && material.transmission.transmission_factor > 0.0f
                        && material.transmission.transmission_texture.texture,
                        "the picture that says where glass is clear is ignored, so the whole part is" },
                    { material.has_volume && material.volume.thickness_factor > 0.0f, "colour from the thickness of glass is not drawn" },
                    { material.has_dispersion && material.dispersion.dispersion > 0.0f, "colour splitting in glass is not drawn" },
                    { material.has_diffuse_transmission && material.diffuse_transmission.diffuse_transmission_factor > 0.0f,
                        "light shining through thin parts is not drawn" },
                    { material.has_sheen && differs(material.sheen.sheen_color_factor, 0.0f), "the fabric sheen is not drawn" },
                    { material.has_iridescence && material.iridescence.iridescence_factor > 0.0f, "the rainbow film (iridescence) is not drawn" },
                    { material.has_anisotropy && material.anisotropy.anisotropy_strength != 0.0f,
                        "stretched highlights (brushed metal) are drawn round" },
                    { (material.has_ior && material.ior.ior != 1.5f) || (material.has_specular
                        && (specular.specular_factor != 1.0f || differs(specular.specular_color_factor, 1.0f)
                            || specular.specular_texture.texture || specular.specular_color_texture.texture)),
                        "a custom reflection strength is replaced by the standard one" } };
                for (const auto& [active, text] : ignored)
                    if (active)
                        Note(text, &material);
                for (cgltf_size index = 0; index < material.extensions_count; ++index)
                    if (material.extensions[index].name)
                        Note("an extra material feature is ignored (" + SanitizeName(material.extensions[index].name, "?") + ")", &material);
            }

            // Rewrites the parsed material into what the engine material can express, so that the
            // rest of the cook reads plain metallic-roughness values, then reads its textures.
            bool ResolveMaterial(MaterialSlotSource& slot)
            {
                cgltf_material& material = m_Data->materials[slot.Source - m_Data->materials];
                cgltf_pbr_metallic_roughness& surface = material.pbr_metallic_roughness;
                NoteMaterialExtensions(material);
                if (material.has_pbr_specular_glossiness && !material.has_pbr_metallic_roughness)
                {
                    const cgltf_pbr_specular_glossiness& glossy = material.pbr_specular_glossiness;
                    Note("an older kind of material (specular-glossiness) is approximated; metal parts may look like plastic", &material);
                    surface.base_color_texture = glossy.diffuse_texture;
                    std::copy(std::begin(glossy.diffuse_factor), std::end(glossy.diffuse_factor), surface.base_color_factor);
                    surface.metallic_factor = 0.0f;
                    surface.roughness_factor = 1.0f - glossy.glossiness_factor;
                }
                else if (material.has_pbr_specular_glossiness)
                    Note("the file's standard material is used instead of its specular-glossiness one", &material);
                if (material.unlit)
                {
                    // An unlit surface shows its base colour and nothing else.
                    surface.metallic_roughness_texture.texture = nullptr;
                    material.normal_texture.texture = nullptr;
                    material.occlusion_texture.texture = nullptr;
                    material.emissive_texture.texture = nullptr;
                    std::fill(std::begin(material.emissive_factor), std::end(material.emissive_factor), 0.0f);
                }
                if (material.normal_texture.texture && (material.normal_texture.scale < 0.0f || material.normal_texture.scale > 4.0f))
                {
                    Note("the strength of the surface bumps is limited to 0..4", &material);
                    material.normal_texture.scale = std::clamp(material.normal_texture.scale, 0.0f, 4.0f);
                }

                struct Use
                {
                    cgltf_texture_view* View;
                    const char* Name;
                    ViewInfo* Info;
                };
                // Most visible first: the first one decides the mapping baked into the vertices.
                const Use uses[] = { { &surface.base_color_texture, "base color", &slot.BaseColor },
                    { &material.normal_texture, "normal", &slot.Normal },
                    { &surface.metallic_roughness_texture, "metallic-roughness", &slot.MetallicRoughness },
                    { &material.emissive_texture, "emissive", &slot.Emissive },
                    { &material.occlusion_texture, "occlusion", &slot.Occlusion } };
                for (const Use& use : uses)
                {
                    if (!ReadView(*use.View, material, use.Name, *use.Info))
                        return false;
                    if (!use.Info->Image)
                        continue;
                    const UvMapping mapping = ReadUvMapping(*use.View);
                    if (!slot.Textured)
                        slot.Uv = mapping;
                    slot.Textured = true;
                    if (mapping == slot.Uv)
                        continue;
                    // The engine vertex has one UV pair.
                    if (use.Info == &slot.MetallicRoughness)
                    {
                        Note("the metal and roughness texture is replaced by its average, because it is placed differently from the main texture", &material);
                        slot.AveragedMetallicRoughness = *use.Info;
                    }
                    else
                    {
                        Note(std::string("the ") + use.Name + " texture is left out, because it is placed differently from the main texture", &material);
                        if (use.Info == &slot.Emissive)
                            std::fill(std::begin(material.emissive_factor), std::end(material.emissive_factor), 0.0f);
                    }
                    *use.Info = {};
                    use.View->texture = nullptr;
                }
                return true;
            }

            static bool IsFloatVec(const cgltf_accessor& accessor, cgltf_type type)
            {
                return accessor.type == type && accessor.component_type == cgltf_component_type_r_32f
                    && !accessor.normalized;
            }

            // The integer vertex formats KHR_mesh_quantization adds to the core ones.
            bool IsQuantizedVec(const cgltf_accessor& accessor, cgltf_type type, bool direction) const
            {
                const bool isSigned = accessor.component_type == cgltf_component_type_r_8
                    || accessor.component_type == cgltf_component_type_r_16;
                const bool isUnsigned = accessor.component_type == cgltf_component_type_r_8u
                    || accessor.component_type == cgltf_component_type_r_16u;
                return m_Quantized && accessor.type == type
                    && (direction ? isSigned && accessor.normalized : isSigned || isUnsigned);
            }

            bool ValidateInstances()
            {
                const cgltf_data& data = *m_Data;
                u64 vertexTotal = 0;
                u64 indexTotal = 0;
                bool needsNormals = false;
                for (PrimitiveInstance& instance : m_Instances)
                {
                    const cgltf_primitive& primitive = data.meshes[instance.MeshIndex].primitives[instance.PrimitiveIndex];
                    const UvMapping& mapping = m_Materials[instance.MaterialSlot].Uv;
                    for (cgltf_size index = 0; index < primitive.attributes_count; ++index)
                    {
                        const cgltf_attribute& attribute = primitive.attributes[index];
                        if (!attribute.data)
                            return Fail("glTF primitive attribute has no accessor");
                        switch (attribute.type)
                        {
                            case cgltf_attribute_type_position:
                                if (attribute.index == 0)
                                    instance.Position = attribute.data;
                                break;
                            case cgltf_attribute_type_normal:
                                if (attribute.index == 0)
                                    instance.Normal = attribute.data;
                                break;
                            case cgltf_attribute_type_tangent:
                                if (attribute.index == 0)
                                    instance.Tangent = attribute.data;
                                break;
                            case cgltf_attribute_type_texcoord:
                                if (attribute.index == mapping.Set)
                                    instance.Uv = attribute.data;
                                break;
                            case cgltf_attribute_type_color:
                                if (attribute.index == 0)
                                    instance.Color = attribute.data;
                                break;
                            default:
                                break;
                        }
                    }
                    if (!instance.Position || !(IsFloatVec(*instance.Position, cgltf_type_vec3)
                        || IsQuantizedVec(*instance.Position, cgltf_type_vec3, false)))
                        return Fail("primitive POSITION must be a FLOAT VEC3 accessor");
                    if (instance.Normal && !IsFloatVec(*instance.Normal, cgltf_type_vec3)
                        && !IsQuantizedVec(*instance.Normal, cgltf_type_vec3, true))
                        return Fail("primitive NORMAL must be a FLOAT VEC3 accessor");
                    // glTF ignores tangents without normals; an unusable accessor is regenerated, and so
                    // are tangents that no longer follow U once the texture is turned or mirrored.
                    if (instance.Tangent && (!instance.Normal || mapping.Rotation != 0.0f
                        || mapping.Scale[0] < 0.0f || mapping.Scale[1] < 0.0f
                        || !(IsFloatVec(*instance.Tangent, cgltf_type_vec4) || IsQuantizedVec(*instance.Tangent, cgltf_type_vec4, true))
                        || instance.Tangent->count != instance.Position->count))
                        instance.Tangent = nullptr;
                    if (instance.Uv)
                    {
                        const cgltf_accessor& uv = *instance.Uv;
                        const bool normalizedInteger = uv.normalized
                            && (uv.component_type == cgltf_component_type_r_8u || uv.component_type == cgltf_component_type_r_16u);
                        if (uv.type != cgltf_type_vec2 || !(IsFloatVec(uv, cgltf_type_vec2) || normalizedInteger
                                || IsQuantizedVec(uv, cgltf_type_vec2, false)))
                            return Fail("primitive TEXCOORD_" + std::to_string(mapping.Set) + " must be a VEC2 FLOAT or normalized unsigned accessor");
                    }
                    else if (m_Materials[instance.MaterialSlot].Textured)
                        return Fail("textured material requires TEXCOORD_" + std::to_string(mapping.Set));
                    if (instance.Color)
                    {
                        const cgltf_accessor& color = *instance.Color;
                        const bool normalizedInteger = color.normalized
                            && (color.component_type == cgltf_component_type_r_8u || color.component_type == cgltf_component_type_r_16u);
                        if ((color.type != cgltf_type_vec3 && color.type != cgltf_type_vec4)
                            || !((color.component_type == cgltf_component_type_r_32f && !color.normalized) || normalizedInteger))
                            return Fail("primitive COLOR_0 has an unsupported accessor type");
                    }
                    if (!instance.Normal)
                        needsNormals = true;

                    const u64 vertices = instance.Position->count;
                    const u64 sourceIndices = primitive.indices ? primitive.indices->count : vertices;
                    const bool separate = primitive.type == cgltf_primitive_type_triangles;
                    if (vertices == 0 || sourceIndices < 3 || (separate && sourceIndices % 3 != 0)
                        || sourceIndices > std::numeric_limits<u32>::max())
                        return Fail("primitive has no triangles or a non-multiple-of-three index count");
                    const u64 indices = separate ? sourceIndices : (sourceIndices - 2) * 3;
                    if (vertices > m_Options.Limits.MaximumVertices - vertexTotal
                        || indices > m_Options.Limits.MaximumIndices - indexTotal
                        || vertices > std::numeric_limits<u32>::max() || indices > std::numeric_limits<u32>::max())
                        return Fail("vertex or index count exceeds the configured limit");
                    instance.VertexCount = static_cast<u32>(vertices);
                    instance.SourceIndexCount = static_cast<u32>(sourceIndices);
                    instance.IndexCount = static_cast<u32>(indices);
                    vertexTotal += vertices;
                    indexTotal += indices;
                    m_MaxInstanceVertices = std::max<u64>(m_MaxInstanceVertices, vertices);
                    m_MaxInstanceIndices = std::max<u64>(m_MaxInstanceIndices, sourceIndices);
                }
                if (vertexTotal > std::numeric_limits<u32>::max() / 2 || indexTotal > std::numeric_limits<u32>::max() / 2)
                    return Fail("vertex or index count exceeds the configured limit");
                m_TotalVertices = vertexTotal;
                m_TotalIndices = indexTotal;
                m_DeriveNormals = needsNormals;
                return true;
            }

            // Column-major world matrix as doubles, precomputed by CollectInstances.
            void WorldMatrix(const cgltf_node* node, double (&matrix)[16]) const
            {
                const std::array<double, 16>& world = m_NodeWorld[static_cast<size_t>(node - m_Data->nodes)];
                for (size_t index = 0; index < 16; ++index)
                    matrix[index] = world[index];
            }

            bool BakeGeometry(MeshArtifact& mesh)
            {
                const cgltf_data& data = *m_Data;
                MeshArtifact local;
                local.Vertices.assign(static_cast<size_t>(m_TotalVertices), MeshArtifactVertex {});
                local.Indices.resize(static_cast<size_t>(m_TotalIndices));
                local.Primitives.reserve(m_Instances.size());
                std::vector<float> positions(static_cast<size_t>(m_MaxInstanceVertices) * 3);
                std::vector<float> normals;
                std::vector<float> uvs;
                std::vector<float> colors;
                std::vector<float> tangents;
                std::vector<u32> indices(static_cast<size_t>(m_MaxInstanceIndices));
                bool anyNormals = false;
                bool anyUv = false;
                for (const PrimitiveInstance& instance : m_Instances)
                {
                    anyNormals = anyNormals || instance.Normal;
                    anyUv = anyUv || instance.Uv;
                }
                if (anyNormals)
                    normals.resize(static_cast<size_t>(m_MaxInstanceVertices) * 3);
                if (anyUv)
                    uvs.resize(static_cast<size_t>(m_MaxInstanceVertices) * 2);

                size_t firstVertex = 0;
                size_t firstIndex = 0;
                for (const PrimitiveInstance& instance : m_Instances)
                {
                    if (Poll())
                        return false;
                    const size_t vertexCount = instance.VertexCount;
                    const size_t indexCount = instance.IndexCount;
                    const size_t sourceIndexCount = instance.SourceIndexCount;
                    MaterialSlotSource& slot = m_Materials[instance.MaterialSlot];
                    const cgltf_primitive& primitive = data.meshes[instance.MeshIndex].primitives[instance.PrimitiveIndex];
                    if (cgltf_accessor_unpack_floats(instance.Position, positions.data(), vertexCount * 3) != vertexCount * 3)
                        return Fail("POSITION accessor could not be read");
                    if (instance.Normal && cgltf_accessor_unpack_floats(instance.Normal, normals.data(), vertexCount * 3) != vertexCount * 3)
                        return Fail("NORMAL accessor could not be read");
                    if (instance.Uv && cgltf_accessor_unpack_floats(instance.Uv, uvs.data(), vertexCount * 2) != vertexCount * 2)
                        return Fail("TEXCOORD accessor could not be read");
                    if (instance.Tangent)
                    {
                        tangents.resize(vertexCount * 4);
                        if (cgltf_accessor_unpack_floats(instance.Tangent, tangents.data(), tangents.size()) != tangents.size())
                            return Fail("TANGENT accessor could not be read");
                    }
                    bool tangentsValid = instance.Tangent != nullptr;
                    if (instance.Color)
                    {
                        const size_t components = instance.Color->type == cgltf_type_vec4 ? 4 : 3;
                        colors.resize(vertexCount * components);
                        if (cgltf_accessor_unpack_floats(instance.Color, colors.data(), colors.size()) != colors.size())
                            return Fail("COLOR_0 accessor could not be read");
                        for (size_t vertex = 0; vertex < vertexCount; ++vertex)
                        {
                            for (size_t channel = 0; channel < 3; ++channel)
                            {
                                const float value = colors[vertex * components + channel];
                                if (!std::isfinite(value))
                                    return Fail("COLOR_0 holds a value that is not finite");
                                slot.Tint.Sum[channel] += value;
                                slot.Tint.Lowest[channel] = std::min(slot.Tint.Lowest[channel], value);
                                slot.Tint.Highest[channel] = std::max(slot.Tint.Highest[channel], value);
                            }
                            if (components == 4 && colors[vertex * components + 3] < 1.0f && slot.Source
                                && slot.Source->alpha_mode != cgltf_alpha_mode_opaque)
                                Note("transparency painted on the vertices is ignored", slot.Source);
                        }
                    }
                    else
                        for (size_t channel = 0; channel < 3; ++channel)
                        {
                            slot.Tint.Sum[channel] += static_cast<double>(vertexCount);
                            slot.Tint.Highest[channel] = std::max(slot.Tint.Highest[channel], 1.0f);
                        }
                    slot.Tint.Count += vertexCount;
                    if (primitive.indices)
                    {
                        if (cgltf_accessor_unpack_indices(primitive.indices, indices.data(), sizeof(u32), sourceIndexCount) != sourceIndexCount)
                            return Fail("index accessor could not be read: it is sparse or has no bufferView");
                    }
                    else
                        for (size_t index = 0; index < sourceIndexCount; ++index)
                            indices[index] = static_cast<u32>(index);

                    double m[16];
                    WorldMatrix(instance.Node, m);
                    const double c00 = m[5] * m[10] - m[9] * m[6];
                    const double c01 = -(m[1] * m[10] - m[9] * m[2]);
                    const double c02 = m[1] * m[6] - m[5] * m[2];
                    const double c10 = -(m[4] * m[10] - m[8] * m[6]);
                    const double c11 = m[0] * m[10] - m[8] * m[2];
                    const double c12 = -(m[0] * m[6] - m[4] * m[2]);
                    const double c20 = m[4] * m[9] - m[8] * m[5];
                    const double c21 = -(m[0] * m[9] - m[8] * m[1]);
                    const double c22 = m[0] * m[5] - m[4] * m[1];
                    // CollectInstances refused or skipped every transform without a finite inverse.
                    const double determinant = LinearDeterminant(m_NodeWorld[static_cast<size_t>(instance.Node - data.nodes)]);
                    const double handedness = determinant < 0.0 ? -1.0 : 1.0;

                    const UvMapping& mapping = slot.Uv;
                    const double turnCos = std::cos(static_cast<double>(mapping.Rotation));
                    const double turnSin = std::sin(static_cast<double>(mapping.Rotation));
                    MeshArtifactVertex* output = local.Vertices.data() + firstVertex;
                    for (size_t vertex = 0; vertex < vertexCount; ++vertex)
                    {
                        const double x = positions[vertex * 3], y = positions[vertex * 3 + 1], z = positions[vertex * 3 + 2];
                        MeshArtifactVertex& target = output[vertex];
                        target.Position[0] = static_cast<float>(m[0] * x + m[4] * y + m[8] * z + m[12]);
                        target.Position[1] = static_cast<float>(m[1] * x + m[5] * y + m[9] * z + m[13]);
                        target.Position[2] = static_cast<float>(m[2] * x + m[6] * y + m[10] * z + m[14]);
                        if (instance.Normal)
                        {
                            const double nx = normals[vertex * 3], ny = normals[vertex * 3 + 1], nz = normals[vertex * 3 + 2];
                            const double tx = (c00 * nx + c01 * ny + c02 * nz) * handedness;
                            const double ty = (c10 * nx + c11 * ny + c12 * nz) * handedness;
                            const double tz = (c20 * nx + c21 * ny + c22 * nz) * handedness;
                            const double lengthSquared = tx * tx + ty * ty + tz * tz;
                            if (!std::isfinite(lengthSquared) || lengthSquared <= 0.0)
                                return Fail("authored normal is zero-length or not finite");
                            const double inverseLength = 1.0 / std::sqrt(lengthSquared);
                            target.Normal[0] = static_cast<float>(tx * inverseLength);
                            target.Normal[1] = static_cast<float>(ty * inverseLength);
                            target.Normal[2] = static_cast<float>(tz * inverseLength);
                        }
                        if (tangentsValid)
                        {
                            // A tangent lies in the surface, so it follows the matrix itself; a
                            // mirroring matrix reverses cross(normal, tangent) and so the handedness.
                            const float* authored = tangents.data() + vertex * 4;
                            const double sourceLength = std::sqrt(static_cast<double>(authored[0]) * authored[0]
                                + static_cast<double>(authored[1]) * authored[1] + static_cast<double>(authored[2]) * authored[2]);
                            double world[3];
                            for (size_t row = 0; row < 3; ++row)
                                world[row] = m[row] * authored[0] + m[4 + row] * authored[1] + m[8 + row] * authored[2];
                            const double length = std::sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
                            for (size_t row = 0; row < 3; ++row)
                                target.Tangent[row] = static_cast<float>(world[row] / length);
                            target.Tangent[3] = static_cast<float>(authored[3] * handedness);
                            tangentsValid = std::abs(sourceLength - 1.0) <= 0.01
                                && IsValidMeshTangent(target.Normal, target.Tangent);
                        }
                        if (instance.Uv)
                        {
                            target.UV[0] = uvs[vertex * 2];
                            target.UV[1] = uvs[vertex * 2 + 1];
                            if (mapping != UvMapping { mapping.Set })
                            {
                                // KHR_texture_transform: offset + rotation * (scale * uv). The turn is
                                // counter-clockwise with V pointing down, as in the extension's own example;
                                // its GLSL snippet read as column-major turns the other way.
                                const double u = static_cast<double>(target.UV[0]) * mapping.Scale[0];
                                const double v = static_cast<double>(target.UV[1]) * mapping.Scale[1];
                                target.UV[0] = static_cast<float>(turnCos * u + turnSin * v + mapping.Offset[0]);
                                target.UV[1] = static_cast<float>(turnCos * v - turnSin * u + mapping.Offset[1]);
                            }
                        }
                    }

                    // One invalid authored tangent makes the whole primitive generated.
                    if (instance.Tangent && !tangentsValid)
                        for (size_t vertex = 0; vertex < vertexCount; ++vertex)
                            std::fill(std::begin(output[vertex].Tangent), std::end(output[vertex].Tangent), 0.0f);

                    u32* indexOutput = local.Indices.data() + firstIndex;
                    const u32 vertexBase = static_cast<u32>(firstVertex);
                    const bool flip = determinant < 0.0;
                    for (size_t index = 0; index < indexCount; index += 3)
                    {
                        // Triangle n of a strip or fan, in the vertex order the glTF specification gives.
                        const size_t n = index / 3;
                        const bool strip = primitive.type == cgltf_primitive_type_triangle_strip;
                        const bool fan = primitive.type == cgltf_primitive_type_triangle_fan;
                        const u32 a = indices[strip ? n : fan ? n + 1 : index];
                        const u32 b = indices[strip ? n + 1 + n % 2 : fan ? n + 2 : index + 1];
                        const u32 c = indices[strip ? n + 2 - n % 2 : fan ? 0 : index + 2];
                        if (a >= vertexCount || b >= vertexCount || c >= vertexCount)
                            return Fail("primitive index is outside its vertex range");
                        indexOutput[index] = vertexBase + a;
                        indexOutput[index + 1] = vertexBase + (flip ? c : b);
                        indexOutput[index + 2] = vertexBase + (flip ? b : c);
                    }

                    MeshArtifactPrimitive record;
                    record.SourceMeshIndex = instance.MeshIndex;
                    record.SourcePrimitiveIndex = instance.PrimitiveIndex;
                    record.VertexByteOffset = static_cast<u64>(firstVertex) * sizeof(MeshArtifactVertex);
                    record.VertexByteSize = static_cast<u64>(vertexCount) * sizeof(MeshArtifactVertex);
                    record.IndexByteOffset = static_cast<u64>(firstIndex) * sizeof(u32);
                    record.IndexByteSize = static_cast<u64>(indexCount) * sizeof(u32);
                    record.MaterialSlot = instance.MaterialSlot;
                    local.Primitives.push_back(record);
                    firstVertex += vertexCount;
                    firstIndex += indexCount;
                }

                if (Poll())
                    return false;
                // The mesh identity is assigned by AssembleAssets; the geometric-normal
                // derivation does not depend on it.
                std::string geometryError;
                if (m_DeriveNormals && !EnsureMeshArtifactGeometricNormals(local, geometryError) && !DeriveTolerantNormals(local))
                    return Fail(geometryError);
                if (!EnsureMeshArtifactTangents(local, geometryError))
                    return Fail(geometryError);
                if (Poll())
                    return false;
                mesh = std::move(local);
                return true;
            }

            bool DecodeImage(const cgltf_image* image, std::string_view what, const DecodedCommonImage*& decoded)
            {
                const auto cached = m_Decoded.find(image);
                if (cached != m_Decoded.end())
                {
                    decoded = &cached->second;
                    return true;
                }
                std::vector<u8> fileBytes;
                std::span<const u8> bytes;
                if (image->uri && !m_LocalFile.empty() && std::string_view(image->uri).starts_with("data:"))
                {
                    if (!DecodeDataUri(DecodeUri(image->uri).c_str(), fileBytes))
                        return false;
                    bytes = fileBytes;
                }
                else if (image->uri)
                {
                    std::string relativePath;
                    if (!ResolveUri(image->uri, relativePath))
                        return false;
                    const auto member = m_Files.find(relativePath);
                    if (member == m_Files.end())
                        return Fail("glTF image dependency is not a member of the snapshot");
                    if (member->second > m_Options.ImageLimits.MaximumSourceBytes)
                        return Fail(std::string(what) + " texture image exceeds the configured source size limit");
                    if (!ReadMember(relativePath, fileBytes))
                        return false;
                    bytes = fileBytes;
                }
                else if (image->buffer_view)
                {
                    const cgltf_buffer_view& view = *image->buffer_view;
                    const uint8_t* viewData = cgltf_buffer_view_data(&view);
                    if (!viewData || view.size > m_Options.ImageLimits.MaximumSourceBytes)
                        return Fail(std::string(what) + " texture embedded image is unreadable or too large");
                    bytes = std::span<const u8>(viewData, view.size);
                }
                else
                    return Fail(std::string(what) + " texture image has no source");

                DecodedCommonImage result;
                std::string decodeError;
                if (!DecodeCommonImage(bytes, m_Options.ImageLimits, result, decodeError))
                    return Fail(std::string(what) + " texture image rejected: " + decodeError);
                if (image->mime_type)
                {
                    std::string mime(image->mime_type);
                    for (char& character : mime)
                        if (character >= 'A' && character <= 'Z')
                            character = static_cast<char>(character + ('a' - 'A'));
                    const bool agrees = (mime == "image/png" && result.Source == CommonImageSource::Png)
                        || (mime == "image/jpeg" && result.Source == CommonImageSource::Jpeg);
                    if (!agrees)
                        return Fail(std::string(what) + " texture image MIME type disagrees with its content");
                }
                if (result.Rgba8.size() > m_Options.Limits.MaximumTotalDecodedImageBytes - m_DecodedBytes)
                    return Fail("decoded texture images exceed the configured aggregate size limit");
                m_DecodedBytes += result.Rgba8.size();
                const auto inserted = m_Decoded.emplace(image, std::move(result));
                decoded = &inserted.first->second;
                if (!Checkpoint(FabGltfStage::ImageDecoded, what))
                    return false;
                return true;
            }

            // Materials that sample the same image in the same role share one cooked texture.
            using TextureKey = std::tuple<TextureRole, const cgltf_image*, const cgltf_image*, bool>;

            bool ReuseTexture(FabGltfPreparedPackage& package, u32 slot, const TextureKey& key, MaterialTextureSampler sampler) const
            {
                const auto cooked = m_CookedTextures.find(key);
                if (cooked == m_CookedTextures.end())
                    return false;
                const TextureRoleSpec& spec = GetRoleSpec(std::get<0>(key));
                package.Materials[slot].GetTexture(spec.Slot) = cooked->second;
                package.Materials[slot].GetSampler(spec.Slot) = sampler;
                return true;
            }

            bool AddTexture(FabGltfPreparedPackage& package, u32 slot, const TextureKey& key, u32 width, u32 height,
                std::vector<u8>&& rgba, MaterialTextureSampler sampler)
            {
                const TextureRoleSpec& spec = GetRoleSpec(std::get<0>(key));
                const std::string semanticRole = RoleForSlot(spec.SemanticRole, slot);
                NormalizedTextureSource source;
                source.SourcePath = "fab:" + m_StreamId + "/" + LogicalPathForRole(semanticRole);
                source.Role = spec.Role;
                source.ColorSpace = spec.ColorSpace;
                source.Width = width;
                source.Height = height;
                source.Mips.push_back(std::move(rgba));
                source.MipPolicy = TextureMipPolicy::CompleteMissing;
                TextureArtifact artifact;
                std::string buildError;
                if (!TextureImporter::BuildNormalizedRgba8Artifact(source, source.SourcePath,
                    TextureTargetProfile::RGBAFallback, false, artifact, buildError))
                    return Fail(std::string(spec.Label) + " texture could not be cooked: " + buildError);
                artifact.Asset = ComputeFabStableAssetHandle(m_StreamId, AssetType::Texture, semanticRole);
                package.Materials[slot].GetTexture(spec.Slot) = artifact.Asset;
                package.Materials[slot].GetSampler(spec.Slot) = sampler;
                m_CookedTextures.emplace(key, artifact.Asset);
                m_TextureSlots.push_back(slot);
                package.Textures.push_back(std::move(artifact));
                return Checkpoint(FabGltfStage::TextureCooked, spec.Label);
            }

            static std::vector<u8> OpaqueCopy(const DecodedCommonImage& image)
            {
                std::vector<u8> pixels = image.Rgba8;
                for (size_t offset = 3; offset < pixels.size(); offset += 4)
                    pixels[offset] = 255;
                return pixels;
            }

            bool BuildMaterials(FabGltfPreparedPackage& package)
            {
                package.Materials.resize(m_Materials.size());
                package.NamesMaterials = std::any_of(m_Materials.begin(), m_Materials.end(),
                    [](const MaterialSlotSource& slot) { return slot.Source != nullptr; });
                for (u32 slot = 0; slot < m_Materials.size(); ++slot)
                {
                    if (!BuildTextures(package, slot) || !BuildMaterial(package.Materials[slot], slot))
                        return false;
                    m_Decoded.clear();
                }
                return true;
            }

            bool BuildTextures(FabGltfPreparedPackage& package, u32 slotIndex)
            {
                MaterialSlotSource& slot = m_Materials[slotIndex];
                const bool opaque = !slot.Source || slot.Source->alpha_mode == cgltf_alpha_mode_opaque;
                const DecodedCommonImage* decoded = nullptr;
                if (const TextureKey key { TextureRole::BaseColor, slot.BaseColor.Image, nullptr, opaque };
                    slot.BaseColor.Image && !ReuseTexture(package, slotIndex, key, slot.BaseColor.Sampler))
                {
                    if (!DecodeImage(slot.BaseColor.Image, "base color", decoded)
                        || !AddTexture(package, slotIndex, key, decoded->Width, decoded->Height,
                            opaque ? OpaqueCopy(*decoded) : std::vector<u8>(decoded->Rgba8), slot.BaseColor.Sampler))
                        return false;
                }
                if (slot.AveragedMetallicRoughness.Image)
                {
                    if (!DecodeImage(slot.AveragedMetallicRoughness.Image, "metallic-roughness", decoded))
                        return false;
                    u64 roughness = 0;
                    u64 metallic = 0;
                    for (size_t offset = 0; offset < decoded->Rgba8.size(); offset += 4)
                    {
                        roughness += decoded->Rgba8[offset + 1];
                        metallic += decoded->Rgba8[offset + 2];
                    }
                    const double full = 255.0 * static_cast<double>(decoded->Rgba8.size() / 4);
                    slot.AverageRoughness = static_cast<float>(static_cast<double>(roughness) / full);
                    slot.AverageMetallic = static_cast<float>(static_cast<double>(metallic) / full);
                }
                if (slot.MetallicRoughness.Image && slot.Occlusion.Image
                    && slot.MetallicRoughness.Sampler != slot.Occlusion.Sampler)
                    Note("the occlusion texture follows the tiling and filtering of the roughness texture", slot.Source);
                const MaterialTextureSampler ormSampler = slot.MetallicRoughness.Image
                    ? slot.MetallicRoughness.Sampler : slot.Occlusion.Sampler;
                if (const TextureKey key { TextureRole::Orm, slot.MetallicRoughness.Image, slot.Occlusion.Image, true };
                    (slot.MetallicRoughness.Image || slot.Occlusion.Image)
                    && !ReuseTexture(package, slotIndex, key, ormSampler))
                {
                    const DecodedCommonImage* metallicRoughness = nullptr;
                    const DecodedCommonImage* occlusion = nullptr;
                    if (slot.MetallicRoughness.Image
                        && !DecodeImage(slot.MetallicRoughness.Image, "metallic-roughness", metallicRoughness))
                        return false;
                    if (slot.Occlusion.Image && !DecodeImage(slot.Occlusion.Image, "occlusion", occlusion))
                        return false;
                    const DecodedCommonImage& shape = metallicRoughness ? *metallicRoughness : *occlusion;
                    u32 width = shape.Width;
                    u32 height = shape.Height;
                    std::vector<u8> pixels;
                    if (metallicRoughness && occlusion && (occlusion->Width != width || occlusion->Height != height))
                    {
                        Note("the occlusion and roughness images have different sizes and are resized to match", slot.Source);
                        const u32 widest = std::max(width, occlusion->Width);
                        const u32 tallest = std::max(height, occlusion->Height);
                        if (static_cast<u64>(widest) * tallest <= m_Options.ImageLimits.MaximumPixels)
                        {
                            width = widest;
                            height = tallest;
                        }
                        const auto nearest = [width, height](const DecodedCommonImage& image, u32 x, u32 y)
                        {
                            const u64 column = static_cast<u64>(x) * image.Width / width;
                            const u64 row = static_cast<u64>(y) * image.Height / height;
                            return image.Rgba8.data() + static_cast<size_t>((row * image.Width + column) * 4);
                        };
                        pixels.resize(static_cast<size_t>(width) * height * 4);
                        for (u32 y = 0; y < height; ++y)
                            for (u32 x = 0; x < width; ++x)
                            {
                                u8* pixel = pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
                                const u8* surface = nearest(*metallicRoughness, x, y);
                                pixel[0] = nearest(*occlusion, x, y)[0];
                                pixel[1] = surface[1];
                                pixel[2] = surface[2];
                                pixel[3] = 255;
                            }
                    }
                    else
                    {
                        pixels = OpaqueCopy(shape);
                        if (metallicRoughness && occlusion && metallicRoughness != occlusion)
                            for (size_t offset = 0; offset < pixels.size(); offset += 4)
                                pixels[offset] = occlusion->Rgba8[offset];
                    }
                    if (!occlusion)
                    {
                        for (size_t offset = 0; offset < pixels.size(); offset += 4)
                            pixels[offset] = 255;
                    }
                    else if (!metallicRoughness)
                    {
                        for (size_t offset = 0; offset < pixels.size(); offset += 4)
                        {
                            pixels[offset] = occlusion->Rgba8[offset];
                            pixels[offset + 1] = 255;
                            pixels[offset + 2] = 255;
                        }
                    }
                    if (!AddTexture(package, slotIndex, key, width, height,
                        std::move(pixels), ormSampler))
                        return false;
                }
                if (const TextureKey key { TextureRole::Normal, slot.Normal.Image, nullptr, true };
                    slot.Normal.Image && !ReuseTexture(package, slotIndex, key, slot.Normal.Sampler))
                {
                    if (!DecodeImage(slot.Normal.Image, "normal", decoded)
                        || !AddTexture(package, slotIndex, key, decoded->Width, decoded->Height,
                            OpaqueCopy(*decoded), slot.Normal.Sampler))
                        return false;
                }
                if (const TextureKey key { TextureRole::Emissive, slot.Emissive.Image, nullptr, true };
                    slot.Emissive.Image && !ReuseTexture(package, slotIndex, key, slot.Emissive.Sampler))
                {
                    if (!DecodeImage(slot.Emissive.Image, "emissive", decoded)
                        || !AddTexture(package, slotIndex, key, decoded->Width, decoded->Height,
                            OpaqueCopy(*decoded), slot.Emissive.Sampler))
                        return false;
                }
                return true;
            }

            bool BuildMaterial(MaterialAsset& material, u32 slot)
            {
                const MaterialSlotSource& resolved = m_Materials[slot];
                const cgltf_material* gltfMaterial = resolved.Source;
                std::string fallbackName = ReadableName(m_Declaration.ProductName.c_str(), "Fab Material");
                if (m_Materials.size() > 1)
                    fallbackName = gltfMaterial ? fallbackName + " " + std::to_string(slot + 1) : "Default";
                material.Name = gltfMaterial && gltfMaterial->name
                    ? ReadableName(gltfMaterial->name, fallbackName) : fallbackName;
                material.ShadingModel = MaterialShadingModel::Standard;
                material.AlphaMode = MaterialAlphaMode::Opaque;
                material.EmissiveStrength = 1.0f;
                float baseColor[3] { 1.0f, 1.0f, 1.0f };
                float metallic = 1.0f;
                float roughness = 1.0f;
                float normalScale = 1.0f;
                float occlusionStrength = 1.0f;
                float emissive[3] { 0.0f, 0.0f, 0.0f };
                if (gltfMaterial)
                {
                    const cgltf_material& source = *gltfMaterial;
                    material.TwoSided = source.double_sided != 0;
                    if (source.unlit)
                        material.ShadingModel = MaterialShadingModel::Unlit;
                    if (source.has_emissive_strength)
                        material.EmissiveStrength = QuantizeToMaterialPrecision(source.emissive_strength.emissive_strength);
                    ReadGltfAlpha(source, material);
                    material.AlphaCutoff = QuantizeToMaterialPrecision(material.AlphaCutoff);
                    material.Opacity = QuantizeToMaterialPrecision(material.Opacity);
                    material.Transmission = QuantizeToMaterialPrecision(material.Transmission);
                    std::copy(std::begin(source.pbr_metallic_roughness.base_color_factor),
                        std::begin(source.pbr_metallic_roughness.base_color_factor) + 3, baseColor);
                    metallic = source.pbr_metallic_roughness.metallic_factor * resolved.AverageMetallic;
                    roughness = source.pbr_metallic_roughness.roughness_factor * resolved.AverageRoughness;
                    std::copy(std::begin(source.emissive_factor), std::end(source.emissive_factor), emissive);
                    if (source.normal_texture.texture)
                        normalScale = source.normal_texture.scale;
                    if (source.occlusion_texture.texture)
                        occlusionStrength = source.occlusion_texture.scale;
                }
                bool painted = false;
                for (size_t channel = 0; channel < 3; ++channel)
                {
                    const VertexTint& tint = resolved.Tint;
                    // One 8-bit step of difference still counts as one colour.
                    const bool uniform = tint.Highest[channel] - tint.Lowest[channel] <= 1.5f / 255.0f;
                    painted |= !uniform;
                    const float factor = uniform ? tint.Highest[channel]
                        : static_cast<float>(tint.Sum[channel] / static_cast<double>(std::max<u64>(tint.Count, 1)));
                    baseColor[channel] *= std::clamp(factor, 0.0f, 1.0f);
                }
                if (painted)
                    Note("colours painted on the vertices are not drawn; their average colours the whole material", gltfMaterial);
                material.BaseColor = { QuantizeToMaterialPrecision(baseColor[0]),
                    QuantizeToMaterialPrecision(baseColor[1]), QuantizeToMaterialPrecision(baseColor[2]) };
                material.Metallic = QuantizeToMaterialPrecision(metallic);
                material.Roughness = QuantizeToMaterialPrecision(roughness);
                material.NormalScale = QuantizeToMaterialPrecision(normalScale);
                material.OcclusionStrength = QuantizeToMaterialPrecision(occlusionStrength);
                material.EmissiveColor = { QuantizeToMaterialPrecision(emissive[0]),
                    QuantizeToMaterialPrecision(emissive[1]), QuantizeToMaterialPrecision(emissive[2]) };
                if (!IsValidMaterialAssetValues(material))
                    return Fail("material factors are outside the range supported by the engine material");
                return true;
            }

            bool AssembleAssets(FabGltfPreparedPackage& package)
            {
                const auto describe = [this](AssetType type, std::string_view role, std::string name)
                {
                    FabGltfPreparedAsset asset;
                    asset.Type = type;
                    asset.SemanticRole = std::string(role);
                    asset.Handle = ComputeFabStableAssetHandle(m_StreamId, type, role);
                    asset.LogicalPath = LogicalPathForRole(role);
                    asset.RegistrySourcePath = "fab:" + m_StreamId + "/" + asset.LogicalPath;
                    asset.Name = std::move(name);
                    asset.GenerationRelativeCookedPath = std::string(ArtifactDirectory(type)) + "/"
                        + std::to_string(asset.Handle) + ArtifactExtension(type);
                    return asset;
                };
                const std::string productName = SanitizeName(m_Declaration.ProductName, "Fab Asset");
                // A file holding one mesh keeps that mesh's name; its escapes are still literal here.
                std::string meshName = productName;
                if (!m_LocalFile.empty())
                    meshName = ReadableName(m_Declaration.ProductName.c_str(), productName);
                if (!m_LocalFile.empty() && m_Data->meshes_count == 1 && m_Data->meshes[0].name)
                    if (const std::string decoded = DecodeUri(m_Data->meshes[0].name); !decoded.empty())
                        meshName = decoded; // the registry replaces control characters
                package.Assets.push_back(describe(AssetType::Mesh, kMeshRole, meshName));
                for (u32 slot = 0; slot < package.Materials.size(); ++slot)
                    package.Assets.push_back(describe(AssetType::Material, RoleForSlot(kMaterialRole, slot),
                        package.Materials[slot].Name));
                for (size_t index = 0; index < package.Textures.size(); ++index)
                {
                    const TextureRoleSpec& spec = GetRoleSpec(package.Textures[index].Role);
                    const u32 slot = m_TextureSlots[index];
                    package.Assets.push_back(describe(AssetType::Texture, RoleForSlot(spec.SemanticRole, slot),
                        (slot == 0 ? productName : SanitizeName(package.Materials[slot].Name, productName))
                            + " " + std::string(spec.Label)));
                }
                if (package.Assets.front().Handle == kInvalidAssetHandle)
                    return Fail("stable asset handle could not be derived");

                package.Mesh.Asset = package.Assets[0].Handle;
                package.Mesh.SourcePath = package.Assets[0].RegistrySourcePath;
                std::string meshError;
                if (!ValidateMeshArtifact(package.Mesh, meshError))
                    return Fail(meshError);

                if (!m_LocalFile.empty())
                    return true;
                FabImportReceipt draft = m_Declaration;
                draft.StreamId = m_StreamId;
                draft.GenerationId = m_GenerationId;
                draft.ExpandedTreeSha256 = m_Snapshot.GetTreeSha256();
                draft.ImporterVersion = std::string(kFabGltfImporterVersion);
                draft.CookerVersion = std::string(kFabGltfCookerVersion);
                for (const FabGltfPreparedAsset& asset : package.Assets)
                {
                    FabImportedAssetRecord record;
                    record.Handle = asset.Handle;
                    record.Type = asset.Type;
                    record.SemanticRole = asset.SemanticRole;
                    record.LogicalPath = asset.LogicalPath;
                    record.GenerationRelativeCookedPath = asset.GenerationRelativeCookedPath;
                    draft.Assets.push_back(std::move(record));
                }
                package.ReceiptDraft = std::move(draft);
                return true;
            }

            const LocalPackageSnapshot& m_Snapshot;
            const FabImportReceipt& m_Declaration;
            const FabGltfPrepareOptions& m_Options;
            std::filesystem::path m_LocalFile; // empty for a Fab package
            std::string m_RootPath;
            std::string m_Error;
            bool m_IsGlb = false;
            std::string m_StreamId;
            std::string m_GenerationId;
            std::unordered_map<std::string, u64> m_Files;
            std::vector<u8> m_Root;
            std::vector<std::vector<u8>> m_BufferStorage;
            std::unique_ptr<cgltf_data, decltype(&cgltf_free)> m_Data;
            std::vector<PrimitiveInstance> m_Instances;
            std::vector<std::array<double, 16>> m_NodeWorld;
            std::vector<MaterialSlotSource> m_Materials;
            std::map<TextureKey, AssetHandle> m_CookedTextures;
            // Material slot each prepared texture was cooked for.
            std::vector<u32> m_TextureSlots;
            // Plain-language lines about what was ignored or approximated, with the materials concerned.
            std::vector<std::pair<std::string, std::vector<std::string>>> m_Notes;
            bool m_Quantized = false;
            bool m_DeriveNormals = false;
            u64 m_TotalVertices = 0;
            u64 m_TotalIndices = 0;
            u64 m_MaxInstanceVertices = 0;
            u64 m_MaxInstanceIndices = 0;
            u64 m_DecodedBytes = 0;
            std::unordered_map<const cgltf_image*, DecodedCommonImage> m_Decoded;
        };
    }

    bool PrepareFabGltfPackage(const LocalPackageSnapshot& snapshot, const FabImportReceipt& declaration,
        const FabGltfPrepareOptions& options, FabGltfPreparedPackage& out, std::string& error)
    {
        PrepareSession session(snapshot, declaration, options);
        return session.Run(out, error);
    }

    bool ConvertLocalGltf(const std::filesystem::path& file, const FabGltfPrepareOptions& options,
        FabGltfPreparedPackage& out, std::string& error)
    {
        const LocalPackageSnapshot noSnapshot;
        FabImportReceipt naming;
        const std::u8string stem = file.stem().u8string();
        naming.ProductName.assign(stem.begin(), stem.end());
        PrepareSession session(noSnapshot, naming, options);
        session.UseLocalFile(file);
        return session.Run(out, error);
    }

    std::string GetFabCookedRoot(std::string_view generationId)
    {
        if (!IsLowerHex64(generationId))
            return {};
        return "fab/" + std::string(generationId);
    }

    std::filesystem::path GetFabGltfCookedMaterialPath(AssetHandle material, std::string_view cookedRoot,
        const std::filesystem::path& cookedArtifactBase)
    {
        if (material == kInvalidAssetHandle || cookedRoot.empty() || !AssetRegistry::IsValidCookedRoot(cookedRoot)
            || cookedArtifactBase.empty() || !cookedArtifactBase.is_absolute())
            return {};
        return (cookedArtifactBase / std::filesystem::path(std::string(cookedRoot)) / "materials"
            / (std::to_string(material) + ".spiralmat")).lexically_normal();
    }

    namespace
    {
        // Removes exactly the files and directories this call created.
        class StagingCleanup
        {
        public:
            ~StagingCleanup()
            {
                if (m_Armed)
                    Run();
            }

            void TrackDirectory(const std::filesystem::path& path) { m_Directories.push_back(path); }
            void TrackFile(const std::filesystem::path& path) { m_Files.push_back(path); }
            void Release() { m_Armed = false; }

        private:
            void Run() noexcept
            {
                std::error_code ignored;
                for (auto file = m_Files.rbegin(); file != m_Files.rend(); ++file)
                    std::filesystem::remove(*file, ignored);
                for (auto directory = m_Directories.rbegin(); directory != m_Directories.rend(); ++directory)
                    std::filesystem::remove(*directory, ignored);
            }

            std::vector<std::filesystem::path> m_Files;
            std::vector<std::filesystem::path> m_Directories;
            bool m_Armed = true;
        };

        bool HashFile(const std::filesystem::path& path, std::string& digest)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return false;
            Sha256Builder hash;
            std::array<char, 64 * 1024> buffer {};
            while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || input.gcount() > 0)
                hash.Update(std::span<const u8>(reinterpret_cast<const u8*>(buffer.data()),
                    static_cast<size_t>(input.gcount())));
            if (!input.eof())
                return false;
            digest = hash.FinalizeHex();
            return true;
        }

        bool SameMesh(const MeshArtifact& left, const MeshArtifact& right)
        {
            if (left.Asset != right.Asset || left.SourcePath != right.SourcePath
                || left.Primitives.size() != right.Primitives.size() || left.Vertices.size() != right.Vertices.size()
                || left.Indices != right.Indices)
                return false;
            for (size_t index = 0; index < left.Primitives.size(); ++index)
            {
                const MeshArtifactPrimitive& a = left.Primitives[index];
                const MeshArtifactPrimitive& b = right.Primitives[index];
                if (a.SourceMeshIndex != b.SourceMeshIndex || a.SourcePrimitiveIndex != b.SourcePrimitiveIndex
                    || a.VertexByteOffset != b.VertexByteOffset || a.VertexByteSize != b.VertexByteSize
                    || a.IndexByteOffset != b.IndexByteOffset || a.IndexByteSize != b.IndexByteSize
                    || a.MaterialSlot != b.MaterialSlot)
                    return false;
            }
            return std::memcmp(left.Vertices.data(), right.Vertices.data(),
                left.Vertices.size() * sizeof(MeshArtifactVertex)) == 0;
        }

        bool SameTexture(const TextureArtifact& left, const TextureArtifact& right)
        {
            if (left.Asset != right.Asset || left.SourcePath != right.SourcePath || left.Role != right.Role
                || left.ColorSpace != right.ColorSpace || left.TargetProfile != right.TargetProfile
                || left.CookedFormat != right.CookedFormat || left.HasAlpha != right.HasAlpha
                || left.Mips.size() != right.Mips.size() || left.Payload != right.Payload)
                return false;
            for (size_t index = 0; index < left.Mips.size(); ++index)
                if (left.Mips[index].Width != right.Mips[index].Width || left.Mips[index].Height != right.Mips[index].Height
                    || left.Mips[index].ByteOffset != right.Mips[index].ByteOffset
                    || left.Mips[index].ByteSize != right.Mips[index].ByteSize)
                    return false;
            return true;
        }

        bool SameMaterial(const MaterialAsset& left, const MaterialAsset& right)
        {
            const auto vec = [](const Math::Vec3& a, const Math::Vec3& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; };
            return left.Name == right.Name && left.ShadingModel == right.ShadingModel && left.AlphaMode == right.AlphaMode
                && left.TwoSided == right.TwoSided && vec(left.BaseColor, right.BaseColor)
                && left.Metallic == right.Metallic && left.Roughness == right.Roughness
                && left.NormalScale == right.NormalScale && left.OcclusionStrength == right.OcclusionStrength
                && vec(left.EmissiveColor, right.EmissiveColor) && left.EmissiveStrength == right.EmissiveStrength
                && left.AlphaCutoff == right.AlphaCutoff && left.Opacity == right.Opacity
                && left.Transmission == right.Transmission
                && left.Textures.BaseColor == right.Textures.BaseColor && left.Textures.Normal == right.Textures.Normal
                && left.Textures.Orm == right.Textures.Orm && left.Textures.Emissive == right.Textures.Emissive
                && left.Textures.Opacity == right.Textures.Opacity
                && left.Textures.CallistoControl == right.Textures.CallistoControl
                && left.Samplers.BaseColor == right.Samplers.BaseColor && left.Samplers.Normal == right.Samplers.Normal
                && left.Samplers.Orm == right.Samplers.Orm && left.Samplers.Emissive == right.Samplers.Emissive
                && left.Samplers.Opacity == right.Samplers.Opacity
                && left.Samplers.CallistoControl == right.Samplers.CallistoControl;
        }
    }

    bool StageFabGltfGeneration(const FabGltfPreparedPackage& prepared, const std::filesystem::path& stagingBase,
        const FabGltfStageOptions& options, FabGltfStagedGeneration& out, std::string& error)
    {
        const auto fail = [&error](std::string message)
        {
            error = std::move(message);
            return false;
        };
        try
        {
            const std::string cookedRoot = GetFabCookedRoot(prepared.ReceiptDraft.GenerationId);
            const size_t firstTexture = 1 + prepared.Materials.size();
            if (cookedRoot.empty() || prepared.Materials.empty()
                || prepared.Assets.size() != firstTexture + prepared.Textures.size()
                || prepared.ReceiptDraft.Assets.size() != prepared.Assets.size()
                || prepared.Mesh.Asset != prepared.Assets[0].Handle)
                return fail("prepared Fab package is incomplete");
            for (size_t index = 0; index < prepared.Assets.size(); ++index)
                if (prepared.ReceiptDraft.Assets[index].Handle != prepared.Assets[index].Handle
                    || prepared.ReceiptDraft.Assets[index].GenerationRelativeCookedPath
                        != prepared.Assets[index].GenerationRelativeCookedPath
                    || (index >= firstTexture && prepared.Textures[index - firstTexture].Asset != prepared.Assets[index].Handle))
                    return fail("prepared Fab package is incomplete");
            if (std::locale() != std::locale::classic())
                return fail("cooked artifacts require the classic global C++ locale");

            const auto checkpoint = [&options, &error](FabGltfStage stage, std::string_view label)
            {
                if (options.TestHook)
                    options.TestHook(stage, label);
                if (options.IsCancelled && options.IsCancelled())
                {
                    error = "Fab glTF staging was cancelled";
                    return false;
                }
                return true;
            };
            if (!checkpoint(FabGltfStage::Started, {}))
                return false;

            std::error_code filesystemError;
            const std::filesystem::file_status baseStatus = std::filesystem::symlink_status(stagingBase, filesystemError);
            if (filesystemError || !std::filesystem::is_directory(baseStatus) || !stagingBase.is_absolute())
                return fail("staging base must be an existing absolute directory");
            const std::filesystem::path fabDirectory = stagingBase / "fab";
            const std::filesystem::path generationDirectory = fabDirectory / prepared.ReceiptDraft.GenerationId;
            const std::filesystem::file_status generationStatus =
                std::filesystem::symlink_status(generationDirectory, filesystemError);
            if (std::filesystem::exists(generationStatus))
                return fail("staged generation directory already exists");

            StagingCleanup cleanup;
            const auto createDirectory = [&](const std::filesystem::path& path)
            {
                std::error_code createError;
                if (!std::filesystem::create_directory(path, createError) || createError)
                    return false;
                cleanup.TrackDirectory(path);
                return true;
            };
            const std::filesystem::file_status fabStatus = std::filesystem::symlink_status(fabDirectory, filesystemError);
            if (std::filesystem::exists(fabStatus) ? !std::filesystem::is_directory(fabStatus)
                    : !createDirectory(fabDirectory))
                return fail("could not create the staging generation directories");
            if (!createDirectory(generationDirectory))
                return fail("could not create the staging generation directories");
            for (const char* name : { "meshes", "textures", "materials" })
                if (!createDirectory(generationDirectory / name))
                    return fail("could not create the staging generation directories");
            if (!checkpoint(FabGltfStage::StagingDirectoriesCreated, {}))
                return false;

            FabImportReceipt receipt = prepared.ReceiptDraft;
            const auto stageArtifact = [&](size_t index, auto&& store, auto&& verify) -> bool
            {
                const FabGltfPreparedAsset& asset = prepared.Assets[index];
                if (!checkpoint(FabGltfStage::ArtifactWritten, asset.LogicalPath))
                    return false;
                const std::filesystem::path path = generationDirectory / asset.GenerationRelativeCookedPath;
                std::string artifactError;
                cleanup.TrackFile(path);
                if (!store(path, artifactError))
                    return fail("could not write " + asset.LogicalPath + ": " + artifactError);
                if (!verify(path, artifactError))
                    return fail("staged " + asset.LogicalPath + " does not read back identically: " + artifactError);
                if (!HashFile(path, receipt.Assets[index].ArtifactSha256))
                    return fail("could not hash staged " + asset.LogicalPath);
                return checkpoint(FabGltfStage::ArtifactWritten, asset.LogicalPath);
            };

            if (!stageArtifact(0,
                    [&](const std::filesystem::path& path, std::string& e) { return StoreMeshArtifact(path, prepared.Mesh, e); },
                    [&](const std::filesystem::path& path, std::string& e)
                    {
                        MeshArtifact loaded;
                        if (!LoadMeshArtifact(path, loaded, e))
                            return false;
                        if (!SameMesh(loaded, prepared.Mesh))
                            e = "mesh differs after reload";
                        return e.empty();
                    }))
                return false;
            for (size_t slot = 0; slot < prepared.Materials.size(); ++slot)
            {
                const MaterialAsset& material = prepared.Materials[slot];
                if (!stageArtifact(1 + slot,
                        [&](const std::filesystem::path& path, std::string& e)
                        {
                            if (material.SaveToFile(path))
                                return true;
                            e = "material file could not be saved";
                            return false;
                        },
                        [&](const std::filesystem::path& path, std::string& e)
                        {
                            MaterialAsset loaded;
                            if (!MaterialAsset::LoadFromFile(path, loaded) || !SameMaterial(loaded, material))
                                e = "material differs after reload";
                            return e.empty();
                        }))
                    return false;
            }
            for (size_t index = 0; index < prepared.Textures.size(); ++index)
            {
                const TextureArtifact& texture = prepared.Textures[index];
                if (!stageArtifact(firstTexture + index,
                        [&](const std::filesystem::path& path, std::string& e) { return StoreTextureArtifact(path, texture, e); },
                        [&](const std::filesystem::path& path, std::string& e)
                        {
                            TextureArtifact loaded;
                            if (!LoadTextureArtifact(path, loaded, e))
                                return false;
                            if (!SameTexture(loaded, texture))
                                e = "texture differs after reload";
                            return e.empty();
                        }))
                    return false;
            }

            FabImportReceipt validated = receipt;
            validated.Relation = FabGenerationRelation::Initial;
            validated.RelatedStreamId.clear();
            validated.RelatedGenerationId.clear();
            std::string receiptError;
            if (!ValidateFabImportReceipt(validated, receiptError))
                return fail("staged receipt is invalid: " + receiptError);
            if (!checkpoint(FabGltfStage::StagingCompleted, {}))
                return false;

            out.CookedRoot = cookedRoot;
            out.Receipt = std::move(receipt);
            cleanup.Release();
            error.clear();
            return true;
        }
        catch (...)
        {
            return fail("Fab glTF staging failed on an exception or allocation failure");
        }
    }

    bool BuildFabGltfCandidate(const AssetRegistry& baseRegistry, const FabReceiptCollection& priorReceipts,
        const FabGltfPreparedPackage& prepared, const FabGltfStagedGeneration& staged,
        const std::filesystem::path& finalCookedBase, FabGltfCandidate& out, std::string& error)
    {
        try
        {
            FabImportReceipt receipt = staged.Receipt;
            const std::string cookedRoot = GetFabCookedRoot(receipt.GenerationId);
            if (cookedRoot.empty() || cookedRoot != staged.CookedRoot || prepared.Assets.size() != receipt.Assets.size()
                || prepared.Assets.size() != 1 + prepared.Materials.size() + prepared.Textures.size())
            {
                error = "staged Fab generation does not match the prepared package";
                return false;
            }
            for (size_t index = 0; index < prepared.Assets.size(); ++index)
                if (prepared.Assets[index].Handle != receipt.Assets[index].Handle
                    || prepared.Assets[index].SemanticRole != receipt.Assets[index].SemanticRole)
                {
                    error = "staged Fab receipt assets do not match the prepared package";
                    return false;
                }

            AssetRegistry candidateRegistry = baseRegistry;
            if (!baseRegistry.GetCookedArtifactBasePath().empty())
            {
                AssetRegistry probe;
                if (!probe.SetCookedArtifactBasePath(finalCookedBase)
                    || probe.GetCookedArtifactBasePath() != baseRegistry.GetCookedArtifactBasePath())
                {
                    error = "candidate cooked base differs from the registry's cooked artifact base";
                    return false;
                }
            }
            else if (!candidateRegistry.SetCookedArtifactBasePath(finalCookedBase))
            {
                error = "candidate cooked base path is invalid";
                return false;
            }

            if (!AssignFabGenerationRelation(priorReceipts, receipt, error))
                return false;
            const FabReceiptDecision decision = ClassifyFabImportReceipt(priorReceipts, receipt);
            switch (decision.Kind)
            {
                case FabReceiptDecisionKind::ExactReuse:
                case FabReceiptDecisionKind::AddNewStream:
                case FabReceiptDecisionKind::AddProductUpdateStream:
                case FabReceiptDecisionKind::ReplaceSameStreamSource:
                    break;
                default:
                    out.Decision = decision;
                    error = decision.Diagnostic;
                    return false;
            }

            const auto metadataFor = [](const FabGltfPreparedAsset& asset, const std::string& root)
            {
                AssetMetadata metadata;
                metadata.Handle = asset.Handle;
                metadata.Type = asset.Type;
                metadata.SourcePath = asset.RegistrySourcePath;
                metadata.Name = asset.Name;
                metadata.SourcePolicy = AssetSourcePolicy::ImmutablePackage;
                metadata.CookedRoot = root;
                return metadata;
            };

            FabGltfCandidate candidate;
            candidate.Decision = decision;
            candidate.Receipts = priorReceipts;
            candidate.Materials = prepared.Materials;
            candidate.Receipt = receipt;
            if (decision.Kind == FabReceiptDecisionKind::ExactReuse)
            {
                const std::string existingRoot = GetFabCookedRoot(decision.ExistingGenerationId);
                for (const FabGltfPreparedAsset& asset : prepared.Assets)
                {
                    const AssetMetadata* existing = baseRegistry.GetAsset(asset.Handle);
                    if (!existing || existing->Type != asset.Type || existing->SourcePath != asset.RegistrySourcePath
                        || existing->SourcePolicy != AssetSourcePolicy::ImmutablePackage
                        || existing->CookedRoot != existingRoot)
                    {
                        error = "registry does not hold the previously accepted Fab generation";
                        return false;
                    }
                }
                candidate.Registry = baseRegistry;
                candidate.NeedsPublish = false;
                out = std::move(candidate);
                error.clear();
                return true;
            }

            if (decision.Kind == FabReceiptDecisionKind::ReplaceSameStreamSource)
            {
                const AssetGeneration expected { AssetSourcePolicy::ImmutablePackage, GetFabCookedRoot(decision.ExistingGenerationId) };
                const AssetGeneration replacement { AssetSourcePolicy::ImmutablePackage, cookedRoot };
                for (const FabGltfPreparedAsset& asset : prepared.Assets)
                {
                    const AssetMetadata* existing = candidateRegistry.GetAsset(asset.Handle);
                    if (!existing || existing->Type != asset.Type || existing->SourcePath != asset.RegistrySourcePath
                        || !candidateRegistry.CompareAndSwapAssetGeneration(asset.Handle, expected, replacement))
                    {
                        error = "registry does not hold the previous generation of this Fab stream";
                        return false;
                    }
                }
            }
            else
            {
                for (const FabGltfPreparedAsset& asset : prepared.Assets)
                {
                    if (candidateRegistry.Contains(asset.Handle)
                        || !candidateRegistry.RegisterAsset(metadataFor(asset, cookedRoot)))
                    {
                        error = "registry already contains or cannot register an asset of this Fab generation";
                        return false;
                    }
                }
            }

            FabGltfCandidate accepted = std::move(candidate);
            accepted.Registry = std::move(candidateRegistry);
            FabReceiptDecision addDecision;
            if (!AddFabImportReceipt(accepted.Receipts, receipt, addDecision, error))
                return false;
            out = std::move(accepted);
            error.clear();
            return true;
        }
        catch (...)
        {
            error = "Fab glTF candidate construction failed on an exception or allocation failure";
            return false;
        }
    }
}
