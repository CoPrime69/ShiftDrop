// Settings > Right-click menu entry (FileManagerMenu.h), in folders of the test's own.
#include "TestUtil.h"
#include "platform/linux/app/CommandLine.h"
#include "platform/linux/app/FileManagerMenu.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <set>

using namespace sd;
using namespace sd::test;
using linuxapp::FileManagerMenu;
namespace fs = std::filesystem;

namespace
{
    struct Home
    {
        TempDir dir;
        fs::path data = dir.path() / "data", config = dir.path() / "config";
        fs::path script = data / "nautilus/scripts/ShiftDrop", service = data / "kio/servicemenus/io.github.CoPrime69.ShiftDrop.desktop";

        FileManagerMenu Menu(std::set<std::string> programs)
        {
            return FileManagerMenu(data.string(), config.string(), [programs](const char* p) { return programs.contains(p); });
        }
    };
}

TEST(LinuxFileManagerMenu, OnlyInTheFileManagersThereAreAndGoneAgain)
{
    Home h;
    auto menu = h.Menu({ "nautilus", "dolphin" });
    EXPECT_FALSE(menu.On());
    ASSERT_TRUE(menu.Add("/opt/Shift Drop/shiftdrop"));
    EXPECT_TRUE(menu.On());
    EXPECT_TRUE(fs::exists(h.script));
    EXPECT_FALSE(fs::exists(h.data / "nemo"));
    EXPECT_FALSE(fs::exists(h.config / "caja"));
    EXPECT_NE(ReadAll(h.service.wstring()).find("Exec=\"/opt/Shift Drop/shiftdrop\" --wheel %F\n"), std::string::npos);
    for (const auto& file : { h.script, h.service })
        EXPECT_EQ(fs::status(file).permissions(), fs::perms(0755));
    // The program is somewhere else now: the entry follows it.
    ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));
    EXPECT_NE(ReadAll(h.script.wstring()).find("'/usr/bin/shiftdrop'"), std::string::npos);
    menu.Remove();
    EXPECT_FALSE(menu.On());
    EXPECT_FALSE(fs::exists(h.script));
    EXPECT_FALSE(fs::exists(h.service));

    EXPECT_FALSE(h.Menu({}).Add("/usr/bin/shiftdrop"));
    EXPECT_FALSE(h.Menu({}).On());
}

TEST(LinuxFileManagerMenu, AScriptOfTheUsersStays)
{
    Home h;
    fs::create_directories(h.script.parent_path());
    WriteText(h.script.wstring(), "#!/bin/sh\necho mine\n");
    auto menu = h.Menu({ "nautilus" });
    EXPECT_FALSE(menu.Add("/usr/bin/shiftdrop"));
    EXPECT_FALSE(menu.On());
    menu.Remove();
    EXPECT_EQ(ReadAll(h.script.wstring()), "#!/bin/sh\necho mine\n");
}

// Ctrl+Alt+Space in GNOME Files: a line of our own among the user's.
TEST(LinuxFileManagerMenu, ItsShortcutInFiles)
{
    Home h;
    const auto shortcuts = h.config / "nautilus/scripts-accels";
    auto menu = h.Menu({ "nautilus" });
    ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));
    EXPECT_EQ(ReadAll(shortcuts.wstring()), "<Control><Alt>space ShiftDrop\n");
    menu.Remove();
    EXPECT_FALSE(fs::exists(shortcuts));

    WriteText(shortcuts.wstring(), "F4 terminal\n; a note");
    ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));
    ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));   // once, however often
    EXPECT_EQ(ReadAll(shortcuts.wstring()), "F4 terminal\n; a note\n<Control><Alt>space ShiftDrop\n");
    menu.Remove();
    EXPECT_EQ(ReadAll(shortcuts.wstring()), "F4 terminal\n; a note\n");

    // The keys, or the script, have something of the user's already; so has a line they turned off.
    for (const char* mine : { "<Control><Alt>space other\n", "F6 ShiftDrop\n", ";<Control><Alt>space ShiftDrop\n" })
    {
        WriteText(shortcuts.wstring(), mine);
        ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));
        EXPECT_EQ(ReadAll(shortcuts.wstring()), mine);
        menu.Remove();
        EXPECT_EQ(ReadAll(shortcuts.wstring()), mine);
    }
    // One that can't be read isn't written over.
    fs::remove(shortcuts);
    fs::create_directories(shortcuts);
    ASSERT_TRUE(menu.Add("/usr/bin/shiftdrop"));
    EXPECT_TRUE(fs::is_directory(shortcuts));
}

// The script run as Files runs it, with a program that writes down what it was started with: every name
// arrives whole, and is a file to ShiftDrop, whatever it looks like.
TEST(LinuxFileManagerMenu, TheScriptPassesEveryNameWhole)
{
    Home h;
    const auto program = h.dir.path() / "it's a $program";
    WriteText(program.wstring(), "#!/bin/sh\nfor a in \"$@\"; do printf '%s\\0' \"$a\"; done > \"$OUT\"\n");
    fs::permissions(program, fs::perms(0755));
    ASSERT_TRUE(h.Menu({ "nautilus" }).Add(program.string()));
    const auto out = h.dir.path() / "args";
    const std::string run = "cd '" + h.dir.path().string() + "' && OUT='" + out.string() + "' '" + h.script.string() +
                            "' 'a b.png' '--quit' '$HOME `id`.txt' \"it's.pdf\" 'a folder'";
    ASSERT_EQ(std::system(run.c_str()), 0);
    std::vector<std::string> args;
    std::string arg;
    for (const char c : ReadAll(out.wstring()))
        if (c)
            arg += c;
        else
            args.push_back(std::exchange(arg, {}));
    const auto parsed = linuxapp::ParseCommandLine(args, "/here");
    EXPECT_TRUE(parsed.error.empty()) << parsed.error;
    EXPECT_FALSE(parsed.quit);
    EXPECT_EQ(parsed.files, (std::vector<std::string>{ "/here/a b.png", "/here/--quit", "/here/$HOME `id`.txt", "/here/it's.pdf", "/here/a folder" }));
}
