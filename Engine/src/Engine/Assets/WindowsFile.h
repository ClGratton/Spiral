#pragma once

// Handle-based Win32 file helpers shared by package snapshots, package staging and project commit.
// Internal to Engine/Assets; include it from .cpp files only.
#if defined(GE_PLATFORM_WINDOWS)

#ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif

#include "Engine/Core/Base.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <Windows.h>
#include <Aclapi.h>
#include <winternl.h>

namespace Engine
{
    class WindowsHandle
    {
    public:
        WindowsHandle() = default;
        explicit WindowsHandle(HANDLE handle) : m_Handle(handle) {}
        ~WindowsHandle() { Reset(); }

        WindowsHandle(const WindowsHandle&) = delete;
        WindowsHandle& operator=(const WindowsHandle&) = delete;
        WindowsHandle(WindowsHandle&& other) noexcept
            : m_Handle(std::exchange(other.m_Handle, INVALID_HANDLE_VALUE)) {}
        WindowsHandle& operator=(WindowsHandle&& other) noexcept
        {
            if (this != &other)
            {
                Reset();
                m_Handle = std::exchange(other.m_Handle, INVALID_HANDLE_VALUE);
            }
            return *this;
        }

        HANDLE Get() const { return m_Handle; }
        explicit operator bool() const
        {
            return m_Handle && m_Handle != INVALID_HANDLE_VALUE;
        }
        HANDLE Release() { return std::exchange(m_Handle, INVALID_HANDLE_VALUE); }

    private:
        void Reset()
        {
            if (*this)
                ::CloseHandle(m_Handle);
            m_Handle = INVALID_HANDLE_VALUE;
        }

        HANDLE m_Handle = INVALID_HANDLE_VALUE;
    };

    struct WindowsFileIdentity
    {
        u64 VolumeSerial = 0;
        FILE_ID_128 FileId {};
        u64 Size = 0;
        u64 LinkCount = 0;
        DWORD Attributes = 0;
        i64 LastWriteTime = 0;
        i64 ChangeTime = 0;
    };

    enum class WindowsChildKind
    {
        Any,
        Directory,
        File
    };

    // A protected DACL that grants only the current user, with that user as owner. Passing it at
    // creation time leaves no moment in which the new object has wider access.
    class WindowsOwnerOnlySecurity
    {
    public:
        explicit WindowsOwnerOnlySecurity(bool directory);
        WindowsOwnerOnlySecurity(const WindowsOwnerOnlySecurity&) = delete;
        WindowsOwnerOnlySecurity& operator=(const WindowsOwnerOnlySecurity&) = delete;
        // Null when the descriptor could not be built; callers must fail.
        PSECURITY_DESCRIPTOR Get() { return m_Valid ? &m_Descriptor : nullptr; }

    private:
        std::vector<u8> m_User;
        std::vector<u8> m_Acl;
        SECURITY_DESCRIPTOR m_Descriptor {};
        bool m_Valid = false;
    };

    WindowsHandle OpenWindowsPath(const std::filesystem::path& path, DWORD access, DWORD creation, DWORD flags);
    // Opens or creates one name relative to `parent`, never following a reparse point. On failure the
    // handle is invalid and GetLastError() holds the translated status (ERROR_DELETE_PENDING included).
    WindowsHandle OpenWindowsChildNative(HANDLE parent, std::wstring_view name, ACCESS_MASK access,
        ULONG disposition, WindowsChildKind kind, ULONG share, PSECURITY_DESCRIPTOR security);
    WindowsHandle OpenWindowsChildNative(HANDLE parent, std::wstring_view name, ACCESS_MASK access,
        ULONG disposition, bool directory, ULONG share = FILE_SHARE_READ);
    WindowsHandle DuplicateWindowsHandle(HANDLE source);
    bool GetWindowsIdentity(HANDLE handle, WindowsFileIdentity& identity);
    bool SameWindowsIdentity(const WindowsFileIdentity& left, const WindowsFileIdentity& right);
    bool SameWindowsObject(const WindowsFileIdentity& left, const WindowsFileIdentity& right);
    bool IsWindowsDirectory(const WindowsFileIdentity& identity);
    bool IsWindowsRegularFile(const WindowsFileIdentity& identity);
    // `allowZoneIdentifier` also accepts the mark Explorer and browsers put on downloaded files. Only for
    // sources that are read through their default stream, never for files the engine wrote.
    bool HasOnlyDefaultWindowsDataStream(HANDLE handle, bool allowZoneIdentifier = false);
    // Owned by this user, and no allow entry for anyone but this user, SYSTEM and Administrators.
    bool IsPrivateWindowsDirectory(HANDLE handle);
    // The 0600/0700 equivalent for a file or directory: the same, with only this user and SYSTEM allowed.
    bool IsOwnerOnlyWindowsObject(HANDLE handle);
    bool SetWindowsOwnerAccess(HANDLE handle, DWORD permissions);
    bool ClearWindowsReadOnlyAndGrantDelete(HANDLE handle);
    bool MarkWindowsHandleForDeletion(HANDLE handle);
    bool EnumerateWindowsNames(HANDLE directory, std::vector<std::wstring>& names);
    // Removes one entry (recursively for a real directory) or everything beneath a directory. Links
    // are removed as links, and a hard-linked file loses only this name.
    bool CleanupWindowsEntry(HANDLE directoryHandle, const std::wstring& name, u32 depth);
    bool CleanupWindowsContents(HANDLE directoryHandle, u32 depth);
}

#endif
