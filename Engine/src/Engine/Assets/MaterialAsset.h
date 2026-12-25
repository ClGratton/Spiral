#pragma once

#include "Engine/Assets/AssetHandle.h"
#include "Engine/Math/Math.h"

#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
    enum class MaterialShadingModel
    {
        Standard,
        Unlit
    };

    enum class MaterialAlphaMode
    {
        Opaque,
        Mask,
        Blend
    };

    enum class MaterialTextureSlot
    {
        BaseColor,
        Normal,
        Orm,
        Emissive,
        Opacity,
        CallistoControl
    };

    // Asset-level sampling intent. The Renderer maps this to the selected RHI;
    // anisotropy and broader LOD policy remain Phase 4 concerns.
    enum class MaterialTextureSampler
    {
        LinearWrap,
        LinearClamp,
        PointWrap,
        PointClamp
    };

    const char* ToString(MaterialShadingModel model);
    const char* ToString(MaterialAlphaMode mode);
    const char* ToString(MaterialTextureSlot slot);
    const char* ToString(MaterialTextureSampler sampler);
    bool TryParseMaterialTextureSampler(
        std::string_view value, MaterialTextureSampler& outSampler);
    MaterialShadingModel ParseMaterialShadingModel(std::string_view value);
    MaterialAlphaMode ParseMaterialAlphaMode(std::string_view value);

    struct MaterialAsset;

    struct MaterialSurface
    {
        Math::Vec3 BaseColor = { 1.0f, 1.0f, 1.0f };
        float Metallic = 0.0f;
        float Roughness = 0.5f;

        bool operator==(const MaterialSurface& other) const
        {
            return BaseColor.X == other.BaseColor.X
                && BaseColor.Y == other.BaseColor.Y
                && BaseColor.Z == other.BaseColor.Z
                && Metallic == other.Metallic
                && Roughness == other.Roughness;
        }
    };

    bool IsValidMaterialSurface(const MaterialSurface& surface);
    MaterialSurface GetMaterialSurface(const MaterialAsset& material);
    bool TrySetMaterialSurface(MaterialAsset& material, const MaterialSurface& surface);

    struct MaterialTextureSet
    {
        AssetHandle BaseColor = kInvalidAssetHandle;
        AssetHandle Normal = kInvalidAssetHandle;
        AssetHandle Orm = kInvalidAssetHandle;
        AssetHandle Emissive = kInvalidAssetHandle;
        AssetHandle Opacity = kInvalidAssetHandle;
        AssetHandle CallistoControl = kInvalidAssetHandle;
    };

    struct MaterialTextureSamplerSet
    {
        MaterialTextureSampler BaseColor = MaterialTextureSampler::LinearWrap;
        MaterialTextureSampler Normal = MaterialTextureSampler::LinearWrap;
        MaterialTextureSampler Orm = MaterialTextureSampler::LinearWrap;
        MaterialTextureSampler Emissive = MaterialTextureSampler::LinearWrap;
        MaterialTextureSampler Opacity = MaterialTextureSampler::LinearWrap;
        MaterialTextureSampler CallistoControl = MaterialTextureSampler::LinearWrap;
    };

    struct MaterialAsset
    {
        std::string Name = "Material";
        MaterialShadingModel ShadingModel = MaterialShadingModel::Standard;
        MaterialAlphaMode AlphaMode = MaterialAlphaMode::Opaque;
        bool TwoSided = false;

        Math::Vec3 BaseColor = { 1.0f, 1.0f, 1.0f };
        float Metallic = 0.0f;
        float Roughness = 0.5f;
        float NormalScale = 1.0f;
        float OcclusionStrength = 1.0f;
        Math::Vec3 EmissiveColor = { 0.0f, 0.0f, 0.0f };
        float EmissiveStrength = 0.0f;
        float AlphaCutoff = 0.5f;
        // Blend only: how much of the surface is there at all, as glTF's alpha. Reflections fade with it.
        float Opacity = 1.0f;
        // Share of the light that enters a non-metal and passes through, as KHR_materials_transmission.
        // Reflections keep their full strength. Any alpha mode; unlit materials ignore it.
        float Transmission = 0.0f;

        float DiffuseFresnelIntensity = 1.0f;
        float RetroreflectionIntensity = 1.0f;
        float DiffuseFresnelFalloff = 0.75f;
        float RetroreflectionFalloff = 0.75f;
        float SmoothTerminator = 0.0f;

        MaterialTextureSet Textures;
        MaterialTextureSamplerSet Samplers;

        AssetHandle& GetTexture(MaterialTextureSlot slot);
        const AssetHandle& GetTexture(MaterialTextureSlot slot) const;
        MaterialTextureSampler& GetSampler(MaterialTextureSlot slot);
        const MaterialTextureSampler& GetSampler(MaterialTextureSlot slot) const;
        void ClampValues();

        bool SaveToFile(const std::filesystem::path& path) const;
        static bool LoadFromFile(const std::filesystem::path& path, MaterialAsset& outMaterial);
        // The file format without the file.
        bool WriteText(std::string& outText) const;
        static bool ReadText(std::istream& input, MaterialAsset& outMaterial);
    };

    // Shared authoring/publication gate. This rejects invalid enum values and
    // every non-finite or out-of-domain numeric field without changing the asset.
    bool IsValidMaterialAssetValues(const MaterialAsset& material);

    // What is behind the surface shows through, so it is drawn after everything opaque and casts no shadow.
    bool IsTransparentMaterial(const MaterialAsset& material);

    class MaterialLibrary
    {
    public:
        bool Set(AssetHandle handle, MaterialAsset material);
        MaterialAsset* Get(AssetHandle handle);
        const MaterialAsset* Get(AssetHandle handle) const;
        bool Save(AssetHandle handle, const std::filesystem::path& path) const;
        bool Load(AssetHandle handle, const std::filesystem::path& path);

    private:
        struct Entry
        {
            AssetHandle Handle = kInvalidAssetHandle;
            MaterialAsset Material;
        };

        std::vector<Entry> m_Entries;
    };
}
