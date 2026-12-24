#include "Engine/Assets/GltfImporter.h"

#include "Engine/Assets/AssetFileSystem.h"
#include "Engine/Assets/CommonImage.h"
#include "Engine/Assets/GltfBounds.h"
#include "Engine/Assets/LocalPackageSnapshot.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/TextureArtifact.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <limits>
#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <system_error>
#include <tuple>
#include <utility>

namespace Engine
{
    namespace
    {
        std::string GetResultName(cgltf_result result)
        {
            switch (result)
            {
                case cgltf_result_success: return "success";
                case cgltf_result_data_too_short: return "data too short";
                case cgltf_result_unknown_format: return "unknown format";
                case cgltf_result_invalid_json: return "invalid JSON";
                case cgltf_result_invalid_gltf: return "invalid glTF";
                case cgltf_result_invalid_options: return "invalid parser options";
                case cgltf_result_file_not_found: return "file not found";
                case cgltf_result_io_error: return "I/O error";
                case cgltf_result_out_of_memory: return "out of memory";
                case cgltf_result_legacy_gltf: return "legacy glTF";
                case cgltf_result_max_enum: return "unknown parser error";
            }

            return "unknown parser error";
        }

        bool HasSupportedExtension(const std::filesystem::path& path)
        {
            std::string extension = path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            return extension == ".gltf" || extension == ".glb";
        }

        std::string GetMeshName(const cgltf_mesh& mesh, std::size_t meshIndex, const std::filesystem::path& sourcePath)
        {
            if (mesh.name && mesh.name[0] != '\0')
            {
                // cgltf copies the raw JSON string, so escapes such as \n or \" are still
                // literal; decode them (the registry then replaces any control characters).
                std::string decoded(mesh.name);
                decoded.resize(cgltf_decode_string(decoded.data()));
                if (!decoded.empty())
                    return decoded;
            }

            const std::string stem = sourcePath.stem().string();
            return stem.empty() ? "Mesh " + std::to_string(meshIndex) : stem + " Mesh " + std::to_string(meshIndex);
        }

        const cgltf_accessor* FindAttributeAccessor(const cgltf_primitive& primitive, cgltf_attribute_type type)
        {
            for (cgltf_size attributeIndex = 0; attributeIndex < primitive.attributes_count; ++attributeIndex)
            {
                const cgltf_attribute& attribute = primitive.attributes[attributeIndex];
                if (attribute.type == type)
                    return attribute.data;
            }

            return nullptr;
        }

        bool HasExtension(char* const* extensions, cgltf_size extensionCount, std::string_view name)
        {
            for (cgltf_size index = 0; index < extensionCount; ++index)
                if (extensions[index] && name == extensions[index])
                    return true;
            return false;
        }

        // The importer only reads mesh geometry, so only extensions that change how geometry is
        // stored matter: ignoring one yields an all-zero or garbage mesh instead of an error.
        bool IsGeometryAlteringExtension(std::string_view name)
        {
            return name == "KHR_draco_mesh_compression" || name == "EXT_meshopt_compression"
                || name == "KHR_meshopt_compression" || name == "EXT_mesh_gpu_instancing";
        }

        bool HasUnsupportedGeometryEncoding(const cgltf_data& document, std::string& error)
        {
            for (cgltf_size index = 0; index < document.extensions_required_count; ++index)
                if (document.extensions_required[index] && IsGeometryAlteringExtension(document.extensions_required[index]))
                {
                    error = std::string("glTF requires the unsupported extension ") + document.extensions_required[index];
                    return true;
                }
            for (cgltf_size index = 0; index < document.buffer_views_count; ++index)
                if (document.buffer_views[index].has_meshopt_compression)
                {
                    error = "glTF uses unsupported meshopt-compressed geometry";
                    return true;
                }
            for (cgltf_size mesh = 0; mesh < document.meshes_count; ++mesh)
                for (cgltf_size primitive = 0; primitive < document.meshes[mesh].primitives_count; ++primitive)
                    if (document.meshes[mesh].primitives[primitive].has_draco_mesh_compression)
                    {
                        error = "glTF uses unsupported Draco-compressed geometry";
                        return true;
                    }
            return false;
        }

        // External buffers must stay inside the glTF's own directory and under a sane size, with
        // the same traversal, scheme and percent-encoding rules the Fab intake applies.
        bool ValidateBufferSources(const cgltf_data& document, const std::filesystem::path& sourcePath, std::string& error)
        {
            const LocalPackageSnapshotLimits limits;
            const std::string rootName = sourcePath.filename().generic_string();
            u64 total = 0;
            for (cgltf_size index = 0; index < document.buffers_count; ++index)
            {
                const cgltf_buffer& buffer = document.buffers[index];
                if (buffer.size > limits.MaximumFileBytes || buffer.size > limits.MaximumAggregateBytes - total)
                {
                    error = "glTF buffer exceeds the import size limit";
                    return false;
                }
                total += buffer.size;
                if (!buffer.uri || std::string_view(buffer.uri).starts_with("data:"))
                    continue;
                std::string relativePath;
                std::string resolveError;
                if (!ResolveGltfDependencyUri(rootName, buffer.uri, limits, relativePath, resolveError))
                {
                    error = "glTF buffer URI is not allowed: " + resolveError;
                    return false;
                }
            }
            return true;
        }

        bool AppendPrimitive(
            const cgltf_primitive& primitive,
            u32 sourceMeshIndex,
            u32 sourcePrimitiveIndex,
            bool meshQuantizationDeclaredRequired,
            MeshArtifact& artifact,
            GltfMeshImportInfo& importedMesh,
            std::string& outError)
        {
            const cgltf_accessor* positionAccessor = FindAttributeAccessor(primitive, cgltf_attribute_type_position);
            if (primitive.type != cgltf_primitive_type_triangles || !positionAccessor
                || positionAccessor->type != cgltf_type_vec3 || positionAccessor->component_type != cgltf_component_type_r_32f)
            {
                ++importedMesh.UnsupportedPrimitiveCount;
                return true;
            }
            const cgltf_size sourceIndexCount = primitive.indices ? primitive.indices->count : positionAccessor->count;
            if (sourceIndexCount == 0 || sourceIndexCount % 3 != 0
                || positionAccessor->count > std::numeric_limits<u32>::max()
                || artifact.Vertices.size() + positionAccessor->count > std::numeric_limits<u32>::max())
            {
                ++importedMesh.UnsupportedPrimitiveCount;
                return true;
            }

            const u32 vertexOffset = static_cast<u32>(artifact.Vertices.size());
            const u32 indexOffset = static_cast<u32>(artifact.Indices.size());
            artifact.Vertices.reserve(artifact.Vertices.size() + positionAccessor->count);
            const cgltf_accessor* normalAccessor = FindAttributeAccessor(primitive, cgltf_attribute_type_normal);
            const bool quantizedNormal = normalAccessor
                && (normalAccessor->component_type == cgltf_component_type_r_8
                    || normalAccessor->component_type == cgltf_component_type_r_16);
            if (normalAccessor && (normalAccessor->type != cgltf_type_vec3
                || normalAccessor->count != positionAccessor->count
                || (normalAccessor->component_type != cgltf_component_type_r_32f
                    && !(quantizedNormal && normalAccessor->normalized
                        && meshQuantizationDeclaredRequired))))
            {
                outError = "glTF NORMAL must be FLOAT or normalized signed BYTE/SHORT with required KHR_mesh_quantization";
                return false;
            }
            const cgltf_accessor* uvAccessor = nullptr;
            for (cgltf_size index = 0; index < primitive.attributes_count; ++index)
                if (primitive.attributes[index].type == cgltf_attribute_type_texcoord && primitive.attributes[index].index == 0)
                    uvAccessor = primitive.attributes[index].data;
            if (uvAccessor && (uvAccessor->type != cgltf_type_vec2 || uvAccessor->count != positionAccessor->count))
            {
                outError = "glTF TEXCOORD_0 accessor must be a VEC2 matching POSITION count";
                return false;
            }
            // glTF ignores tangents without normals. An unusable accessor, or any invalid value
            // in it, leaves the primitive without tangents and they are generated instead.
            const cgltf_accessor* tangentAccessor = normalAccessor
                ? FindAttributeAccessor(primitive, cgltf_attribute_type_tangent) : nullptr;
            bool tangentsValid = tangentAccessor && tangentAccessor->type == cgltf_type_vec4
                && tangentAccessor->count == positionAccessor->count
                && (tangentAccessor->component_type == cgltf_component_type_r_32f || tangentAccessor->normalized);
            for (cgltf_size vertexIndex = 0; vertexIndex < positionAccessor->count; ++vertexIndex)
            {
                MeshArtifactVertex vertex;
                if (!cgltf_accessor_read_float(positionAccessor, vertexIndex, vertex.Position, 3))
                {
                    outError = "could not read glTF POSITION data";
                    return false;
                }
                if (normalAccessor)
                {
                    if (!cgltf_accessor_read_float(normalAccessor, vertexIndex, vertex.Normal, 3))
                    {
                        outError = "could not read glTF NORMAL data";
                        return false;
                    }
                    const double lengthSquared = static_cast<double>(vertex.Normal[0]) * vertex.Normal[0]
                        + static_cast<double>(vertex.Normal[1]) * vertex.Normal[1]
                        + static_cast<double>(vertex.Normal[2]) * vertex.Normal[2];
                    if (!std::isfinite(lengthSquared) || lengthSquared <= 0.0)
                    {
                        outError = "glTF NORMAL accessor contains non-finite or zero-length data";
                        return false;
                    }
                    const double inverseLength = 1.0 / std::sqrt(lengthSquared);
                    for (float& component : vertex.Normal)
                        component = static_cast<float>(component * inverseLength);
                }
                if (uvAccessor && (!cgltf_accessor_read_float(uvAccessor, vertexIndex, vertex.UV, 2)
                    || !std::isfinite(vertex.UV[0]) || !std::isfinite(vertex.UV[1])))
                {
                    outError = "glTF TEXCOORD_0 accessor contains unreadable or nonfinite data";
                    return false;
                }
                if (tangentsValid)
                {
                    float (&tangent)[4] = vertex.Tangent;
                    tangentsValid = cgltf_accessor_read_float(tangentAccessor, vertexIndex, tangent, 4);
                    const double length = std::sqrt(static_cast<double>(tangent[0]) * tangent[0]
                        + static_cast<double>(tangent[1]) * tangent[1] + static_cast<double>(tangent[2]) * tangent[2]);
                    for (size_t axis = 0; axis < 3; ++axis)
                        tangent[axis] = static_cast<float>(tangent[axis] / length);
                    // Quantized tangents are a little off unit length; anything further is not a direction.
                    tangentsValid = tangentsValid && std::abs(length - 1.0) <= 0.01
                        && IsValidMeshTangent(vertex.Normal, tangent);
                }
                artifact.Vertices.push_back(vertex);
            }
            if (!tangentsValid)
                for (size_t vertex = vertexOffset; vertex < artifact.Vertices.size(); ++vertex)
                    std::fill(std::begin(artifact.Vertices[vertex].Tangent), std::end(artifact.Vertices[vertex].Tangent), 0.0f);
            // cgltf_accessor_read_index returns 0 for a sparse or bufferView-less accessor and has no
            // way to report the error, which would import every index as vertex 0.
            if (primitive.indices && (primitive.indices->is_sparse || !primitive.indices->buffer_view))
            {
                outError = "glTF index accessor is sparse or has no bufferView";
                return false;
            }
            artifact.Indices.reserve(artifact.Indices.size() + sourceIndexCount);
            for (cgltf_size index = 0; index < sourceIndexCount; ++index)
            {
                const cgltf_size sourceIndex = primitive.indices ? cgltf_accessor_read_index(primitive.indices, index) : index;
                if (sourceIndex >= positionAccessor->count)
                {
                    outError = "glTF primitive index is outside the POSITION range";
                    return false;
                }
                artifact.Indices.push_back(vertexOffset + static_cast<u32>(sourceIndex));
            }

            MeshArtifactPrimitive artifactPrimitive;
            artifactPrimitive.SourceMeshIndex = sourceMeshIndex;
            artifactPrimitive.SourcePrimitiveIndex = sourcePrimitiveIndex;
            artifactPrimitive.VertexByteOffset = static_cast<u64>(vertexOffset) * sizeof(MeshArtifactVertex);
            artifactPrimitive.VertexByteSize = static_cast<u64>(positionAccessor->count) * sizeof(MeshArtifactVertex);
            artifactPrimitive.IndexByteOffset = static_cast<u64>(indexOffset) * sizeof(u32);
            artifactPrimitive.IndexByteSize = static_cast<u64>(sourceIndexCount) * sizeof(u32);
            artifact.Primitives.push_back(artifactPrimitive);

            ++importedMesh.TrianglePrimitiveCount;
            importedMesh.VertexCount += positionAccessor->count;
            importedMesh.TriangleCount += sourceIndexCount / 3;
            return true;
        }

        // Numbers the materials in the order the mesh first uses them and records each
        // primitive's slot. `sources` stays empty when the file assigns no material; otherwise a
        // null entry is the glTF default material.
        bool AssignMaterialSlots(const cgltf_data& document, MeshArtifact& artifact,
            std::vector<const cgltf_material*>& sources, std::string& error)
        {
            for (MeshArtifactPrimitive& primitive : artifact.Primitives)
            {
                const cgltf_material* source =
                    document.meshes[primitive.SourceMeshIndex].primitives[primitive.SourcePrimitiveIndex].material;
                const auto known = std::find(sources.begin(), sources.end(), source);
                primitive.MaterialSlot = static_cast<u32>(known - sources.begin());
                if (known != sources.end())
                    continue;
                if (sources.size() >= kMaxMeshMaterialSlots)
                {
                    error = "the model uses more than " + std::to_string(kMaxMeshMaterialSlots) + " materials";
                    return false;
                }
                sources.push_back(source);
            }
            if (sources.size() == 1 && !sources.front())
                sources.clear();
            return true;
        }

        // Image, role and which channels the importer rewrote: equal keys cook equal textures.
        using CookedTextures = std::map<std::tuple<const cgltf_image*, TextureRole, bool>, AssetHandle>;

        // Appends the material of the next slot to result.Materials.
        void ImportMaterial(const cgltf_material* source, bool several, const std::filesystem::path& sourcePath,
            AssetRegistry& registry, CookedTextures& cookedTextures, GltfImportResult& result)
        {
            const size_t slotIndex = result.Materials.size();
            MaterialAsset material;
            if (!source)
            {
                // The material glTF gives a primitive that names none.
                material.Name = "Default";
                material.BaseColor = { 1.0f, 1.0f, 1.0f };
                material.Metallic = 1.0f;
                material.Roughness = 1.0f;
                result.Materials.push_back(std::move(material));
                return;
            }
            material.Name = source->name && source->name[0] ? source->name
                : sourcePath.stem().string() + (slotIndex == 0 ? "" : " " + std::to_string(slotIndex + 1));
            material.TwoSided = source->double_sided != 0;
            ReadGltfAlpha(*source, material);
            const cgltf_pbr_metallic_roughness& pbr = source->pbr_metallic_roughness;
            material.BaseColor = { pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2] };
            material.Metallic = pbr.metallic_factor;
            material.Roughness = pbr.roughness_factor;
            material.EmissiveColor = { source->emissive_factor[0], source->emissive_factor[1], source->emissive_factor[2] };
            material.EmissiveStrength = source->has_emissive_strength ? source->emissive_strength.emissive_strength : 1.0f;
            if (source->normal_texture.texture)
                material.NormalScale = source->normal_texture.scale;
            if (source->occlusion_texture.texture)
                material.OcclusionStrength = source->occlusion_texture.scale;
            material.ClampValues();
            const std::string owner = several ? " of \"" + material.Name + "\"" : "";
            const std::string textureFolder = result.SourcePath + "/"
                + (slotIndex == 0 ? "" : "material-" + std::to_string(slotIndex) + "/");

            const auto readImage = [&](const cgltf_image& image, DecodedCommonImage& decoded, std::string& error)
            {
                const CommonImageLimits limits;
                std::vector<u8> bytes;
                if (image.buffer_view)
                {
                    const uint8_t* data = cgltf_buffer_view_data(image.buffer_view);
                    if (data)
                        bytes.assign(data, data + image.buffer_view->size);
                }
                // shortcut: images inside data: URIs are reported, not decoded; add base64 when a real model needs it.
                else if (image.uri && !std::string_view(image.uri).starts_with("data:"))
                {
                    std::string uri = image.uri;
                    uri.resize(cgltf_decode_uri(uri.data()));
                    std::string relativePath;
                    if (!ResolveGltfDependencyUri(sourcePath.filename().generic_string(), uri,
                        LocalPackageSnapshotLimits {}, relativePath, error))
                        return false;
                    const std::filesystem::path path = sourcePath.parent_path() / relativePath;
                    std::error_code sizeError;
                    const std::uintmax_t size = std::filesystem::file_size(path, sizeError);
                    if (!sizeError && size <= limits.MaximumSourceBytes)
                    {
                        bytes.resize(static_cast<size_t>(size));
                        std::ifstream file(path, std::ios::binary);
                        if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
                            bytes.clear();
                    }
                }
                if (bytes.empty())
                {
                    error = "image could not be read";
                    return false;
                }
                return DecodeCommonImage(bytes, limits, decoded, error);
            };
            const auto addTexture = [&](const cgltf_texture_view& view, MaterialTextureSlot slot, TextureRole role,
                TextureColorSpace colorSpace, const char* name, const std::function<void(u8*)>& editPixel)
            {
                if (!view.texture)
                    return;
                std::string error;
                DecodedCommonImage image;
                TextureArtifact artifact;
                const auto cooked = cookedTextures.find({ view.texture->image, role, static_cast<bool>(editPixel) });
                if (view.texcoord != 0 || view.has_transform)
                    error = "it uses a second UV set or a texture transform";
                else if (!view.texture->image)
                    error = "it has no PNG or JPEG image";
                else if (cooked != cookedTextures.end())
                    artifact.Asset = cooked->second;
                else if (readImage(*view.texture->image, image, error))
                {
                    for (size_t offset = 0; editPixel && offset < image.Rgba8.size(); offset += 4)
                        editPixel(image.Rgba8.data() + offset);
                    NormalizedTextureSource texture;
                    texture.SourcePath = textureFolder + name + ".rgba8";
                    texture.Role = role;
                    texture.ColorSpace = colorSpace;
                    texture.Width = image.Width;
                    texture.Height = image.Height;
                    texture.Mips.push_back(std::move(image.Rgba8));
                    texture.MipPolicy = TextureMipPolicy::CompleteMissing;
                    TextureImporter::CookNormalizedRgba8(texture, registry, TextureTargetProfile::RGBAFallback, artifact, error);
                    if (artifact.Asset != kInvalidAssetHandle)
                        cookedTextures[{ view.texture->image, role, static_cast<bool>(editPixel) }] = artifact.Asset;
                }
                if (artifact.Asset == kInvalidAssetHandle)
                {
                    result.MaterialNote += std::string(result.MaterialNote.empty() ? "" : "; ") + "the " + name
                        + " texture" + owner + " was not imported: " + error;
                    return;
                }
                material.GetTexture(slot) = artifact.Asset;
                if (const cgltf_sampler* sampler = view.texture->sampler)
                {
                    const bool clamp = sampler->wrap_s == cgltf_wrap_mode_clamp_to_edge
                        && sampler->wrap_t == cgltf_wrap_mode_clamp_to_edge;
                    material.GetSampler(slot) = sampler->mag_filter == cgltf_filter_type_nearest
                        ? (clamp ? MaterialTextureSampler::PointClamp : MaterialTextureSampler::PointWrap)
                        : (clamp ? MaterialTextureSampler::LinearClamp : MaterialTextureSampler::LinearWrap);
                }
            };
            addTexture(pbr.base_color_texture, MaterialTextureSlot::BaseColor, TextureRole::BaseColor,
                TextureColorSpace::Srgb, "base-color", {});
            addTexture(source->normal_texture, MaterialTextureSlot::Normal, TextureRole::Normal,
                TextureColorSpace::Linear, "normal", {});
            addTexture(source->emissive_texture, MaterialTextureSlot::Emissive, TextureRole::Emissive,
                TextureColorSpace::Srgb, "emissive", {});
            const cgltf_texture_view& metallicRoughness = pbr.metallic_roughness_texture;
            const cgltf_texture_view& occlusion = source->occlusion_texture;
            const bool packed = metallicRoughness.texture && occlusion.texture
                && metallicRoughness.texture->image == occlusion.texture->image;
            // The engine packs occlusion, roughness and metallic into one texture; a channel the
            // file does not supply is white.
            if (metallicRoughness.texture)
                addTexture(metallicRoughness, MaterialTextureSlot::Orm, TextureRole::Orm, TextureColorSpace::Linear,
                    "orm", packed ? std::function<void(u8*)> {} : [](u8* pixel) { pixel[0] = 255; });
            else
                addTexture(occlusion, MaterialTextureSlot::Orm, TextureRole::Orm, TextureColorSpace::Linear,
                    "orm", [](u8* pixel) { pixel[1] = pixel[2] = 255; });
            if (metallicRoughness.texture && occlusion.texture && !packed)
                result.MaterialNote += std::string(result.MaterialNote.empty() ? "" : "; ")
                    + "the separate occlusion texture" + owner + " was not imported";
            result.Materials.push_back(std::move(material));
        }
    }

    GltfImportResult GltfImporter::Import(const std::filesystem::path& sourcePath, AssetRegistry& registry,
        const AssetPathResolver& resolver)
    {
        GltfImportResult result;
        result.SourcePath = AssetRegistry::NormalizeSourcePath(sourcePath.generic_string());
        if (result.SourcePath.empty())
        {
            result.Error = "A non-empty glTF source path is required";
            return result;
        }

        if (!HasSupportedExtension(sourcePath))
        {
            result.Error = "Only .gltf and .glb sources are supported";
            return result;
        }

        const std::filesystem::path resolvedPath = resolver ? resolver(result.SourcePath)
            : AssetFileSystem::ResolvePath(result.SourcePath);
        std::error_code error;
        if (!std::filesystem::is_regular_file(resolvedPath, error) || error)
        {
            result.Error = "Could not find glTF source: " + result.SourcePath;
            return result;
        }

        const std::string resolvedPathString = resolvedPath.string();
        cgltf_options options {};
        cgltf_data* rawDocument = nullptr;
        cgltf_result parseResult = cgltf_parse_file(&options, resolvedPathString.c_str(), &rawDocument);
        if (parseResult != cgltf_result_success)
        {
            result.Error = "Could not parse glTF: " + GetResultName(parseResult);
            return result;
        }

        std::unique_ptr<cgltf_data, decltype(&cgltf_free)> document(rawDocument, &cgltf_free);
        for (cgltf_size bufferIndex = 0; bufferIndex < document->buffers_count; ++bufferIndex)
        {
            if (document->buffers[bufferIndex].uri)
                cgltf_decode_string(document->buffers[bufferIndex].uri);
        }

        std::string sourceError;
        if (!ValidateBufferSources(*document, resolvedPath, sourceError)
            || HasUnsupportedGeometryEncoding(*document, sourceError))
        {
            result.Error = sourceError;
            return result;
        }

        // cgltf resolves external buffers relative to the original glTF file, not its parent directory.
        parseResult = cgltf_load_buffers(&options, document.get(), resolvedPathString.c_str());
        if (parseResult != cgltf_result_success)
        {
            result.Error = "Could not load glTF buffers: " + GetResultName(parseResult);
            return result;
        }

        std::string boundsError;
        if (!ValidateGltfBufferBounds(*document, boundsError))
        {
            result.Error = "glTF validation failed: " + boundsError;
            return result;
        }

        parseResult = ValidateGltfStructure(*document);
        if (parseResult != cgltf_result_success)
        {
            result.Error = "glTF validation failed: " + GetResultName(parseResult);
            return result;
        }

        if (document->meshes_count == 0)
        {
            result.Error = "glTF source does not contain a mesh";
            return result;
        }

        const bool meshQuantizationUsed = HasExtension(document->extensions_used,
            document->extensions_used_count, "KHR_mesh_quantization");
        const bool meshQuantizationRequired = HasExtension(document->extensions_required,
            document->extensions_required_count, "KHR_mesh_quantization");
        const bool meshQuantizationDeclaredRequired = meshQuantizationUsed && meshQuantizationRequired;

        result.Meshes.reserve(document->meshes_count);
        MeshArtifact artifact;
        artifact.SourcePath = result.SourcePath;
        for (cgltf_size meshIndex = 0; meshIndex < document->meshes_count; ++meshIndex)
        {
            const cgltf_mesh& sourceMesh = document->meshes[meshIndex];
            GltfMeshImportInfo importedMesh;
            importedMesh.Name = GetMeshName(sourceMesh, meshIndex, resolvedPath);
            importedMesh.PrimitiveCount = sourceMesh.primitives_count;

            for (cgltf_size primitiveIndex = 0; primitiveIndex < sourceMesh.primitives_count; ++primitiveIndex)
            {
                const cgltf_primitive& primitive = sourceMesh.primitives[primitiveIndex];
                if (meshIndex > std::numeric_limits<u32>::max() || primitiveIndex > std::numeric_limits<u32>::max()
                    || !AppendPrimitive(primitive, static_cast<u32>(meshIndex), static_cast<u32>(primitiveIndex),
                        meshQuantizationDeclaredRequired, artifact, importedMesh, result.Error))
                    return result;
            }

            result.Meshes.push_back(std::move(importedMesh));
        }

        if (!EnsureMeshArtifactGeometricNormals(artifact, result.Error)
            || (!artifact.Vertices.empty() && !EnsureMeshArtifactTangents(artifact, result.Error)))
            return result;
        std::vector<const cgltf_material*> materialSources;
        if (!AssignMaterialSlots(*document, artifact, materialSources, result.Error))
            return result;

        const std::string assetName = result.Meshes.size() == 1
            ? result.Meshes.front().Name
            : resolvedPath.stem().string();
        const bool alreadyRegistered = registry.FindAssetByPath(AssetType::Mesh, result.SourcePath) != kInvalidAssetHandle;
        result.MeshAsset = registry.RegisterAsset(AssetType::Mesh, result.SourcePath, assetName);
        if (result.MeshAsset == kInvalidAssetHandle)
        {
            result.Error = "Could not register glTF mesh asset";
            return result;
        }

        artifact.Asset = result.MeshAsset;
        result.CookedPath = GetCookedMeshArtifactPath(result.MeshAsset);
        if (!StoreMeshArtifact(result.CookedPath, artifact, result.Error))
        {
            if (!alreadyRegistered)
                registry.RemoveAsset(result.MeshAsset);
            if (result.Error.empty())
                result.Error = "Could not write cooked glTF mesh artifact";
            return result;
        }

        CookedTextures cookedTextures;
        for (const cgltf_material* source : materialSources)
            ImportMaterial(source, materialSources.size() > 1, resolvedPath, registry, cookedTextures, result);
        if (const std::string blended = DescribeBlendDrawnOpaque(result.Materials); !blended.empty())
            result.MaterialNote += (result.MaterialNote.empty() ? "" : "; ") + blended;
        result.Succeeded = true;
        return result;
    }
}
