#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace Engine
{
    // Writes bytes to an exclusively-created sibling and replaces the target in
    // one namespace operation. Callers retain authority over their schema and
    // whether the parent directory is trusted/private (a symlinked parent
    // directory is followed). A new file is created owner-only (0600 on POSIX); an
    // existing regular target keeps its permission bits (POSIX). Temporary names
    // stay under NAME_MAX for any accepted target name. The contents are flushed
    // before the replacement and the replacement before returning, so after a power
    // loss the target holds the previous or the new bytes, never a mix. On success,
    // outDirectoryDurable (when supplied) reports whether the replacement's
    // directory entry was confirmed durable; false means the new file is visible
    // but a power loss may still resurrect the previous one.
    bool WriteFileAtomically(const std::filesystem::path& path, std::string_view bytes,
        std::string& outError, bool* outDirectoryDurable = nullptr);

    // Renames a finished temporary file over path, on one filesystem. On failure path
    // is unchanged and temporary stays; outError names the reason.
    bool ReplaceFileWith(const std::filesystem::path& temporary, const std::filesystem::path& path,
        std::string& outError);

    // Opens a file that one of the functions above may be replacing. On Windows the
    // name is briefly missing or unopenable during the rename, so the open is retried
    // until the rename is over. A file that does not exist fails at once.
    std::ifstream OpenAtomicallyReplacedFile(const std::filesystem::path& path,
        std::ios::openmode mode = std::ios::in);

    enum class DirectoryPublishStatus
    {
        Published,
        PublishedDurabilityUnconfirmed,
        AlreadyExists,
        Unsupported,
        Failed
    };

    // Moves a fully written directory to a final path that must not exist, in one
    // namespace operation that never replaces an existing entry (Linux
    // renameat2 RENAME_NOREPLACE, macOS renameatx_np RENAME_EXCL, Windows MoveFileEx
    // without replace). A filesystem or platform that cannot provide
    // that guarantee returns Unsupported and changes nothing; there is no
    // replacing fallback. Both paths must be on one filesystem. The final path's
    // parent is created when missing. outError is cleared on Published* only.
    DirectoryPublishStatus PublishDirectoryNoReplace(const std::filesystem::path& stagedDirectory,
        const std::filesystem::path& finalDirectory, std::string& outError);
}
