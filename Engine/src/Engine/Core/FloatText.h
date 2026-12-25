#pragma once

#include <clocale>
#include <cmath>
#include <concepts>
#include <cstdlib>
#include <locale>
#include <string>
#include <string_view>

#if defined(__APPLE__)
    #include <xlocale.h>
#endif

namespace Engine
{
    // Parses all of `text` as a finite decimal number, rounded to the nearest value. The result is
    // the same on every system and does not depend on the process locale.
    template<typename Float>
        requires std::same_as<Float, float> || std::same_as<Float, double>
    bool ParseFloatingPoint(std::string_view text, Float& value)
    {
        // strtod alone would also take leading whitespace, hexadecimal, "inf" and "nan".
        if (text.empty() || text.front() == '+' || text.find_first_not_of("0123456789+-.eE") != std::string_view::npos)
            return false;

        const std::string terminated(text);
        char* end = nullptr;
        Float parsed {};
#if defined(_WIN32)
        static const _locale_t classic = ::_create_locale(LC_ALL, "C");
        if constexpr (std::same_as<Float, float>)
            parsed = ::_strtof_l(terminated.c_str(), &end, classic);
        else
            parsed = ::_strtod_l(terminated.c_str(), &end, classic);
#else
        static const locale_t classic = ::newlocale(LC_ALL_MASK, "C", nullptr);
        if constexpr (std::same_as<Float, float>)
            parsed = ::strtof_l(terminated.c_str(), &end, classic);
        else
            parsed = ::strtod_l(terminated.c_str(), &end, classic);
#endif
        // errno says nothing here: some C libraries report ERANGE for a subnormal they read correctly.
        if (end != terminated.c_str() + terminated.size() || !std::isfinite(parsed))
            return false;
        value = parsed;
        return true;
    }

    // Makes `stream >> number` read with ParseFloatingPoint. The library's own reader differs
    // between systems: libc++ on macOS fails on a subnormal number that every writer produces.
    class FloatTextReader final : public std::num_get<char>
    {
    protected:
        using std::num_get<char>::do_get;

        iter_type do_get(iter_type in, iter_type end, std::ios_base&, std::ios_base::iostate& error, float& value) const override
        {
            return Read(in, end, error, value);
        }

        iter_type do_get(iter_type in, iter_type end, std::ios_base&, std::ios_base::iostate& error, double& value) const override
        {
            return Read(in, end, error, value);
        }

    private:
        template<typename Float>
        static iter_type Read(iter_type in, iter_type end, std::ios_base::iostate& error, Float& value)
        {
            std::string text;
            for (; in != end && std::string_view("0123456789+-.eE").find(*in) != std::string_view::npos; ++in)
                text.push_back(*in);
            // Streams have always taken one leading plus in a hand-written file.
            if (text.starts_with('+') && !text.starts_with("+-"))
                text.erase(0, 1);
            value = Float {};
            if (!ParseFloatingPoint(text, value))
                error |= std::ios_base::failbit;
            if (in == end)
                error |= std::ios_base::eofbit;
            return in;
        }
    };

    // The locale of every text file the engine reads numbers from: the classic one with FloatTextReader.
    inline const std::locale& TextLocale()
    {
        static const std::locale locale(std::locale::classic(), new FloatTextReader);
        return locale;
    }
}
