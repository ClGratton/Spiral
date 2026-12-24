#pragma once

#include "Engine/Assets/FabArchive.h"
#include "Engine/Assets/NativeFile.h"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace Engine
{
    // Owner-only staging for hostile package bytes (Linux and Windows; every other
    // platform fails closed with an explicit unsupported error and creates nothing).
    //
    // A FabStagingDirectory is an owner-only directory (mode 0700, or a protected
    // current-user access list on Windows) this object created relative to its
    // parent handle without following links. It retains the parent and directory
    // handles plus the volume/file identity, and Remove (and the destructor)
    // delete only the exact tree it created: when the name no longer resolves to
    // the same object, the replacement is left alone.
    bool IsFabStagingSupported();

    // Creates every missing component of `root` owner-only and requires the final
    // directory to be a real directory owned by the current user with no access for
    // other users (Windows tolerates SYSTEM and Administrators, as Linux does root).
    // An existing looser directory is refused, never tightened.
    bool PrepareFabStagingRoot(const std::filesystem::path& root, std::string& error);

    struct FabStagedCopy
    {
        u64 Bytes = 0;
        std::string Sha256;
    };

    class FabStagingDirectory
    {
    public:
        FabStagingDirectory() = default;
        ~FabStagingDirectory();

        FabStagingDirectory(const FabStagingDirectory&) = delete;
        FabStagingDirectory& operator=(const FabStagingDirectory&) = delete;
        FabStagingDirectory(FabStagingDirectory&& other) noexcept;
        FabStagingDirectory& operator=(FabStagingDirectory&& other) noexcept;

        // `root` must satisfy PrepareFabStagingRoot. The new directory is named
        // "<prefix>-<random>" and is guaranteed not to have existed.
        static bool Create(const std::filesystem::path& root, std::string_view prefix,
            FabStagingDirectory& out, std::string& error);

        bool IsValid() const { return !m_Path.empty(); }
        // Diagnostic/convenience path only; the retained handles are the authority.
        const std::filesystem::path& GetPath() const { return m_Path; }

        // Creates an owner-only child with exactly this single-segment name; an
        // existing entry is an error.
        bool CreateChild(std::string_view name, FabStagingDirectory& out, std::string& error) const;

        // Removes one direct child (file or directory tree) this directory owns.
        // A missing child is success. Entries are removed relative to the retained
        // handle without following links.
        bool RemoveChild(std::string_view name, std::string& error) const;

        // Removes exactly the tree created by this object and invalidates it. A
        // replaced or already-removed directory is left alone and is not an error.
        bool Remove(std::string& error);

    private:
        friend class FabZipStagingSink;
        friend bool CopyRegularFileIntoStaging(const std::filesystem::path&, const FabStagingDirectory&,
            std::string_view, u64, const std::function<bool()>&, FabStagedCopy&, std::string&);
        static bool CreateIn(const NativeFile& parent, const std::filesystem::path& parentPath,
            const std::string& name, FabStagingDirectory& out, bool& nameTaken, std::string& error);
        void Reset() noexcept;

        std::filesystem::path m_Path;
        std::string m_Name;
        NativeFile m_Parent;
        NativeFile m_Directory;
        NativeFileIdentity m_Identity;
    };

    // Copies one regular file into `destination` as the single-segment `name`
    // (created exclusively, owner-only): the source is opened without following a link, must be
    // a regular file no larger than `maximumBytes`, is read once through that
    // descriptor, and must not change size while it is copied. The SHA-256 is of
    // the exact copied bytes, so every later read of the staged copy is of
    // verified content and not of a re-openable user path. The partial copy is
    // removed on failure or cancellation (cancel returns false with error
    // "cancelled").
    bool CopyRegularFileIntoStaging(const std::filesystem::path& source, const FabStagingDirectory& destination,
        std::string_view name, u64 maximumBytes, const std::function<bool()>& isCancelled,
        FabStagedCopy& out, std::string& error);

    // Receives the validated canonical members of ExtractFabZip and writes them
    // beneath `destination` exclusively and owner-only, creating owner-only
    // parent directories relative to retained handles. Regular files only,
    // no overwrite, exact declared size (more or fewer bytes fail), flushed before
    // a member is committed, and the partial member is removed by exact
    // identity on AbortFile. Members committed earlier are discarded by
    // removing the destination. `isCancelled` is polled at every member and
    // every write.
    class FabZipStagingSink final : public FabArchiveSink
    {
    public:
        explicit FabZipStagingSink(const FabStagingDirectory& destination, std::function<bool()> isCancelled = {});
        ~FabZipStagingSink() override;

        FabZipStagingSink(const FabZipStagingSink&) = delete;
        FabZipStagingSink& operator=(const FabZipStagingSink&) = delete;

        u64 CommittedFileCount() const { return m_CommittedFiles; }
        u64 CommittedBytes() const { return m_CommittedBytes; }

        bool BeginFile(std::string_view relativePath, u64 size) override;
        bool Write(std::span<const u8> bytes) override;
        bool EndFile() override;
        void AbortFile() override;

    private:
        void DiscardCurrent() noexcept;

        NativeFile m_Root;
        std::function<bool()> m_IsCancelled;
        NativeFile m_File;
        NativeFile m_Parent;
        std::string m_Leaf;
        NativeFileIdentity m_Identity;
        u64 m_Declared = 0;
        u64 m_Written = 0;
        u64 m_CommittedFiles = 0;
        u64 m_CommittedBytes = 0;
    };

    // ZIP -> staging step of the import flow: validates and extracts `input` into
    // `destination` through FabZipStagingSink. On failure the caller removes the
    // destination; nothing outside it is touched. Cancellation returns false
    // with error "cancelled".
    bool ExtractFabZipToStaging(const FabArchiveInput& input, const FabArchiveLimits& limits,
        const FabStagingDirectory& destination, const std::function<bool()>& isCancelled,
        u64* outFileCount, u64* outBytes, std::string& error);
}
