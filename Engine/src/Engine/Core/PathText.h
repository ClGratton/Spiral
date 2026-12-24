#pragma once

#include <filesystem>
#include <string>

namespace Engine
{
    // path::string() throws on Windows for a name outside the system code page, so names found on disk
    // are turned into text with this. The result is UTF-8 with '/' separators, on Linux the same bytes.
    inline std::string PathToUtf8(const std::filesystem::path& path)
    {
        const std::u8string text = path.generic_u8string();
        return { text.begin(), text.end() };
    }
}
