#pragma once

#include "Engine/Assets/AssetHandle.h"
#include "Engine/Core/Base.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
    class AssetRegistry;

    enum class TextureRole { BaseColor, Emissive, Normal, Orm, Mask };
    enum class TextureColorSpace { Srgb, Linear };
    enum class TextureTargetProfile { DesktopBC, Astc, RGBAFallback };
    enum class TextureCookedFormat { R8G8B8A8Unorm, R8G8B8A8Srgb, Bc5Unorm, Bc7Unorm, Bc7Srgb, Astc4x4Unorm, Astc4x4Srgb };
    enum class TextureMipPolicy { PreserveAuthored, CompleteMissing };

    const char* ToString(TextureRole value);
    const char* ToString(TextureColorSpace value);
    const char* ToString(TextureTargetProfile value);
    const char* ToString(TextureCookedFormat value);

    struct TextureArtifactMip
    {
        u32 Width = 0;
        u32 Height = 0;
        u64 ByteOffset = 0;
        u64 ByteSize = 0;
    };

    struct TextureArtifact
    {
        AssetHandle Asset = kInvalidAssetHandle;
        std::string SourcePath;
        TextureRole Role = TextureRole::BaseColor;
        TextureColorSpace ColorSpace = TextureColorSpace::Srgb;
        TextureTargetProfile TargetProfile = TextureTargetProfile::RGBAFallback;
        TextureCookedFormat CookedFormat = TextureCookedFormat::R8G8B8A8Srgb;
        bool HasAlpha = false;
        std::vector<TextureArtifactMip> Mips;
        std::vector<u8> Payload;
    };

    struct TextureArtifactVariantSet
    {
        TextureArtifact Preferred;
        std::optional<TextureArtifact> RgbaFallback;
    };

    // This is the decoder-to-importer boundary, not a source-image decoder.
    struct NormalizedTextureSource
    {
        std::string SourcePath;
        TextureRole Role = TextureRole::BaseColor;
        TextureColorSpace ColorSpace = TextureColorSpace::Srgb;
        u32 Width = 0;
        u32 Height = 0;
        std::vector<std::vector<u8>> Mips;
        TextureMipPolicy MipPolicy = TextureMipPolicy::PreserveAuthored;
    };

    // A KTX2/Basis input is copied by the caller into engine-owned memory before
    // import. It intentionally exposes no libktx or Basis implementation type.
    struct Ktx2BasisTextureSource
    {
        std::string SourcePath;
        TextureRole Role = TextureRole::BaseColor;
        TextureColorSpace ColorSpace = TextureColorSpace::Srgb;
        std::vector<u8> Bytes;
        TextureMipPolicy MipPolicy = TextureMipPolicy::PreserveAuthored;
    };

    // Immutable renderer-consumable view of the texture asset catalog. It retains
    // an immutable registry snapshot so render work never reads mutable Editor state.
    class TextureArtifactResolver
    {
    public:
        explicit TextureArtifactResolver(const AssetRegistry& registry);
        explicit TextureArtifactResolver(std::shared_ptr<const AssetRegistry> registry);

        bool Resolve(AssetHandle asset, TextureArtifact& outArtifact, std::string& outError) const;
        bool Resolve(AssetHandle asset, TextureTargetProfile target,
            TextureArtifact& outArtifact, std::string& outError) const;
        bool ResolveVariantSet(AssetHandle asset, TextureTargetProfile preferredTarget,
            TextureArtifactVariantSet& outVariants, std::string& outError) const;

    private:
        std::shared_ptr<const AssetRegistry> m_Registry;
    };

    std::filesystem::path GetCookedTextureArtifactPath(AssetHandle asset);
    std::filesystem::path GetCookedTextureArtifactPath(AssetHandle asset, TextureTargetProfile target);
    // A nonempty cooked root selects one immutable generation of a project. Empty
    // is the Editor's shared folder, for generated content and earlier versions' imports.
    std::filesystem::path GetCookedTextureArtifactPath(AssetHandle asset,
        std::string_view cookedRoot, const std::filesystem::path& cookedArtifactBase);
    std::filesystem::path GetCookedTextureArtifactPath(AssetHandle asset,
        TextureTargetProfile target, std::string_view cookedRoot,
        const std::filesystem::path& cookedArtifactBase);
    bool ValidateTextureArtifact(const TextureArtifact& artifact, std::string& outError);
    bool StoreTextureArtifact(const std::filesystem::path& path, const TextureArtifact& artifact, std::string& outError);
    bool LoadTextureArtifact(const std::filesystem::path& path, TextureArtifact& outArtifact, std::string& outError);
    bool ResolveTextureArtifact(const AssetRegistry& registry, AssetHandle asset, TextureArtifact& outArtifact, std::string& outError);
    bool ResolveTextureArtifact(const AssetRegistry& registry, AssetHandle asset, TextureTargetProfile target,
        TextureArtifact& outArtifact, std::string& outError);
    bool ResolveTextureArtifactVariantSet(const AssetRegistry& registry, AssetHandle asset,
        TextureTargetProfile preferredTarget, TextureArtifactVariantSet& outVariants, std::string& outError);

    // The default Editor scene uses one deterministic, full-mip sRGB surface
    // through the normal registry/artifact path. It is not a renderer fallback.
    std::string_view GetDefaultSceneTextureSourcePath();
    // Tileable light concrete with a thin joint along the tile border; new scenes tint it per material.
    std::string_view GetDefaultSurfaceTextureSourcePath();
    bool EnsureDefaultSurfaceTextureArtifact(
        AssetRegistry& registry, AssetHandle& outAsset, std::string& outError);
    bool EnsureDefaultSceneTextureArtifact(
        AssetRegistry& registry, AssetHandle& outAsset, std::string& outError);

    class TextureImporter
    {
    public:
        static bool ApplyNormalizedRgba8MipPolicy(const NormalizedTextureSource& source,
            NormalizedTextureSource& outSource, u32& outGeneratedMipCount, std::string& outError);
        // Pure artifact construction: applies the mip policy and lays out the
        // RGBA fallback payload without touching a registry or the filesystem.
        // `artifactSourcePath` is stored verbatim, the caller assigns
        // `outArtifact.Asset`, and `outArtifact` is untouched on failure.
        static bool BuildNormalizedRgba8Artifact(const NormalizedTextureSource& source,
            std::string_view artifactSourcePath, TextureTargetProfile target, bool hasAlpha,
            TextureArtifact& outArtifact, std::string& outError);
        static bool CookNormalizedRgba8(const NormalizedTextureSource& source, AssetRegistry& registry,
            TextureTargetProfile target, TextureArtifact& outArtifact, std::string& outError);
        static bool CookKtx2Basis(const Ktx2BasisTextureSource& source, AssetRegistry& registry,
            TextureTargetProfile target, TextureArtifact& outArtifact, std::string& outError);
    };
}
