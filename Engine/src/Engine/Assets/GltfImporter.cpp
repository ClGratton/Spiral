#include "Engine/Assets/GltfImporter.h"

#include "Engine/Assets/AssetFileSystem.h"
#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/FabGltfCook.h"
#include "Engine/Core/AtomicFile.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <map>
#include <system_error>
#include <utility>

namespace Engine
{
    namespace
    {
        // Written beside the cooked mesh by this converter. A cooked mesh without it came from the
        // earlier importer, which ignored node transforms and mirrored the model.
        std::filesystem::path ConverterMark(std::filesystem::path cookedMesh)
        {
            return cookedMesh.concat(".converted");
        }

        std::filesystem::path CookedMeshPath(const AssetRegistry& registry, const AssetMetadata& mesh)
        {
            return GetCookedMeshArtifactPath(mesh.Handle, mesh.CookedRoot, registry.GetCookedArtifactBasePath());
        }

        bool IsGltf(const std::filesystem::path& file)
        {
            std::string extension = file.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            return extension == ".gltf" || extension == ".glb";
        }

        void NameImport(AssetRegistry& registry, const std::vector<AssetHandle>& assets, const std::string& cookedRoot)
        {
            for (const AssetHandle asset : assets)
                registry.GetAsset(asset)->CookedRoot = cookedRoot;
        }

        // Registers the converted model under result.SourcePath and stores its files. The registry
        // changes only when all of it worked.
        bool StoreModel(FabGltfPreparedPackage& package, const std::string& name, AssetRegistry& registry,
            const LocalImportHook& hook, GltfImportResult& result)
        {
            const auto fail = [&result](std::string message)
            {
                result.Error = std::move(message);
                result.MeshAsset = kInvalidAssetHandle;
                return false;
            };
            AssetRegistry candidate = registry;
            result.MeshAsset = candidate.RegisterAsset(AssetType::Mesh, result.SourcePath, name);
            if (result.MeshAsset == kInvalidAssetHandle)
                return fail("The project cannot hold a model at " + result.SourcePath);
            std::vector<AssetHandle> stored { result.MeshAsset };

            // Textures first, so the materials can name the project's handles instead of placeholders.
            std::map<AssetHandle, AssetHandle> textureHandles;
            const size_t firstTexture = 1 + package.Materials.size();
            for (size_t index = 0; index < package.Textures.size(); ++index)
            {
                TextureArtifact& texture = package.Textures[index];
                const FabGltfPreparedAsset& asset = package.Assets[firstTexture + index];
                texture.SourcePath = AssetRegistry::NormalizeSourcePath(result.SourcePath + "/" + asset.LogicalPath + ".rgba8");
                texture.Asset = candidate.RegisterAsset(AssetType::Texture, texture.SourcePath, asset.Name);
                if (texture.Asset == kInvalidAssetHandle)
                    return fail("The project cannot hold the textures of " + result.SourcePath);
                textureHandles[asset.Handle] = texture.Asset;
                stored.push_back(texture.Asset);
            }
            for (MaterialAsset& material : package.Materials)
                for (size_t slot = 0; slot <= static_cast<size_t>(MaterialTextureSlot::CallistoControl); ++slot)
                    if (AssetHandle& handle = material.GetTexture(static_cast<MaterialTextureSlot>(slot)); handle != kInvalidAssetHandle)
                        handle = textureHandles[handle];
            package.Mesh.Asset = result.MeshAsset;
            package.Mesh.SourcePath = candidate.GetAsset(result.MeshAsset)->SourcePath;

            std::string cookedRoot;
            const bool written = PublishLocalImport(candidate.GetCookedArtifactBasePath(),
                [&package](const std::filesystem::path& folder, const LocalImportStep& step, std::string& error)
                {
                    const std::string root = folder.filename().string();
                    for (const TextureArtifact& texture : package.Textures)
                        if (!step("texture") || !StoreTextureArtifact(GetCookedTextureArtifactPath(texture.Asset,
                                texture.TargetProfile, root, folder.parent_path()), texture, error))
                            return false;
                    const std::filesystem::path mesh = GetCookedMeshArtifactPath(package.Mesh.Asset, root, folder.parent_path());
                    return step("model") && StoreMeshArtifact(mesh, package.Mesh, error)
                        && step("mark") && WriteFileAtomically(ConverterMark(mesh), "gltf\n", error);
                }, hook, cookedRoot, result.Error);
            if (!written)
                return fail("The model could not be written (" + result.Error + "); check the free disk space");
            NameImport(candidate, stored, cookedRoot);
            result.CookedPath = CookedMeshPath(candidate, *candidate.GetAsset(result.MeshAsset));
            registry = std::move(candidate);
            return true;
        }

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
        const AssetPathResolver& resolver, const LocalImportHook& hook)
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

        if (!IsGltf(filePath))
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
            const AssetMetadata* mesh = registry.GetAsset(registry.FindAssetByPath(AssetType::Mesh, key));
            std::error_code ignored;
            return mesh && std::filesystem::exists(CookedMeshPath(registry, *mesh), ignored)
                && !std::filesystem::exists(ConverterMark(CookedMeshPath(registry, *mesh)), ignored);
        };
        if (beside || isEarlier(fileKey))
            result.SourcePath = fileKey + "/2";

        MeshArtifact previous;
        std::string ignored;
        const double previousSide = ResolveMeshArtifact(registry,
            registry.FindAssetByPath(AssetType::Mesh, result.SourcePath), previous, ignored) ? LongestSide(previous) : 0.0;
        std::string name = package.Assets.front().Name;
        if (result.SourcePath != fileKey)
            name += " (reimport)";
        if (!StoreModel(package, name, registry, hook, result))
            return result;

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

    bool GltfImporter::AdoptSharedImports(AssetRegistry& registry, const AssetPathResolver& resolver,
        std::vector<std::string>& outNotes)
    {
        const std::filesystem::path base = registry.GetCookedArtifactBasePath();
        std::vector<AssetMetadata> models;
        std::vector<AssetMetadata> textures;
        for (const AssetMetadata& asset : registry.GetAssets())
        {
            // The Editor makes its generated content anew whenever a project opens.
            if (asset.SourcePolicy != AssetSourcePolicy::PhysicalFile || asset.SourcePath.starts_with("Engine/Generated/"))
                continue;
            if (asset.Type == AssetType::Mesh)
                models.push_back(asset);
            else if (asset.Type == AssetType::Texture && asset.CookedRoot.empty())
                textures.push_back(asset);
        }
        // The longest first: "<file>/2" takes its own textures before "<file>" does.
        std::stable_sort(models.begin(), models.end(), [](const AssetMetadata& left, const AssetMetadata& right)
        {
            return left.SourcePath.size() > right.SourcePath.size();
        });

        const auto copy = [&](const AssetMetadata* model, const std::vector<AssetMetadata>& worn, const std::string& what)
        {
            const std::string root = "x"; // stands for the folder, whose name is not known yet
            std::vector<std::pair<std::filesystem::path, std::filesystem::path>> files;
            std::vector<AssetHandle> stored;
            std::error_code error;
            const auto add = [&](const std::filesystem::path& from, const std::filesystem::path& to)
            {
                if (!std::filesystem::is_regular_file(from, error))
                    return false;
                files.emplace_back(from, to.lexically_relative(base / root));
                return true;
            };
            if (model)
            {
                const std::filesystem::path to = GetCookedMeshArtifactPath(model->Handle, root, base);
                add(GetCookedMeshArtifactPath(model->Handle), to);
                add(ConverterMark(GetCookedMeshArtifactPath(model->Handle)), ConverterMark(to));
                stored.push_back(model->Handle);
            }
            for (const AssetMetadata& texture : worn)
            {
                bool found = false;
                for (const TextureTargetProfile target : { TextureTargetProfile::RGBAFallback,
                         TextureTargetProfile::DesktopBC, TextureTargetProfile::Astc })
                    found |= add(GetCookedTextureArtifactPath(texture.Handle, target),
                        GetCookedTextureArtifactPath(texture.Handle, target, root, base));
                // The oldest files carry their format only inside.
                TextureArtifact unnamed;
                std::string ignored;
                if (!found && LoadTextureArtifact(GetCookedTextureArtifactPath(texture.Handle), unnamed, ignored))
                    found = add(GetCookedTextureArtifactPath(texture.Handle),
                        GetCookedTextureArtifactPath(texture.Handle, unnamed.TargetProfile, root, base));
                if (found)
                    stored.push_back(texture.Handle);
            }
            if (files.empty())
                return false;

            std::string cookedRoot;
            std::string problem;
            if (!PublishLocalImport(base,
                    [&files](const std::filesystem::path& folder, const LocalImportStep&, std::string& failure)
                    {
                        for (const auto& [from, to] : files)
                        {
                            std::error_code copyError;
                            std::filesystem::create_directories((folder / to).parent_path(), copyError);
                            if (!std::filesystem::copy_file(from, folder / to, copyError))
                            {
                                failure = copyError.message();
                                return false;
                            }
                            // A read-only original must not make a copy that cannot be flushed or removed.
                            std::filesystem::permissions(folder / to, std::filesystem::perms::owner_write,
                                std::filesystem::perm_options::add, copyError);
                        }
                        return true;
                    }, {}, cookedRoot, problem))
            {
                outNotes.push_back("The files of " + what + " could not be copied into the project, which goes on using "
                    "the ones in the Editor's folder (" + problem + ")");
                return false;
            }
            NameImport(registry, stored, cookedRoot);
            return true;
        };

        bool changed = false;
        for (const AssetMetadata& model : models)
        {
            std::error_code error;
            const std::string label = "the model \"" + model.Name + "\"";
            if (!model.CookedRoot.empty() && std::filesystem::exists(CookedMeshPath(registry, model), error))
                continue;
            MeshArtifact mesh;
            std::string ignored;
            if (model.CookedRoot.empty() && LoadMeshArtifact(GetCookedMeshArtifactPath(model.Handle), mesh, ignored)
                && mesh.Asset == model.Handle)
            {
                const auto worn = std::stable_partition(textures.begin(), textures.end(), [&model](const AssetMetadata& texture)
                {
                    return !texture.SourcePath.starts_with(model.SourcePath + "/");
                });
                changed |= copy(&model, { worn, textures.end() }, label);
                textures.erase(worn, textures.end());
                continue;
            }

            // "<file>.gltf/2" is a second import of a file.
            const std::filesystem::path key(model.SourcePath);
            const std::string source = (IsGltf(key) ? key : key.parent_path()).generic_string();
            if (!IsGltf(source))
                continue;
            const std::filesystem::path file = resolver ? resolver(source) : AssetFileSystem::ResolvePath(source);
            GltfImportResult result;
            result.SourcePath = model.SourcePath;
            FabGltfPreparedPackage package;
            if (!std::filesystem::is_regular_file(file, error))
                outNotes.push_back("The files of " + label + " are missing, and so is " + source + " to import it again");
            else if (!ConvertLocalGltf(file, {}, package, result.Error) || !StoreModel(package, model.Name, registry, {}, result))
                outNotes.push_back("The files of " + label + " are missing and it could not be imported again: " + result.Error);
            else
            {
                outNotes.push_back("The files of " + label + " were missing; it was imported again from " + source);
                changed = true;
            }
        }
        std::erase_if(textures, [&registry](const AssetMetadata& texture)
        {
            return !registry.GetAsset(texture.Handle)->CookedRoot.empty();
        });
        if (!textures.empty())
            changed |= copy(nullptr, textures, "some textures");
        return changed;
    }
}
