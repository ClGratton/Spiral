#include "Engine/Assets/GltfImporter.h"

#include "Engine/Assets/AssetFileSystem.h"
#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/FabGltfCook.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <system_error>
#include <utility>

namespace Engine
{
    namespace
    {
        // Written beside the cooked mesh by this converter. A cooked mesh without it came from the
        // earlier importer, which ignored node transforms and mirrored the model.
        std::filesystem::path ConverterMark(AssetHandle mesh)
        {
            return GetCookedMeshArtifactPath(mesh).concat(".converted");
        }

        // Puts every file this import wrote back the way it was unless the import finishes.
        class FileRollback
        {
        public:
            ~FileRollback()
            {
                std::error_code error;
                for (const auto& [path, previous] : m_Files)
                    if (!previous)
                        std::filesystem::remove(path, error);
                    else
                        std::ofstream(path, std::ios::binary | std::ios::trunc) << *previous;
            }
            void Keep(const std::filesystem::path& path)
            {
                std::optional<std::string> previous;
                if (std::ifstream file { path, std::ios::binary })
                    previous.emplace(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
                m_Files.emplace_back(path, std::move(previous));
            }
            void Commit() { m_Files.clear(); }

        private:
            std::vector<std::pair<std::filesystem::path, std::optional<std::string>>> m_Files;
        };

        // The longest side of the model, for the sentence that says a reimport changed its size.
        double LongestSide(const MeshArtifact& mesh)
        {
            double longest = 0.0;
            for (size_t axis = 0; axis < 3 && !mesh.Vertices.empty(); ++axis)
            {
                const auto [low, high] = std::minmax_element(mesh.Vertices.begin(), mesh.Vertices.end(),
                    [axis](const MeshArtifactVertex& a, const MeshArtifactVertex& b) { return a.Position[axis] < b.Position[axis]; });
                longest = std::max(longest, static_cast<double>(high->Position[axis]) - low->Position[axis]);
            }
            return longest;
        }
    }

    GltfImportResult GltfImporter::Import(const std::filesystem::path& sourcePath, AssetRegistry& registry,
        const AssetPathResolver& resolver)
    {
        GltfImportResult result;
        // "<file>/2", the corrected model beside an earlier one, can be asked for by its own name.
        const bool beside = sourcePath.filename() == "2" && sourcePath.parent_path().has_extension();
        const std::filesystem::path filePath = beside ? sourcePath.parent_path() : sourcePath;
        result.SourcePath = AssetRegistry::NormalizeSourcePath(filePath.generic_string());
        if (result.SourcePath.empty())
        {
            result.Error = "Choose a .gltf or .glb file";
            return result;
        }

        std::string extension = filePath.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
        if (extension != ".gltf" && extension != ".glb")
        {
            result.Error = "Only .gltf and .glb files can be imported; export the model as glTF";
            return result;
        }

        const std::filesystem::path resolvedPath = resolver ? resolver(result.SourcePath)
            : AssetFileSystem::ResolvePath(result.SourcePath);
        std::error_code error;
        if (!std::filesystem::is_regular_file(resolvedPath, error) || error)
        {
            result.Error = "There is no file at " + result.SourcePath + "; choose it with Browse";
            return result;
        }

        FabGltfPreparedPackage package;
        if (!ConvertLocalGltf(resolvedPath, {}, package, result.Error))
            return result;

        // A model from the earlier importer keeps its handle, files and materials, so nothing
        // already placed changes; this import goes beside it.
        const std::string fileKey = result.SourcePath;
        const auto isEarlier = [&registry](const std::string& key)
        {
            const AssetHandle mesh = registry.FindAssetByPath(AssetType::Mesh, key);
            std::error_code ignored;
            return mesh != kInvalidAssetHandle && std::filesystem::exists(GetCookedMeshArtifactPath(mesh), ignored)
                && !std::filesystem::exists(ConverterMark(mesh), ignored);
        };
        if (beside || isEarlier(fileKey))
            result.SourcePath = fileKey + "/2";

        const AssetRegistry before = registry;
        FileRollback files;
        const auto fail = [&](std::string message)
        {
            registry = before;
            result.Error = std::move(message);
            result.MeshAsset = kInvalidAssetHandle;
            result.Materials.clear();
            return result;
        };

        const bool alreadyImported = registry.FindAssetByPath(AssetType::Mesh, result.SourcePath) != kInvalidAssetHandle;
        std::string name = package.Assets.front().Name;
        if (result.SourcePath != fileKey)
            name += " (reimport)";
        result.MeshAsset = registry.RegisterAsset(AssetType::Mesh, result.SourcePath, name);
        if (result.MeshAsset == kInvalidAssetHandle)
            return fail("The project cannot hold a model at " + result.SourcePath);
        result.CookedPath = GetCookedMeshArtifactPath(result.MeshAsset);

        MeshArtifact previous;
        std::string ignored;
        const double previousSide = alreadyImported && LoadMeshArtifact(result.CookedPath, previous, ignored)
            ? LongestSide(previous) : 0.0;

        // Textures first, so the materials can name the project's handles instead of placeholders.
        std::map<AssetHandle, AssetHandle> textureHandles;
        const size_t firstTexture = 1 + package.Materials.size();
        for (size_t index = 0; index < package.Textures.size(); ++index)
        {
            TextureArtifact& texture = package.Textures[index];
            const FabGltfPreparedAsset& asset = package.Assets[firstTexture + index];
            texture.SourcePath = AssetRegistry::NormalizeSourcePath(result.SourcePath + "/" + asset.LogicalPath + ".rgba8");
            texture.Asset = registry.RegisterAsset(AssetType::Texture, texture.SourcePath, asset.Name);
            if (texture.Asset == kInvalidAssetHandle)
                return fail("The project cannot hold the textures of " + result.SourcePath);
            textureHandles[asset.Handle] = texture.Asset;
            const std::filesystem::path path = GetCookedTextureArtifactPath(texture.Asset, texture.TargetProfile);
            files.Keep(path);
            if (!StoreTextureArtifact(path, texture, result.Error))
                return fail("A texture could not be written (" + result.Error + "); check the free disk space");
        }
        for (MaterialAsset& material : package.Materials)
            for (size_t slot = 0; slot <= static_cast<size_t>(MaterialTextureSlot::CallistoControl); ++slot)
                if (AssetHandle& handle = material.GetTexture(static_cast<MaterialTextureSlot>(slot)); handle != kInvalidAssetHandle)
                    handle = textureHandles[handle];

        package.Mesh.Asset = result.MeshAsset;
        package.Mesh.SourcePath = registry.GetAsset(result.MeshAsset)->SourcePath;
        files.Keep(result.CookedPath);
        files.Keep(ConverterMark(result.MeshAsset));
        if (!StoreMeshArtifact(result.CookedPath, package.Mesh, result.Error)
            || !(std::ofstream(ConverterMark(result.MeshAsset)) << "gltf\n"))
            return fail("The model could not be written (" + result.Error + "); check the free disk space");
        files.Commit();

        const auto note = [&result](const std::string& line)
        {
            result.Note += (result.Note.empty() ? "" : "; ") + line;
        };
        if (result.SourcePath != fileKey)
            note("this file was imported by an earlier version, which could get size and orientation wrong. "
                 "That model is unchanged, also where it is placed; the corrected one was added as \""
                 + registry.GetAsset(result.MeshAsset)->Name + "\": place it and delete the old object");
        const double side = LongestSide(package.Mesh);
        if (previousSide > 0.0 && std::abs(side - previousSide) > previousSide * 1e-4)
            note("the model changed size, from " + std::to_string(previousSide) + " m to " + std::to_string(side)
                + " m on its longest side, also where it is placed");
        for (const std::string& line : package.Notices)
            note(line);

        result.PartCount = package.PrimitiveInstanceCount;
        result.VertexCount = package.VertexCount;
        result.TriangleCount = package.TriangleCount;
        // With no material of its own the model takes the project's default one.
        if (package.NamesMaterials)
            result.Materials = std::move(package.Materials);
        result.Succeeded = true;
        return result;
    }
}
