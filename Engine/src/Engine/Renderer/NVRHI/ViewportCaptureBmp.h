#pragma once

#include "Engine/Core/Base.h"

#include <filesystem>
#include <fstream>
#include <vector>

namespace Engine
{
    // Writes tightly or row-padded RGBA8 pixels as a 32-bit BMP. Shared by both backends' viewport capture.
    inline void WriteU16(std::ofstream& file, u16 value)
    {
        const char bytes[2] = {
            static_cast<char>(value & 0xFFu),
            static_cast<char>((value >> 8u) & 0xFFu)
        };
        file.write(bytes, sizeof(bytes));
    }

    inline void WriteU32(std::ofstream& file, u32 value)
    {
        const char bytes[4] = {
            static_cast<char>(value & 0xFFu),
            static_cast<char>((value >> 8u) & 0xFFu),
            static_cast<char>((value >> 16u) & 0xFFu),
            static_cast<char>((value >> 24u) & 0xFFu)
        };
        file.write(bytes, sizeof(bytes));
    }

    inline bool WriteBmp(const std::filesystem::path& path, const u8* rgbaPixels, u32 width, u32 height, u32 rowPitch)
    {
        if (!rgbaPixels || width == 0 || height == 0 || rowPitch < width * 4)
            return false;

        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path());

        std::ofstream file(path, std::ios::binary);
        if (!file)
            return false;

        constexpr u32 fileHeaderSize = 14;
        constexpr u32 infoHeaderSize = 40;
        constexpr u32 bytesPerPixel = 4;
        const u32 imageSize = width * height * bytesPerPixel;
        const u32 fileSize = fileHeaderSize + infoHeaderSize + imageSize;

        file.put('B');
        file.put('M');
        WriteU32(file, fileSize);
        WriteU16(file, 0);
        WriteU16(file, 0);
        WriteU32(file, fileHeaderSize + infoHeaderSize);

        WriteU32(file, infoHeaderSize);
        WriteU32(file, width);
        WriteU32(file, static_cast<u32>(-static_cast<int>(height)));
        WriteU16(file, 1);
        WriteU16(file, bytesPerPixel * 8);
        WriteU32(file, 0);
        WriteU32(file, imageSize);
        WriteU32(file, 2835);
        WriteU32(file, 2835);
        WriteU32(file, 0);
        WriteU32(file, 0);

        std::vector<u8> bgraRow(width * bytesPerPixel);
        for (u32 y = 0; y < height; ++y)
        {
            const u8* sourceRow = rgbaPixels + static_cast<size_t>(y) * rowPitch;
            for (u32 x = 0; x < width; ++x)
            {
                bgraRow[x * 4 + 0] = sourceRow[x * 4 + 2];
                bgraRow[x * 4 + 1] = sourceRow[x * 4 + 1];
                bgraRow[x * 4 + 2] = sourceRow[x * 4 + 0];
                bgraRow[x * 4 + 3] = sourceRow[x * 4 + 3];
            }
            file.write(reinterpret_cast<const char*>(bgraRow.data()), static_cast<std::streamsize>(bgraRow.size()));
        }

        return file.good();
    }
}
