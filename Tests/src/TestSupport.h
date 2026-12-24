#pragma once

#include <filesystem>
#include <string_view>

namespace SpiralTests
{
    // A test whose behavior does not exist on this platform calls this; the runner
    // then reports it as skipped, never as passed. A failed check still fails.
    void ReportSkipped(std::string_view reason);

    // Gives the directory the privacy the staging checks require: on Windows a
    // protected (non-inheriting) DACL for the current user only, elsewhere 0700.
    bool MakeTestDirectoryPrivate(const std::filesystem::path& path);

#if defined(_WIN32)
    // Creates a junction, which needs no privilege, unlike a symbolic link.
    bool CreateTestJunction(const std::filesystem::path& junction, const std::filesystem::path& target);
#endif
}
