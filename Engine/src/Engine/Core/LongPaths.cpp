#include "Engine/Core/LongPaths.h"

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <Windows.h>
    #include <cstdlib>
    #include <string>
#endif

namespace Engine
{
#if defined(_WIN32)
    namespace
    {
        // With the flag on, GetTempPathW never returns when TMP or TEMP is longer than 260 characters
        // (measured on Windows 11 build 26200); without it Windows passes over such a folder. So this process
        // names the folder by its short form. A volume without short names has none: then the
        // variable goes, and Windows passes over the folder as before.
        void ShortenTempFolder(const wchar_t* variable)
        {
            constexpr DWORD longest = 32767;
            std::wstring folder(longest, L'\0');
            folder.resize(::GetEnvironmentVariableW(variable, folder.data(), longest));
            if (folder.size() < MAX_PATH)
                return;
            std::wstring shortForm(longest, L'\0');
            shortForm.resize(::GetShortPathNameW(folder.c_str(), shortForm.data(), longest));
            _wputenv_s(variable, shortForm.size() < MAX_PATH ? shortForm.c_str() : L"");
        }
    }
#endif

    bool EnableLongPaths(bool enable)
    {
#if defined(_WIN32)
        // ntdll exports neither in a public header. The flag is PEB.BitField bit 0x80,
        // IsLongPathAwareProcess, since build 15063; the Go runtime sets it the same way.
        using GetVersionFn = void (NTAPI*)(DWORD*, DWORD*, DWORD*);
        using GetPebFn = unsigned char* (NTAPI*)();
        using EnabledFn = BOOLEAN (NTAPI*)();
        const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
        const auto version = reinterpret_cast<GetVersionFn>(::GetProcAddress(ntdll, "RtlGetNtVersionNumbers"));
        const auto peb = reinterpret_cast<GetPebFn>(::GetProcAddress(ntdll, "RtlGetCurrentPeb"));
        const auto enabled = reinterpret_cast<EnabledFn>(::GetProcAddress(ntdll, "RtlAreLongPathsEnabled"));
        if (!version || !peb || !enabled)
            return false;
        DWORD major = 0, minor = 0, build = 0;
        version(&major, &minor, &build);
        if (major < 10 || (major == 10 && minor == 0 && (build & 0xffff) < 15063))
            return false;
        constexpr unsigned char isLongPathAwareProcess = 0x80;
        unsigned char& bitField = peb()[3];
        bitField = static_cast<unsigned char>(enable ? bitField | isLongPathAwareProcess
            : bitField & ~isLongPathAwareProcess);
        if (enable)
        {
            ShortenTempFolder(L"TMP");
            ShortenTempFolder(L"TEMP");
        }
        return enabled() != FALSE;
#else
        (void)enable;
        return true;
#endif
    }
}
