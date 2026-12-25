#pragma once

#include "Engine/Core/LongPaths.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace Spiral::Tests
{
    // Tests use fixed file names below the temp folder, so every test process gets a folder of its
    // own there. Two runs at the same time, also of two working copies, then never share a file.
    class PrivateTempFolder
    {
    public:
        PrivateTempFolder()
            : m_Path(std::filesystem::temp_directory_path() / Name())
        {
            std::filesystem::remove_all(m_Path); // left by a run that was stopped
            std::filesystem::create_directories(m_Path);
#if defined(_WIN32)
            const bool used = _wputenv_s(L"TMP", m_Path.c_str()) == 0;
#else
            const bool used = setenv("TMPDIR", m_Path.c_str(), 1) == 0;
#endif
            if (!used)
                throw std::filesystem::filesystem_error("could not select the temp folder", m_Path,
                    std::make_error_code(std::errc::invalid_argument));
            Engine::EnableLongPaths(); // the name just added may have taken the folder past MAX_PATH
        }

        ~PrivateTempFolder()
        {
            std::error_code ignored;
            if (!m_Keep)
                std::filesystem::remove_all(m_Path, ignored);
        }

        PrivateTempFolder(const PrivateTempFolder&) = delete;
        PrivateTempFolder& operator=(const PrivateTempFolder&) = delete;

        // A failed run leaves its files, counterexamples among them, to be looked at.
        void Keep() { m_Keep = true; }

        static std::string Name()
        {
#if defined(_WIN32)
            return "spiral-tests-" + std::to_string(_getpid());
#else
            return "spiral-tests-" + std::to_string(getpid());
#endif
        }

    private:
        std::filesystem::path m_Path;
        bool m_Keep = false;
    };
}
