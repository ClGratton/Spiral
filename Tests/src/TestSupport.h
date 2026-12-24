#pragma once

#include <cmath>
#include <filesystem>
#include <limits>
#include <locale>
#include <string_view>

namespace SpiralTests
{
    // A test whose behavior does not exist on this platform calls this; the runner
    // then reports it as skipped, never as passed. A failed check still fails.
    void ReportSkipped(std::string_view reason);

    // Gives the directory the privacy the staging checks require: on Windows a
    // protected (non-inheriting) DACL for the current user only, elsewhere 0700.
    bool MakeTestDirectoryPrivate(const std::filesystem::path& path);

    // While it lives, every stream that names no locale of its own reads and writes numbers as another
    // system would: with a decimal comma, and, as libc++ does on macOS, failing on a subnormal number.
    class ForeignStreamLocale
    {
    public:
        ForeignStreamLocale() = default;
        ~ForeignStreamLocale() { std::locale::global(m_Previous); }
        ForeignStreamLocale(const ForeignStreamLocale&) = delete;
        ForeignStreamLocale& operator=(const ForeignStreamLocale&) = delete;

    private:
        struct Comma final : std::numpunct<char>
        {
            char do_decimal_point() const override { return ','; }
        };

        struct Reader final : std::num_get<char>
        {
            using std::num_get<char>::do_get;
            iter_type do_get(iter_type in, iter_type end, std::ios_base& base, std::ios_base::iostate& error, float& value) const override
            {
                return ReadStrictly(in, end, base, error, value);
            }
            iter_type do_get(iter_type in, iter_type end, std::ios_base& base, std::ios_base::iostate& error, double& value) const override
            {
                return ReadStrictly(in, end, base, error, value);
            }

            template<typename Float>
            iter_type ReadStrictly(iter_type in, iter_type end, std::ios_base& base, std::ios_base::iostate& error, Float& value) const
            {
                in = std::num_get<char>::do_get(in, end, base, error, value);
                if (std::fpclassify(value) == FP_SUBNORMAL)
                    error |= std::ios_base::failbit;
                return in;
            }
        };

        std::locale m_Previous = std::locale::global(
            std::locale(std::locale(std::locale::classic(), new Comma), new Reader));
    };

#if defined(_WIN32)
    // Creates a junction, which needs no privilege, unlike a symbolic link.
    bool CreateTestJunction(const std::filesystem::path& junction, const std::filesystem::path& target);
#endif
}
