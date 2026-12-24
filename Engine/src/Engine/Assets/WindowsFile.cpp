#include "Engine/Assets/WindowsFile.h"

#if defined(GE_PLATFORM_WINDOWS)

#include <algorithm>
#include <array>
#include <cstring>

namespace Engine
{
    WindowsHandle OpenWindowsPath(
        const std::filesystem::path& path,
        DWORD access,
        DWORD creation,
        DWORD flags)
    {
        WindowsHandle handle(::CreateFileW(path.c_str(), access,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, creation, flags, nullptr));
        if (handle)
            ::SetHandleInformation(handle.Get(), HANDLE_FLAG_INHERIT, 0);
        return handle;
    }

    // The Win32 path APIs below are deliberately used only to bootstrap a
    // volume root.  Every object below an accepted root is opened with the
    // parent handle as RootDirectory; converting a handle back into a DOS
    // name would re-introduce an ancestor replacement race.
    using NtCreateFileFn = NTSTATUS (NTAPI *)(PHANDLE, ACCESS_MASK,
        POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG,
        ULONG, ULONG, ULONG, PVOID, ULONG);

    static NtCreateFileFn GetNtCreateFile()
    {
        static NtCreateFileFn function = []() -> NtCreateFileFn
        {
            HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
            return ntdll ? reinterpret_cast<NtCreateFileFn>(
                ::GetProcAddress(ntdll, "NtCreateFile")) : nullptr;
        }();
        return function;
    }

    static DWORD TranslateStatus(NTSTATUS status)
    {
        constexpr NTSTATUS deletePending = static_cast<NTSTATUS>(0xC0000056L);
        if (status == deletePending)
            return ERROR_DELETE_PENDING;
        using TranslateFn = ULONG (NTAPI *)(NTSTATUS);
        static const TranslateFn translate = []() -> TranslateFn
        {
            HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
            return ntdll ? reinterpret_cast<TranslateFn>(
                ::GetProcAddress(ntdll, "RtlNtStatusToDosError")) : nullptr;
        }();
        return translate ? translate(status) : ERROR_GEN_FAILURE;
    }

    WindowsHandle OpenWindowsChildNative(HANDLE parent, std::wstring_view name, ACCESS_MASK access,
        ULONG disposition, bool directory, ULONG share)
    {
        return OpenWindowsChildNative(parent, name, access, disposition,
            directory ? WindowsChildKind::Directory : WindowsChildKind::File, share, nullptr);
    }

    WindowsHandle OpenWindowsChildNative(HANDLE parent, std::wstring_view name, ACCESS_MASK access,
        ULONG disposition, WindowsChildKind kind, ULONG share, PSECURITY_DESCRIPTOR security)
    {
        NtCreateFileFn create = GetNtCreateFile();
        if (!create || !parent || parent == INVALID_HANDLE_VALUE || name.empty()
            || name.find(L'\\') != std::wstring_view::npos
            || name.find(L'/') != std::wstring_view::npos
            || name.size() > 32767)
        {
            ::SetLastError(ERROR_INVALID_NAME);
            return {};
        }
        UNICODE_STRING childName {};
        childName.Buffer = const_cast<PWSTR>(name.data());
        childName.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
        childName.MaximumLength = childName.Length;
        OBJECT_ATTRIBUTES attributes {};
        InitializeObjectAttributes(&attributes, &childName,
            OBJ_CASE_INSENSITIVE, parent, security);
        IO_STATUS_BLOCK io {};
        HANDLE handle = INVALID_HANDLE_VALUE;
        const ULONG options = FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT
            | (kind == WindowsChildKind::Directory ? FILE_DIRECTORY_FILE
                : kind == WindowsChildKind::File ? FILE_NON_DIRECTORY_FILE : 0);
        const NTSTATUS status = create(&handle, access | SYNCHRONIZE, &attributes, &io,
            nullptr, FILE_ATTRIBUTE_NORMAL, share, disposition, options, nullptr, 0);
        if (status < 0 || handle == INVALID_HANDLE_VALUE)
        {
            ::SetLastError(TranslateStatus(status));
            return {};
        }
        ::SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
        return WindowsHandle(handle);
    }

    bool GetWindowsIdentity(HANDLE handle, WindowsFileIdentity& identity)
    {
        if (!handle || handle == INVALID_HANDLE_VALUE || ::GetFileType(handle) != FILE_TYPE_DISK)
            return false;
        FILE_ID_INFO id {};
        FILE_STANDARD_INFO standard {};
        FILE_BASIC_INFO basic {};
        if (!::GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id))
            || !::GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard))
            || !::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))
            || standard.EndOfFile.QuadPart < 0)
            return false;
        identity.VolumeSerial = id.VolumeSerialNumber;
        identity.FileId = id.FileId;
        identity.Size = static_cast<u64>(standard.EndOfFile.QuadPart);
        identity.LinkCount = standard.NumberOfLinks;
        identity.Attributes = basic.FileAttributes;
        identity.LastWriteTime = basic.LastWriteTime.QuadPart;
        identity.ChangeTime = basic.ChangeTime.QuadPart;
        return true;
    }

    bool SameWindowsIdentity(const WindowsFileIdentity& left, const WindowsFileIdentity& right)
    {
        return left.VolumeSerial == right.VolumeSerial
            && std::memcmp(&left.FileId, &right.FileId, sizeof(left.FileId)) == 0
            && left.Size == right.Size
            && left.LinkCount == right.LinkCount
            && left.Attributes == right.Attributes
            && left.LastWriteTime == right.LastWriteTime
            && left.ChangeTime == right.ChangeTime;
    }

    bool SameWindowsObject(const WindowsFileIdentity& left, const WindowsFileIdentity& right)
    {
        return left.VolumeSerial == right.VolumeSerial
            && std::memcmp(&left.FileId, &right.FileId, sizeof(left.FileId)) == 0;
    }

    bool IsWindowsDirectory(const WindowsFileIdentity& identity)
    {
        return (identity.Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0
            && (identity.Attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
    }

    bool IsWindowsRegularFile(const WindowsFileIdentity& identity)
    {
        return (identity.Attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT
            | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE)) == 0;
    }

    bool HasOnlyDefaultWindowsDataStream(HANDLE handle, bool allowZoneIdentifier)
    {
        // FileStreamInformation is handle-native.  Filesystems which do
        // not implement it are rejected: treating an unsupported query as
        // "no ADS" was a fail-open boundary.
        std::array<u8, 64 * 1024> bytes {};
        if (!::GetFileInformationByHandleEx(handle, FileStreamInfo,
            bytes.data(), static_cast<DWORD>(bytes.size())))
            return false;
        const auto* stream = reinterpret_cast<const FILE_STREAM_INFO*>(bytes.data());
        size_t offset = 0;
        bool defaultSeen = false;
        while (true)
        {
            if (offset > bytes.size() - sizeof(FILE_STREAM_INFO)
                || stream->StreamNameLength > bytes.size() - offset - offsetof(FILE_STREAM_INFO, StreamName)
                || stream->StreamSize.QuadPart < 0)
                return false;
            const std::wstring_view name(stream->StreamName, stream->StreamNameLength / sizeof(wchar_t));
            if (name == L"::$DATA")
                defaultSeen = true;
            else if (!allowZoneIdentifier || name != L":Zone.Identifier:$DATA")
                return false;
            if (stream->NextEntryOffset == 0)
                return defaultSeen;
            if (stream->NextEntryOffset < sizeof(FILE_STREAM_INFO)
                || stream->NextEntryOffset > bytes.size() - offset)
                return false;
            offset += stream->NextEntryOffset;
            stream = reinterpret_cast<const FILE_STREAM_INFO*>(bytes.data() + offset);
        }
    }

    static bool GetCurrentUserSidBytes(std::vector<u8>& sidBytes)
    {
        WindowsHandle token;
        HANDLE rawToken = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &rawToken))
            return false;
        token = WindowsHandle(rawToken);
        DWORD required = 0;
        ::GetTokenInformation(token.Get(), TokenUser, nullptr, 0, &required);
        if (required == 0 || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return false;
        std::vector<u8> tokenBytes(required);
        if (!::GetTokenInformation(token.Get(), TokenUser,
            tokenBytes.data(), required, &required))
            return false;
        const auto* user = reinterpret_cast<const TOKEN_USER*>(tokenBytes.data());
        const DWORD sidLength = ::GetLengthSid(user->User.Sid);
        sidBytes.resize(sidLength);
        return ::CopySid(sidLength, sidBytes.data(), user->User.Sid) != FALSE;
    }

    static bool GetCurrentTokenOwnerSidBytes(std::vector<u8>& sidBytes)
    {
        WindowsHandle token;
        HANDLE rawToken = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &rawToken))
            return false;
        token = WindowsHandle(rawToken);
        DWORD required = 0;
        ::GetTokenInformation(token.Get(), TokenOwner, nullptr, 0, &required);
        if (required == 0 || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return false;
        std::vector<u8> tokenBytes(required);
        if (!::GetTokenInformation(token.Get(), TokenOwner,
            tokenBytes.data(), required, &required))
            return false;
        const auto* owner = reinterpret_cast<const TOKEN_OWNER*>(tokenBytes.data());
        const DWORD sidLength = ::GetLengthSid(owner->Owner);
        sidBytes.resize(sidLength);
        return ::CopySid(sidLength, sidBytes.data(), owner->Owner) != FALSE;
    }

    static bool HasPrivateWindowsAccess(HANDLE handle, bool allowAdministrators)
    {
        std::vector<u8> currentUser;
        std::vector<u8> tokenOwner;
        if (!GetCurrentUserSidBytes(currentUser)
            || !GetCurrentTokenOwnerSidBytes(tokenOwner))
            return false;
        PSID owner = nullptr;
        PACL dacl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        const DWORD result = ::GetSecurityInfo(handle, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &dacl, nullptr, &descriptor);
        const auto releaseDescriptor = [&]()
        {
            if (descriptor)
                ::LocalFree(descriptor);
        };
        if (result != ERROR_SUCCESS || !owner || !dacl
            || (!::EqualSid(owner, currentUser.data())
                && !::EqualSid(owner, tokenOwner.data())))
        {
            releaseDescriptor();
            return false;
        }

        std::array<u8, SECURITY_MAX_SID_SIZE> systemSid {};
        std::array<u8, SECURITY_MAX_SID_SIZE> administratorsSid {};
        std::array<u8, SECURITY_MAX_SID_SIZE> creatorOwnerSid {};
        DWORD systemBytes = static_cast<DWORD>(systemSid.size());
        DWORD administratorsBytes = static_cast<DWORD>(administratorsSid.size());
        DWORD creatorBytes = static_cast<DWORD>(creatorOwnerSid.size());
        if (!::CreateWellKnownSid(WinLocalSystemSid, nullptr, systemSid.data(), &systemBytes)
            || !::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr,
                administratorsSid.data(), &administratorsBytes)
            || !::CreateWellKnownSid(WinCreatorOwnerSid, nullptr,
                creatorOwnerSid.data(), &creatorBytes))
        {
            releaseDescriptor();
            return false;
        }

        bool privateDirectory = true;
        ACL_SIZE_INFORMATION information {};
        if (!::GetAclInformation(dacl, &information, sizeof(information), AclSizeInformation))
            privateDirectory = false;
        for (DWORD index = 0; privateDirectory && index < information.AceCount; ++index)
        {
            void* rawAce = nullptr;
            if (!::GetAce(dacl, index, &rawAce))
            {
                privateDirectory = false;
                break;
            }
            const auto* header = static_cast<const ACE_HEADER*>(rawAce);
            if (header->AceType == ACCESS_ALLOWED_OBJECT_ACE_TYPE
                || header->AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE
                || header->AceType == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE)
            {
                privateDirectory = false;
                break;
            }
            if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
                continue;
            const auto* ace = static_cast<const ACCESS_ALLOWED_ACE*>(rawAce);
            PSID sid = const_cast<DWORD*>(&ace->SidStart);
            if (!::EqualSid(sid, currentUser.data())
                && !::EqualSid(sid, systemSid.data())
                && !(allowAdministrators && (::EqualSid(sid, administratorsSid.data())
                    || ::EqualSid(sid, creatorOwnerSid.data()))))
                privateDirectory = false;
        }
        releaseDescriptor();
        return privateDirectory;
    }

    bool IsPrivateWindowsDirectory(HANDLE handle)
    {
        return HasPrivateWindowsAccess(handle, true);
    }

    bool IsOwnerOnlyWindowsObject(HANDLE handle)
    {
        return HasPrivateWindowsAccess(handle, false);
    }

    bool SetWindowsOwnerAccess(HANDLE handle, DWORD permissions)
    {
        std::vector<u8> currentUser;
        if (!GetCurrentUserSidBytes(currentUser))
            return false;
        EXPLICIT_ACCESSW access {};
        access.grfAccessPermissions = permissions;
        access.grfAccessMode = SET_ACCESS;
        access.grfInheritance = NO_INHERITANCE;
        ::BuildTrusteeWithSidW(&access.Trustee, currentUser.data());
        PACL dacl = nullptr;
        const DWORD aclResult = ::SetEntriesInAclW(1, &access, nullptr, &dacl);
        if (aclResult != ERROR_SUCCESS || !dacl)
            return false;
        const DWORD setResult = ::SetSecurityInfo(handle, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, dacl, nullptr);
        ::LocalFree(dacl);
        return setResult == ERROR_SUCCESS;
    }

    WindowsOwnerOnlySecurity::WindowsOwnerOnlySecurity(bool directory)
    {
        if (!GetCurrentUserSidBytes(m_User))
            return;
        m_Acl.resize(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + m_User.size());
        auto* acl = reinterpret_cast<PACL>(m_Acl.data());
        // Files written into the directory later by path stay owner-only through inheritance.
        const DWORD inheritance = directory ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0;
        m_Valid = ::InitializeAcl(acl, static_cast<DWORD>(m_Acl.size()), ACL_REVISION)
            && ::AddAccessAllowedAceEx(acl, ACL_REVISION, inheritance, FILE_ALL_ACCESS, m_User.data())
            && ::InitializeSecurityDescriptor(&m_Descriptor, SECURITY_DESCRIPTOR_REVISION)
            && ::SetSecurityDescriptorOwner(&m_Descriptor, m_User.data(), FALSE)
            && ::SetSecurityDescriptorDacl(&m_Descriptor, TRUE, acl, FALSE)
            && ::SetSecurityDescriptorControl(&m_Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    }

    bool ClearWindowsReadOnlyAndGrantDelete(HANDLE handle)
    {
        if (!SetWindowsOwnerAccess(handle, GENERIC_ALL))
            return false;
        FILE_BASIC_INFO basic {};
        if (!::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
            return false;
        basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
        if (basic.FileAttributes == 0)
            basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        return ::SetFileInformationByHandle(handle, FileBasicInfo, &basic, sizeof(basic)) != FALSE;
    }

    bool MarkWindowsHandleForDeletion(HANDLE handle)
    {
        // POSIX semantics free the name as soon as this handle closes, even while a scanner still
        // holds the file, so the parent directory can be removed right after.
        FILE_DISPOSITION_INFO_EX immediate { FILE_DISPOSITION_FLAG_DELETE
            | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE };
        if (::SetFileInformationByHandle(handle, FileDispositionInfoEx, &immediate, sizeof(immediate)))
            return true;
        FILE_DISPOSITION_INFO disposition { TRUE };
        return ::SetFileInformationByHandle(
            handle, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
    }

    bool CleanupWindowsEntry(HANDLE directoryHandle, const std::wstring& name, u32 depth)
    {
        constexpr ULONG shareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        const auto openForCleanup = [&](bool directory)
        {
            const ACCESS_MASK cleanupAccess = GENERIC_READ | FILE_READ_ATTRIBUTES
                | FILE_WRITE_ATTRIBUTES | READ_CONTROL | WRITE_DAC | DELETE | SYNCHRONIZE
                | (directory ? FILE_LIST_DIRECTORY : 0);
            WindowsHandle child = OpenWindowsChildNative(directoryHandle, name,
                cleanupAccess, FILE_OPEN, directory, shareAll);
            if (child)
                return child;
            WindowsHandle ownerControl = OpenWindowsChildNative(directoryHandle, name,
                READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, directory, shareAll);
            WindowsFileIdentity identity;
            if (!ownerControl || !GetWindowsIdentity(ownerControl.Get(), identity))
                return WindowsHandle {};
            // The access list belongs to every name of a hard-linked file, so it is not ours to change.
            if (identity.LinkCount != 1)
                return OpenWindowsChildNative(directoryHandle, name,
                    DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, directory, shareAll);
            if (!SetWindowsOwnerAccess(ownerControl.Get(), GENERIC_ALL))
                return WindowsHandle {};
            return OpenWindowsChildNative(directoryHandle, name,
                cleanupAccess, FILE_OPEN, directory, shareAll);
        };
        WindowsHandle child = openForCleanup(true);
        if (!child)
            child = openForCleanup(false);
        WindowsFileIdentity identity;
        if (!child || !GetWindowsIdentity(child.Get(), identity))
            return false;
        if (identity.LinkCount != 1)
            return MarkWindowsHandleForDeletion(child.Get());
        const bool emptied = !IsWindowsDirectory(identity) || CleanupWindowsContents(child.Get(), depth + 1);
        return ClearWindowsReadOnlyAndGrantDelete(child.Get())
            && MarkWindowsHandleForDeletion(child.Get()) && emptied;
    }

    bool CleanupWindowsContents(HANDLE directoryHandle, u32 depth)
    {
        if (!directoryHandle || directoryHandle == INVALID_HANDLE_VALUE || depth > 64)
            return false;
        std::vector<std::wstring> names;
        if (!EnumerateWindowsNames(directoryHandle, names))
            return false;
        bool success = true;
        for (const std::wstring& name : names)
            if (name != L"." && name != L".." && !CleanupWindowsEntry(directoryHandle, name, depth))
                success = false;
        return success;
    }

    WindowsHandle DuplicateWindowsHandle(HANDLE source)
    {
        HANDLE duplicate = nullptr;
        if (!source || source == INVALID_HANDLE_VALUE
            || !::DuplicateHandle(::GetCurrentProcess(), source, ::GetCurrentProcess(),
                &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS))
            return {};
        ::SetHandleInformation(duplicate, HANDLE_FLAG_INHERIT, 0);
        return WindowsHandle(duplicate);
    }

    bool EnumerateWindowsNames(HANDLE directory, std::vector<std::wstring>& names)
    {
        names.clear();
        std::array<u8, 64 * 1024> buffer {};
        bool restart = true;
        while (true)
        {
            if (!::GetFileInformationByHandleEx(directory,
                restart ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo,
                buffer.data(), static_cast<DWORD>(buffer.size())))
            {
                const DWORD failure = ::GetLastError();
                return failure == ERROR_NO_MORE_FILES;
            }
            restart = false;
            size_t offset = 0;
            while (true)
            {
                if (offset > buffer.size() - offsetof(FILE_ID_BOTH_DIR_INFO, FileName)
                    || reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data() + offset)->FileNameLength
                        > buffer.size() - offset - offsetof(FILE_ID_BOTH_DIR_INFO, FileName))
                    return false;
                const auto* entry = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data() + offset);
                names.emplace_back(entry->FileName, entry->FileNameLength / sizeof(wchar_t));
                if (entry->NextEntryOffset == 0)
                    break;
                if (entry->NextEntryOffset < sizeof(FILE_ID_BOTH_DIR_INFO)
                    || entry->NextEntryOffset > buffer.size() - offset)
                    return false;
                offset += entry->NextEntryOffset;
            }
        }
    }
}

#endif
