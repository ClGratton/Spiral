#include "Engine/Platform/FileDialog.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")
#endif

namespace Engine
{
    std::filesystem::path ChooseGltfFile()
    {
#ifdef _WIN32
        wchar_t path[32768] {};
        OPENFILENAMEW dialog {};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrFilter = L"glTF model (*.gltf, *.glb)\0*.gltf;*.glb\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
        dialog.lpstrTitle = L"Import glTF";
        // The working directory holds the cooked files' relative paths; the dialog must not move it.
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&dialog))
            return path;
#endif
        return {};
    }
}
