#pragma once

#include "Engine/Core/Base.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Engine
{
    // Handle-relative file primitives shared by package staging and project commit. Linux uses
    // descriptors with openat/O_NOFOLLOW; Windows uses handles with parent-relative NtCreateFile and
    // FILE_OPEN_REPARSE_POINT. Every `name` is one path segment, nothing here follows a link, and no
    // handle is inherited by child processes. On Windows a name that Win32 would reinterpret (stream
    // separator, wildcard, reserved device, trailing dot or space) is refused as NotReal.

    // False where no implementation exists; every operation then fails.
    bool HasNativeFileSupport();

    enum class NativeFileError
    {
        None,
        NotFound,
        Exists,
        NotReal,  // a link, a non-directory where a directory is needed, or an unusable name
        Other
    };

    enum class NativeAccess
    {
        OwnerOnly,  // 0700/0600, or a protected current-user access list set at creation
        Inherited   // 0755, or the parent's inheritable access list
    };

    // Windows only: a pinned directory (and so its ancestors) cannot be renamed or deleted by anyone
    // while the handle is open. Linux has no equivalent and ignores it.
    enum class NativeShare
    {
        AllowRename,
        Pinned
    };

    struct NativeFileIdentity
    {
        u64 Volume = 0;
        std::array<u64, 2> File {};

        bool operator==(const NativeFileIdentity&) const = default;
    };

    struct NativeFileStatus
    {
        NativeFileIdentity Identity;
        u64 Size = 0;
        u64 LinkCount = 0;
        bool IsDirectory = false;
        bool IsRegularFile = false;
    };

    class NativeFile
    {
    public:
        NativeFile() = default;
        explicit NativeFile(std::intptr_t value) : m_Value(value) {}
        explicit NativeFile(NativeFileError error) : m_Error(error) {}
        ~NativeFile() { Close(); }

        NativeFile(const NativeFile&) = delete;
        NativeFile& operator=(const NativeFile&) = delete;
        NativeFile(NativeFile&& other) noexcept
            : m_Value(std::exchange(other.m_Value, -1)), m_Error(other.m_Error) {}
        NativeFile& operator=(NativeFile&& other) noexcept
        {
            if (this != &other)
            {
                Close();
                m_Value = std::exchange(other.m_Value, -1);
                m_Error = other.m_Error;
            }
            return *this;
        }

        bool IsOpen() const { return m_Value != -1; }
        std::intptr_t Get() const { return m_Value; }
        // Why the open that produced this object failed.
        NativeFileError Error() const { return m_Error; }
        void Close() noexcept;
        NativeFile Duplicate() const;

        bool GetStatus(NativeFileStatus& status) const;
        // A real directory owned by this user that no other ordinary user can access.
        bool IsOwnerOnlyDirectory() const;
        // Mode 0600/0700 or narrower and owned by this user; on Windows an access list that lets in only
        // this user and SYSTEM. False for a closed object.
        bool IsOwnerOnly() const;
        // Bytes read, 0 at the end, or -1.
        i64 Read(std::span<u8> bytes) const;
        bool WriteAll(std::span<const u8> bytes) const;
        // For a directory this is best effort: Windows has no documented directory flush.
        bool Flush() const;

    private:
        std::intptr_t m_Value = -1;
        NativeFileError m_Error = NativeFileError::None;
    };

    // The text of the last failed operating-system call, for diagnostics.
    std::string NativeErrorText();

    NativeFile OpenDirectoryPath(const std::filesystem::path& path, bool followFinalLink, NativeShare share);
    // Creates `path` owner-only when nothing exists there. An existing entry is left alone.
    bool EnsureOwnerOnlyDirectoryPath(const std::filesystem::path& path);
    // Opens a user-selected file for one read pass without following a final link or blocking.
    NativeFile OpenSourceFile(const std::filesystem::path& path);

    NativeFile OpenDirectoryAt(const NativeFile& parent, const std::string& name, NativeShare share);
    // Fails with Exists when the name is taken.
    NativeFile CreateDirectoryAt(const NativeFile& parent, const std::string& name, NativeAccess access, NativeShare share);
    NativeFile OpenFileAt(const NativeFile& parent, const std::string& name);
    // Exclusive, owner-only, write access.
    NativeFile CreateFileAt(const NativeFile& parent, const std::string& name);
    NativeFileError GetStatusAt(const NativeFile& parent, const std::string& name, NativeFileStatus& status);

    // The same operations for a full path, whose parent directory the caller trusts.
    NativeFile OpenFilePath(const std::filesystem::path& path);
    NativeFile CreateFilePath(const std::filesystem::path& path);
    NativeFile CreateOwnerOnlyDirectoryPath(const std::filesystem::path& path);

    // Removes the file or empty directory only while the name still resolves to `identity`.
    NativeFileError RemoveAt(const NativeFile& parent, const std::string& name, const NativeFileIdentity& identity);
    // Removes one entry, recursively for a real directory; a missing entry is success. Links are
    // removed as links.
    bool RemoveTreeAt(const NativeFile& parent, const std::string& name, std::string& error);
    bool RemoveTreeContents(const NativeFile& directory, std::string& error);

    // True when the opened entry is stored under exactly this spelling. A case-insensitive filesystem
    // can otherwise merge two trees that differ only in case.
    bool HasExactName(const NativeFile& file, const std::string& name);

    // Non-blocking exclusive lock on the directory's identity. It is released when `directory` and
    // `lock` close, including when the process dies. On Windows it is a file inside the directory; on
    // failure `lock` carries Exists when another holder has it.
    bool TryLockDirectory(const NativeFile& directory, NativeFile& lock);

    // Keeps a real directory on disk against RemoveDirectoryUnlessHeld, from any process, until the
    // result closes or the process dies. Closed when there is nothing to hold.
    NativeFile HoldDirectory(const std::filesystem::path& path);
    // Renames the directory to `doomed`, a free name beside it, and removes that tree; false leaves a
    // held directory whole under its own name.
    bool RemoveDirectoryUnlessHeld(const std::filesystem::path& path, const std::filesystem::path& doomed);

    // Flushes a private, finished tree. Windows also refuses hard links and alternate data streams,
    // which would let bytes outside the verified set travel with the tree.
    bool FlushTree(const std::filesystem::path& directory, std::string& error);
}
