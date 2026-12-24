#pragma once

#include <charconv>
#include <concepts>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace Engine
{
    // Parses all of `text` as a decimal number, independent of the global locale.
    // Apple's libc++ deletes the floating-point std::from_chars overloads.
    template<std::floating_point Float>
    bool ParseFloatingPoint(std::string_view text, Float& value)
    {
#if defined(__cpp_lib_to_chars)
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        return error == std::errc {} && end == text.data() + text.size();
#else
        // from_chars accepts neither a leading plus nor leading whitespace.
        if (text.empty() || text.front() == '+')
            return false;
        std::istringstream stream { std::string(text) };
        stream.imbue(std::locale::classic());
        stream >> std::noskipws >> value;
        return !stream.fail() && stream.peek() == std::istringstream::traits_type::eof();
#endif
    }
}
