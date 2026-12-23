#pragma once
#include "Settings.h"

#include <string>
#include <vector>

// File actions › Terminal on Linux. Desktops have no one way to open a terminal in a folder, so this
// tries the ones there are, as Windows' tries Windows Terminal and then PowerShell (FileActions.h).
namespace sd::linuxapp
{
    // What to try, in order: the custom command when that is chosen (its {folder} replaced; split as a
    // shell does, so quotes work), else xdg-terminal-exec, which knows the user's choice where it is
    // installed, then the desktops' own terminals, then others. Each starts in `folder` as well.
    std::vector<std::vector<std::string>> TerminalCommands(TerminalChoice choice, const std::wstring& custom, const std::wstring& folder);
    // False: none of them is installed.
    bool OpenTerminal(TerminalChoice choice, const std::wstring& custom, const std::wstring& folder);
}
