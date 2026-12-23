#include "platform/linux/app/Terminal.h"
#include "Utf.h"

#include <gtest/gtest.h>

using namespace sd;

// File actions > Terminal: what is tried, in order.
TEST(LinuxTerminal, TriesTheDesktopsOwnAndTheCustomCommand)
{
    const std::wstring folder = L"/home/me/My \u201CDocs\u201D $HOME";
    const auto own = linuxapp::TerminalCommands(TerminalChoice::WindowsTerminal, L"ignored", folder);
    ASSERT_GT(own.size(), 3u);
    EXPECT_EQ(own.front().front(), "xdg-terminal-exec");
    for (const auto& command : own)
    {
        if (command.front() == "xterm")
            continue;   // started in it, with nothing to say
        EXPECT_NE(command.back().find(Narrow(folder)), std::string::npos) << command.front();
    }

    // The folder goes in as it is, in one word, whatever is in its name: no shell reads it.
    const auto custom = linuxapp::TerminalCommands(TerminalChoice::Custom, L"my-term --title 'two words' --dir={folder} {folder}", folder);
    ASSERT_EQ(custom.size(), 1u);
    EXPECT_EQ(custom[0], (std::vector<std::string>{ "my-term", "--title", "two words", "--dir=" + Narrow(folder), Narrow(folder) }));

    // Nothing typed, or a quote that is never closed: the desktop's own.
    EXPECT_EQ(linuxapp::TerminalCommands(TerminalChoice::Custom, L"  ", folder), own);
    EXPECT_EQ(linuxapp::TerminalCommands(TerminalChoice::Custom, L"my-term 'oops", folder), own);
    EXPECT_FALSE(linuxapp::OpenTerminal(TerminalChoice::Custom, L"no-such-terminal-anywhere", L"/tmp"));
}
