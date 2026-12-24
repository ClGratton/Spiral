#pragma once

namespace Engine
{
    // Lets every file call of this process, third-party ones included, use paths past MAX_PATH.
    // Windows grants that itself only to a manifest-declared program on a PC whose LongPathsEnabled
    // registry value is set; this sets the same process flag without either. Paths keep their ordinary
    // form, so Windows still applies its name rules (unlike "\\?\" paths).
    // Returns whether long paths are on afterwards; always true elsewhere. enable=false turns them off.
    bool EnableLongPaths(bool enable = true);
}
