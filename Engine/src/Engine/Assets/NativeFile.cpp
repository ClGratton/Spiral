#include "Engine/Assets/NativeFile.h"

#include "Engine/Assets/WindowsFile.h"
#include "Engine/Core/PathText.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <system_error>
#include <vector>

#if defined(GE_PLATFORM_LINUX)
    #include <dirent.h>
    #include <fcntl.h>
    #include <sys/file.h>
    #include <sys/stat.h>
    #include <sys/types.h>
    #include <unistd.h>
#endif

namespace Engine
{
#if defined(GE_PLATFORM_LINUX)
    namespace
    {
        constexpr int kMaximumRemovalDepth = 64;
        constexpr int kDirectoryFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

        int Fd(const NativeFile& file)
        {
            return static_cast<int>(file.Get());
        }

        NativeFileError LastError()
        {
            switch (errno)
            {
                case ENOENT: return NativeFileError::NotFound;
                case EEXIST: return NativeFileError::Exists;
                case ELOOP:
                case ENOTDIR: return NativeFileError::NotReal;
                default: return NativeFileError::Other;
            }
        }

        NativeFile Opened(int descriptor)
        {
            return descriptor >= 0 ? NativeFile(std::intptr_t { descriptor }) : NativeFile(LastError());
        }

        NativeFileStatus ToStatus(const struct stat& status)
        {
            NativeFileStatus result;
            result.Identity.Volume = static_cast<u64>(status.st_dev);
            result.Identity.File[0] = static_cast<u64>(status.st_ino);
            result.Size = status.st_size < 0 ? 0 : static_cast<u64>(status.st_size);
            result.LinkCount = static_cast<u64>(status.st_nlink);
            result.IsDirectory = S_ISDIR(status.st_mode);
            result.IsRegularFile = S_ISREG(status.st_mode);
            return result;
        }

        bool Fail(std::string& error, std::string message)
        {
            error = std::move(message);
            return false;
        }

        bool RemoveContents(int directoryDescriptor, int depth, std::string& error);

        bool RemoveEntry(int parent, const char* name, int depth, std::string& error)
        {
            struct stat status {};
            if (::fstatat(parent, name, &status, AT_SYMLINK_NOFOLLOW) != 0)
                return errno == ENOENT || Fail(error, "could not inspect a staging entry: " + NativeErrorText());
            if (!S_ISDIR(status.st_mode))
                return ::unlinkat(parent, name, 0) == 0 || errno == ENOENT
                    || Fail(error, "could not remove a staging file: " + NativeErrorText());
            NativeFile child = Opened(::openat(parent, name, kDirectoryFlags));
            struct stat opened {};
            if (!child.IsOpen() || ::fstat(Fd(child), &opened) != 0 || opened.st_dev != status.st_dev
                || opened.st_ino != status.st_ino)
                return Fail(error, "a staging directory changed while it was removed");
            if (opened.st_uid == ::geteuid() && (opened.st_mode & 0700) != 0700)
                (void)::fchmod(Fd(child), 0700);
            if (!RemoveContents(Fd(child), depth, error))
                return false;
            child.Close();
            return ::unlinkat(parent, name, AT_REMOVEDIR) == 0
                || Fail(error, "could not remove a staging directory: " + NativeErrorText());
        }

        bool RemoveContents(int directoryDescriptor, int depth, std::string& error)
        {
            if (depth > kMaximumRemovalDepth)
                return Fail(error, "staging tree is deeper than the removal bound");
            const int duplicate = ::fcntl(directoryDescriptor, F_DUPFD_CLOEXEC, 0);
            if (duplicate < 0)
                return Fail(error, "could not duplicate the staging directory descriptor: " + NativeErrorText());
            DIR* stream = ::fdopendir(duplicate);
            if (!stream)
            {
                ::close(duplicate);
                return Fail(error, "could not enumerate the staging directory: " + NativeErrorText());
            }
            std::vector<std::string> names;
            ::rewinddir(stream);
            while (const dirent* entry = ::readdir(stream))
            {
                const std::string_view name = entry->d_name;
                if (name != "." && name != "..")
                    names.emplace_back(name);
            }
            ::closedir(stream);
            for (const std::string& name : names)
                if (!RemoveEntry(directoryDescriptor, name.c_str(), depth + 1, error))
                    return false;
            return true;
        }
    }

    bool HasNativeFileSupport()
    {
        return true;
    }

    void NativeFile::Close() noexcept
    {
        if (IsOpen())
            ::close(static_cast<int>(m_Value));
        m_Value = -1;
    }

    NativeFile NativeFile::Duplicate() const
    {
        return Opened(::fcntl(static_cast<int>(m_Value), F_DUPFD_CLOEXEC, 0));
    }

    bool NativeFile::GetStatus(NativeFileStatus& status) const
    {
        struct stat native {};
        if (::fstat(static_cast<int>(m_Value), &native) != 0)
            return false;
        status = ToStatus(native);
        return true;
    }

    bool NativeFile::IsOwnerOnlyDirectory() const
    {
        struct stat status {};
        return ::fstat(static_cast<int>(m_Value), &status) == 0 && S_ISDIR(status.st_mode)
            && status.st_uid == ::geteuid() && (status.st_mode & 0077) == 0;
    }

    bool NativeFile::IsOwnerOnly() const
    {
        struct stat status {};
        return IsOpen() && ::fstat(static_cast<int>(m_Value), &status) == 0
            && status.st_uid == ::geteuid() && (status.st_mode & 0077) == 0;
    }

    i64 NativeFile::Read(std::span<u8> bytes) const
    {
        for (;;)
        {
            const ssize_t count = ::read(static_cast<int>(m_Value), bytes.data(), bytes.size());
            if (count >= 0 || (errno != EINTR && errno != EAGAIN))
                return static_cast<i64>(count);
        }
    }

    bool NativeFile::WriteAll(std::span<const u8> bytes) const
    {
        while (!bytes.empty())
        {
            const ssize_t written = ::write(static_cast<int>(m_Value), bytes.data(), bytes.size());
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                return false;
            bytes = bytes.subspan(static_cast<size_t>(written));
        }
        return true;
    }

    bool NativeFile::Flush() const
    {
        return ::fsync(static_cast<int>(m_Value)) == 0;
    }

    std::string NativeErrorText()
    {
        return std::strerror(errno);
    }

    NativeFile OpenDirectoryPath(const std::filesystem::path& path, bool followFinalLink, NativeShare)
    {
        return Opened(::open(path.c_str(), followFinalLink ? kDirectoryFlags & ~O_NOFOLLOW : kDirectoryFlags));
    }

    bool EnsureOwnerOnlyDirectoryPath(const std::filesystem::path& path)
    {
        struct stat status {};
        if (::lstat(path.c_str(), &status) == 0)
            return true;
        return errno == ENOENT && (::mkdir(path.c_str(), 0700) == 0 || errno == EEXIST);
    }

    NativeFile OpenSourceFile(const std::filesystem::path& path)
    {
        return Opened(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    }

    NativeFile OpenDirectoryAt(const NativeFile& parent, const std::string& name, NativeShare)
    {
        return Opened(::openat(Fd(parent), name.c_str(), kDirectoryFlags));
    }

    NativeFile CreateDirectoryAt(const NativeFile& parent, const std::string& name, NativeAccess access, NativeShare)
    {
        const bool ownerOnly = access == NativeAccess::OwnerOnly;
        if (::mkdirat(Fd(parent), name.c_str(), ownerOnly ? 0700 : 0755) != 0)
            return NativeFile(LastError());
        NativeFile directory = Opened(::openat(Fd(parent), name.c_str(), kDirectoryFlags));
        if (!ownerOnly)
            return directory;
        struct stat status {};
        if (!directory.IsOpen() || ::fstat(Fd(directory), &status) != 0 || status.st_uid != ::geteuid()
            || ::fchmod(Fd(directory), 0700) != 0)
        {
            const int savedError = errno;
            ::unlinkat(Fd(parent), name.c_str(), AT_REMOVEDIR);
            errno = savedError;
            return NativeFile(NativeFileError::Other);
        }
        return directory;
    }

    NativeFile OpenFileAt(const NativeFile& parent, const std::string& name)
    {
        return Opened(::openat(Fd(parent), name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    }

    NativeFile CreateFileAt(const NativeFile& parent, const std::string& name)
    {
        return Opened(::openat(Fd(parent), name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    }

    NativeFileError GetStatusAt(const NativeFile& parent, const std::string& name, NativeFileStatus& status)
    {
        struct stat native {};
        if (::fstatat(Fd(parent), name.c_str(), &native, AT_SYMLINK_NOFOLLOW) != 0)
            return LastError();
        status = ToStatus(native);
        return NativeFileError::None;
    }

    NativeFileError RemoveAt(const NativeFile& parent, const std::string& name, const NativeFileIdentity& identity)
    {
        NativeFileStatus current;
        if (const NativeFileError error = GetStatusAt(parent, name, current); error != NativeFileError::None)
            return error;
        if (current.Identity != identity)
            return NativeFileError::NotFound;
        return ::unlinkat(Fd(parent), name.c_str(), current.IsDirectory ? AT_REMOVEDIR : 0) == 0
            ? NativeFileError::None : LastError();
    }

    bool RemoveTreeAt(const NativeFile& parent, const std::string& name, std::string& error)
    {
        return RemoveEntry(Fd(parent), name.c_str(), 1, error);
    }

    bool RemoveTreeContents(const NativeFile& directory, std::string& error)
    {
        return RemoveContents(Fd(directory), 1, error);
    }

    bool HasExactName(const NativeFile&, const std::string&)
    {
        return true;
    }

    bool TryLockDirectory(const NativeFile& directory, NativeFile&)
    {
        return ::flock(Fd(directory), LOCK_EX | LOCK_NB) == 0;
    }

    // Holders share a flock on the directory itself; a remover needs it exclusively.
    NativeFile HoldDirectory(const std::filesystem::path& path)
    {
        for (;;)
        {
            NativeFile held = OpenDirectoryPath(path, false, NativeShare::Pinned);
            if (!held.IsOpen() || ::flock(Fd(held), LOCK_SH | LOCK_NB) != 0)
                return {};
            // A remover may have finished between the open and the lock.
            struct stat opened {};
            struct stat named {};
            if (::fstat(Fd(held), &opened) != 0 || ::lstat(path.c_str(), &named) != 0)
                return {};
            if (opened.st_dev == named.st_dev && opened.st_ino == named.st_ino)
                return held;
        }
    }

    bool RemoveDirectoryUnlessHeld(const std::filesystem::path& path, const std::filesystem::path& doomed)
    {
        // The lock lasts until the tree is gone, so nobody can start to hold it in between.
        const NativeFile directory = OpenDirectoryPath(path, false, NativeShare::AllowRename);
        if (!directory.IsOpen() || ::flock(Fd(directory), LOCK_EX | LOCK_NB) != 0)
            return false;
        std::error_code error;
        std::filesystem::rename(path, doomed, error);
        if (error)
            return false;
        std::filesystem::remove_all(doomed, error);
        return !error;
    }

    bool FlushTree(const std::filesystem::path& directory, std::string&)
    {
        std::error_code filesystemError;
        std::vector<std::filesystem::path> directories { directory };
        for (std::filesystem::recursive_directory_iterator iterator(directory, filesystemError), end;
            !filesystemError && iterator != end; iterator.increment(filesystemError))
        {
            const std::filesystem::file_status status = iterator->symlink_status(filesystemError);
            if (filesystemError)
                break;
            if (std::filesystem::is_directory(status))
                directories.push_back(iterator->path());
            else if (std::filesystem::is_regular_file(status))
            {
                const NativeFile file = Opened(::open(iterator->path().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
                if (file.IsOpen())
                    (void)file.Flush();
            }
        }
        for (auto it = directories.rbegin(); it != directories.rend(); ++it)
        {
            const NativeFile opened = OpenDirectoryPath(*it, false, NativeShare::AllowRename);
            if (opened.IsOpen())
                (void)opened.Flush();
        }
        return true;
    }
#elif defined(GE_PLATFORM_WINDOWS)
    namespace
    {
        constexpr ULONG kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        // No write or delete access is retained, so later opens that deny those rights still succeed.
        constexpr ACCESS_MASK kDirectoryAccess = GENERIC_READ | FILE_READ_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE;

        HANDLE Native(const NativeFile& file)
        {
            return reinterpret_cast<HANDLE>(file.Get());
        }

        NativeFileError LastError()
        {
            switch (::GetLastError())
            {
                case ERROR_FILE_NOT_FOUND:
                case ERROR_PATH_NOT_FOUND:
                case ERROR_DELETE_PENDING: return NativeFileError::NotFound;
                case ERROR_ALREADY_EXISTS:
                case ERROR_FILE_EXISTS: return NativeFileError::Exists;
                case ERROR_DIRECTORY:
                case ERROR_INVALID_NAME:
                case ERROR_CANT_ACCESS_FILE: return NativeFileError::NotReal;
                default: return NativeFileError::Other;
            }
        }

        NativeFile Opened(WindowsHandle handle)
        {
            return handle ? NativeFile(reinterpret_cast<std::intptr_t>(handle.Release())) : NativeFile(LastError());
        }

        NativeFileStatus ToStatus(const WindowsFileIdentity& identity)
        {
            NativeFileStatus status;
            status.Identity.Volume = identity.VolumeSerial;
            static_assert(sizeof(status.Identity.File) == sizeof(identity.FileId));
            std::memcpy(status.Identity.File.data(), &identity.FileId, sizeof(identity.FileId));
            status.Size = identity.Size;
            status.LinkCount = identity.LinkCount;
            status.IsDirectory = IsWindowsDirectory(identity);
            status.IsRegularFile = IsWindowsRegularFile(identity);
            return status;
        }

        // NtCreateFile takes names literally, so names that Win32 paths treat specially are refused:
        // they would create entries that ordinary programs cannot open, or address another stream.
        bool ToNativeName(const std::string& name, std::wstring& wide)
        {
            wide.clear();
            if (!name.empty() && name.size() <= 1024)
            {
                const int size = static_cast<int>(name.size());
                wide.resize(name.size());
                wide.resize(static_cast<size_t>((std::max)(0, ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                    name.data(), size, wide.data(), size))));
            }
            const auto isReserved = [&wide]()
            {
                std::wstring stem = wide.substr(0, wide.find(L'.'));
                while (!stem.empty() && stem.back() == L' ')
                    stem.pop_back();
                const auto equals = [&stem](std::wstring_view device)
                {
                    return ::CompareStringOrdinal(stem.data(), static_cast<int>(stem.size()),
                        device.data(), static_cast<int>(device.size()), TRUE) == CSTR_EQUAL;
                };
                for (const std::wstring_view device : { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" })
                    if (equals(device))
                        return true;
                if (stem.size() != 4 || std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(stem.back()) == std::wstring_view::npos)
                    return false;
                stem.pop_back();
                return equals(L"COM") || equals(L"LPT");
            };
            const bool usable = !wide.empty() && wide.size() <= 255 && wide.back() != L'.' && wide.back() != L' '
                && std::none_of(wide.begin(), wide.end(), [](wchar_t character)
                {
                    return character < 0x20 || std::wstring_view(L"<>:\"/\\|?*").find(character) != std::wstring_view::npos;
                })
                && !isReserved();
            if (!usable)
                ::SetLastError(ERROR_INVALID_NAME);
            return usable;
        }

        WindowsHandle OpenAt(const NativeFile& parent, const std::string& name, ACCESS_MASK access, ULONG disposition,
            WindowsChildKind kind, ULONG share, PSECURITY_DESCRIPTOR security = nullptr)
        {
            std::wstring wide;
            return ToNativeName(name, wide)
                ? OpenWindowsChildNative(Native(parent), wide, access, disposition, kind, share, security)
                : WindowsHandle {};
        }

        NativeFile RealDirectory(WindowsHandle handle)
        {
            WindowsFileIdentity identity;
            if (!handle)
                return NativeFile(LastError());
            if (!GetWindowsIdentity(handle.Get(), identity))
                return NativeFile(NativeFileError::Other);
            if (!IsWindowsDirectory(identity))
            {
                ::SetLastError(ERROR_CANT_ACCESS_FILE);
                return NativeFile(NativeFileError::NotReal);
            }
            return Opened(std::move(handle));
        }

        ULONG ShareOf(NativeShare share)
        {
            return share == NativeShare::Pinned ? FILE_SHARE_READ | FILE_SHARE_WRITE : kShareAll;
        }
    }

    bool HasNativeFileSupport()
    {
        return true;
    }

    void NativeFile::Close() noexcept
    {
        if (IsOpen())
            ::CloseHandle(reinterpret_cast<HANDLE>(m_Value));
        m_Value = -1;
    }

    NativeFile NativeFile::Duplicate() const
    {
        return Opened(DuplicateWindowsHandle(reinterpret_cast<HANDLE>(m_Value)));
    }

    bool NativeFile::GetStatus(NativeFileStatus& status) const
    {
        WindowsFileIdentity identity;
        if (!GetWindowsIdentity(reinterpret_cast<HANDLE>(m_Value), identity))
            return false;
        status = ToStatus(identity);
        return true;
    }

    bool NativeFile::IsOwnerOnlyDirectory() const
    {
        NativeFileStatus status;
        return GetStatus(status) && status.IsDirectory && IsPrivateWindowsDirectory(reinterpret_cast<HANDLE>(m_Value));
    }

    bool NativeFile::IsOwnerOnly() const
    {
        return IsOpen() && IsOwnerOnlyWindowsObject(reinterpret_cast<HANDLE>(m_Value));
    }

    i64 NativeFile::Read(std::span<u8> bytes) const
    {
        DWORD count = 0;
        const DWORD requested = static_cast<DWORD>(std::min<size_t>(bytes.size(), 1u << 30));
        return ::ReadFile(reinterpret_cast<HANDLE>(m_Value), bytes.data(), requested, &count, nullptr)
            ? static_cast<i64>(count) : -1;
    }

    bool NativeFile::WriteAll(std::span<const u8> bytes) const
    {
        while (!bytes.empty())
        {
            DWORD written = 0;
            const DWORD requested = static_cast<DWORD>(std::min<size_t>(bytes.size(), 1u << 30));
            if (!::WriteFile(reinterpret_cast<HANDLE>(m_Value), bytes.data(), requested, &written, nullptr) || written == 0)
                return false;
            bytes = bytes.subspan(written);
        }
        return true;
    }

    bool NativeFile::Flush() const
    {
        return ::FlushFileBuffers(reinterpret_cast<HANDLE>(m_Value)) != FALSE;
    }

    std::string NativeErrorText()
    {
        return std::system_category().message(static_cast<int>(::GetLastError()));
    }

    NativeFile OpenDirectoryPath(const std::filesystem::path& path, bool followFinalLink, NativeShare share)
    {
        return RealDirectory(WindowsHandle(::CreateFileW(path.c_str(), kDirectoryAccess, ShareOf(share), nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | (followFinalLink ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr)));
    }

    bool EnsureOwnerOnlyDirectoryPath(const std::filesystem::path& path)
    {
        if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
            return true;
        if (LastError() != NativeFileError::NotFound)
            return false;
        WindowsOwnerOnlySecurity security(true);
        SECURITY_ATTRIBUTES attributes { sizeof(attributes), security.Get(), FALSE };
        return attributes.lpSecurityDescriptor
            && (::CreateDirectoryW(path.c_str(), &attributes) || ::GetLastError() == ERROR_ALREADY_EXISTS);
    }

    NativeFile OpenSourceFile(const std::filesystem::path& path)
    {
        // Sharing reads only: nobody can change the file while it is copied. Anonymous impersonation
        // keeps a path that names a pipe server from learning who opened it.
        WindowsHandle handle(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr));
        return Opened(std::move(handle));
    }

    NativeFile OpenDirectoryAt(const NativeFile& parent, const std::string& name, NativeShare share)
    {
        return RealDirectory(OpenAt(parent, name, kDirectoryAccess, FILE_OPEN, WindowsChildKind::Directory, ShareOf(share)));
    }

    NativeFile CreateDirectoryAt(const NativeFile& parent, const std::string& name, NativeAccess access, NativeShare share)
    {
        WindowsOwnerOnlySecurity security(true);
        const bool ownerOnly = access == NativeAccess::OwnerOnly;
        if (ownerOnly && !security.Get())
            return NativeFile(NativeFileError::Other);
        return RealDirectory(OpenAt(parent, name, kDirectoryAccess, FILE_CREATE, WindowsChildKind::Directory,
            ShareOf(share), ownerOnly ? security.Get() : nullptr));
    }

    NativeFile OpenFileAt(const NativeFile& parent, const std::string& name)
    {
        WindowsHandle handle = OpenAt(parent, name, GENERIC_READ | FILE_READ_ATTRIBUTES, FILE_OPEN, WindowsChildKind::Any, kShareAll);
        WindowsFileIdentity identity;
        if (handle && GetWindowsIdentity(handle.Get(), identity) && (identity.Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            ::SetLastError(ERROR_CANT_ACCESS_FILE);
            return NativeFile(NativeFileError::NotReal);
        }
        return Opened(std::move(handle));
    }

    NativeFile CreateFileAt(const NativeFile& parent, const std::string& name)
    {
        WindowsOwnerOnlySecurity security(false);
        if (!security.Get())
            return NativeFile(NativeFileError::Other);
        // Sharing reads only: nobody else can write or replace the file until it is complete.
        return Opened(OpenAt(parent, name, GENERIC_WRITE | FILE_READ_ATTRIBUTES, FILE_CREATE, WindowsChildKind::File,
            FILE_SHARE_READ, security.Get()));
    }

    NativeFileError GetStatusAt(const NativeFile& parent, const std::string& name, NativeFileStatus& status)
    {
        const WindowsHandle handle = OpenAt(parent, name, FILE_READ_ATTRIBUTES, FILE_OPEN, WindowsChildKind::Any, kShareAll);
        if (!handle)
            return LastError();
        WindowsFileIdentity identity;
        if (!GetWindowsIdentity(handle.Get(), identity))
            return NativeFileError::Other;
        status = ToStatus(identity);
        return NativeFileError::None;
    }

    NativeFileError RemoveAt(const NativeFile& parent, const std::string& name, const NativeFileIdentity& identity)
    {
        // The identity check and the deletion use one handle, so the name cannot be swapped between them.
        const WindowsHandle handle = OpenAt(parent, name, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, WindowsChildKind::Any, kShareAll);
        if (!handle)
            return LastError();
        WindowsFileIdentity current;
        if (!GetWindowsIdentity(handle.Get(), current))
            return NativeFileError::Other;
        if (ToStatus(current).Identity != identity)
            return NativeFileError::NotFound;
        return MarkWindowsHandleForDeletion(handle.Get()) ? NativeFileError::None : LastError();
    }

    bool RemoveTreeAt(const NativeFile& parent, const std::string& name, std::string& error)
    {
        NativeFileStatus status;
        const NativeFileError inspected = GetStatusAt(parent, name, status);
        std::wstring wide;
        if (inspected == NativeFileError::NotFound
            || (inspected == NativeFileError::None && ToNativeName(name, wide) && CleanupWindowsEntry(Native(parent), wide, 0)))
            return true;
        error = "could not remove a staging entry: " + NativeErrorText();
        return false;
    }

    bool RemoveTreeContents(const NativeFile& directory, std::string& error)
    {
        if (CleanupWindowsContents(Native(directory), 0))
            return true;
        error = "could not empty the staging directory: " + NativeErrorText();
        return false;
    }

    bool HasExactName(const NativeFile& file, const std::string& name)
    {
        std::wstring wide;
        std::vector<wchar_t> path(32768);
        const DWORD length = ::GetFinalPathNameByHandleW(Native(file), path.data(), static_cast<DWORD>(path.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_NONE);
        if (length == 0 || length >= path.size() || !ToNativeName(name, wide))
            return false;
        const std::wstring_view stored(path.data(), length);
        return stored.substr(stored.find_last_of(L'\\') + 1) == wide;
    }

    bool TryLockDirectory(const NativeFile& directory, NativeFile& lock)
    {
        // NTFS cannot lock a directory, so the lock is a file inside it that nobody else can open. Only
        // accounts that can write to the project can take it, unlike a kernel object with a known name.
        // It is deleted with its handle, also when the process dies; one left by a power loss is reused.
        WindowsHandle file = OpenAt(directory, ".spiral-commit.lock", DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN_IF,
            WindowsChildKind::File, 0);
        if (file && MarkWindowsHandleForDeletion(file.Get()))
        {
            lock = Opened(std::move(file));
            return true;
        }
        const DWORD error = ::GetLastError();
        const bool held = error == ERROR_SHARING_VIOLATION || error == ERROR_DELETE_PENDING;
        lock = NativeFile(held ? NativeFileError::Exists : NativeFileError::Other);
        return false;
    }

    NativeFile HoldDirectory(const std::filesystem::path& path)
    {
        return OpenDirectoryPath(path, false, NativeShare::Pinned);
    }

    bool RemoveDirectoryUnlessHeld(const std::filesystem::path& path, const std::filesystem::path& doomed)
    {
        // The rename fails while anyone holds the directory or reads a file in it, so nothing is ever
        // half removed under a reader.
        std::error_code error;
        std::filesystem::rename(path, doomed, error);
        if (error)
            return false;
        std::filesystem::remove_all(doomed, error);
        return !error;
    }

    bool FlushTree(const std::filesystem::path& directory, std::string& error)
    {
        std::error_code filesystemError;
        std::filesystem::recursive_directory_iterator iterator(directory, filesystemError);
        for (const std::filesystem::recursive_directory_iterator end; !filesystemError && iterator != end;
            iterator.increment(filesystemError))
        {
            // Not is_directory() on the entry, which follows a junction and would skip it.
            if (std::filesystem::is_directory(iterator->symlink_status(filesystemError)))
                continue;
            const WindowsHandle file = OpenWindowsPath(iterator->path(), GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT);
            WindowsFileIdentity identity;
            if (!file || !GetWindowsIdentity(file.Get(), identity) || !::FlushFileBuffers(file.Get()))
            {
                error = "could not flush a staged file: " + NativeErrorText();
                return false;
            }
            if (!IsWindowsRegularFile(identity) || identity.LinkCount != 1 || !HasOnlyDefaultWindowsDataStream(file.Get()))
            {
                error = "a staged file is hard-linked, not regular, or carries an alternate data stream";
                return false;
            }
        }
        if (filesystemError)
            error = "could not enumerate the staged directory";
        return !filesystemError;
    }
#else
    bool HasNativeFileSupport() { return false; }
    void NativeFile::Close() noexcept {}
    NativeFile NativeFile::Duplicate() const { return NativeFile(NativeFileError::Other); }
    bool NativeFile::GetStatus(NativeFileStatus&) const { return false; }
    bool NativeFile::IsOwnerOnlyDirectory() const { return false; }
    bool NativeFile::IsOwnerOnly() const { return false; }
    i64 NativeFile::Read(std::span<u8>) const { return -1; }
    bool NativeFile::WriteAll(std::span<const u8>) const { return false; }
    bool NativeFile::Flush() const { return false; }
    std::string NativeErrorText() { return "unsupported platform"; }
    NativeFile OpenDirectoryPath(const std::filesystem::path&, bool, NativeShare) { return NativeFile(NativeFileError::Other); }
    bool EnsureOwnerOnlyDirectoryPath(const std::filesystem::path&) { return false; }
    NativeFile OpenSourceFile(const std::filesystem::path&) { return NativeFile(NativeFileError::Other); }
    NativeFile HoldDirectory(const std::filesystem::path&) { return NativeFile(NativeFileError::Other); }
    bool RemoveDirectoryUnlessHeld(const std::filesystem::path&, const std::filesystem::path&) { return false; }
    NativeFile OpenDirectoryAt(const NativeFile&, const std::string&, NativeShare) { return NativeFile(NativeFileError::Other); }
    NativeFile CreateDirectoryAt(const NativeFile&, const std::string&, NativeAccess, NativeShare)
    {
        return NativeFile(NativeFileError::Other);
    }
    NativeFile OpenFileAt(const NativeFile&, const std::string&) { return NativeFile(NativeFileError::Other); }
    NativeFile CreateFileAt(const NativeFile&, const std::string&) { return NativeFile(NativeFileError::Other); }
    NativeFileError GetStatusAt(const NativeFile&, const std::string&, NativeFileStatus&) { return NativeFileError::Other; }
    NativeFileError RemoveAt(const NativeFile&, const std::string&, const NativeFileIdentity&) { return NativeFileError::Other; }
    bool RemoveTreeAt(const NativeFile&, const std::string&, std::string&) { return false; }
    bool RemoveTreeContents(const NativeFile&, std::string&) { return false; }
    bool HasExactName(const NativeFile&, const std::string&) { return false; }
    bool TryLockDirectory(const NativeFile&, NativeFile&) { return false; }
    bool FlushTree(const std::filesystem::path&, std::string&) { return false; }
#endif

    namespace
    {
        NativeFile OpenParent(const std::filesystem::path& path)
        {
            return OpenDirectoryPath(path.has_parent_path() ? path.parent_path() : ".", true, NativeShare::AllowRename);
        }

        std::string LeafName(const std::filesystem::path& path)
        {
            return PathToUtf8(path.filename());
        }
    }

    NativeFile OpenFilePath(const std::filesystem::path& path)
    {
        const NativeFile parent = OpenParent(path);
        return parent.IsOpen() ? OpenFileAt(parent, LeafName(path)) : NativeFile(parent.Error());
    }

    NativeFile CreateFilePath(const std::filesystem::path& path)
    {
        const NativeFile parent = OpenParent(path);
        return parent.IsOpen() ? CreateFileAt(parent, LeafName(path)) : NativeFile(parent.Error());
    }

    NativeFile CreateOwnerOnlyDirectoryPath(const std::filesystem::path& path)
    {
        const NativeFile parent = OpenParent(path);
        return parent.IsOpen()
            ? CreateDirectoryAt(parent, LeafName(path), NativeAccess::OwnerOnly, NativeShare::AllowRename)
            : NativeFile(parent.Error());
    }
}
