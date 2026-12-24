#pragma once

#include "Engine/RHI/Device.h"

#include <bit>
#include <charconv>
#include <string_view>

// wingdi.h defines this name as a macro.
#if defined(DeviceCapabilities)
    #undef DeviceCapabilities
#endif

namespace Engine
{
    inline constexpr u32 kDefaultSceneSampleCount = 4;

    // Largest sample count, up to the requested one, that the adapter supports for
    // both Scene attachments. An empty or invalid request means the configured count.
    inline u32 SelectSceneSampleCount(const RHI::DeviceCapabilities& capabilities,
        std::string_view request = {}, u32 configured = kDefaultSceneSampleCount)
    {
        u32 requested = 0;
        const auto parsed = std::from_chars(
            request.data(), request.data() + request.size(), requested);
        if (parsed.ec != std::errc {} || parsed.ptr != request.data() + request.size()
            || requested > 8 || !std::has_single_bit(requested))
            requested = configured;

        u32 colorMask = 1;
        u32 depthMask = 1;
        for (const RHI::FormatCapability& format : capabilities.Formats)
        {
            if (format.Value == RHI::Format::R16G16B16A16Float)
                colorMask = format.SampleCountMask;
            else if (format.Value == RHI::Format::D32Float)
                depthMask = format.SampleCountMask;
        }
        while (requested > 1 && (colorMask & depthMask & requested) == 0)
            requested /= 2;
        return requested;
    }
}
