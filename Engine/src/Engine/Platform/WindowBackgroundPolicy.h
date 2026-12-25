#pragma once

#include <string_view>

namespace Engine
{
    // GE_BACKGROUND_WINDOW=0 is the explicit "a person wants to see this window"
    // override; it beats automated-run arguments and agent shells. Any other
    // value, or an agent shell, keeps the window off screen and unfocused.
    inline bool ResolveBackgroundWindow(bool requested, const char* override_, bool agentShell)
    {
        if (override_)
            return std::string_view(override_) != "0";
        return requested || agentShell;
    }

    // The same decision for this process: supervised script children and agent shells
    // are recognised by their environment.
    bool ResolveBackgroundWindow(bool requested);
}
