// The Linux app's command line (src/platform/linux/app/CommandLine.h): what a start asks of the copy
// that runs.
#include "platform/linux/app/CommandLine.h"

#include <gtest/gtest.h>

using namespace sd::linuxapp;
using Files = std::vector<std::string>;

TEST(LinuxCommandLine, NothingIsJustAStart)
{
    const auto c = ParseCommandLine({}, "/home/u");
    EXPECT_FALSE(c.autostart);
    EXPECT_FALSE(c.quit);
    EXPECT_TRUE(c.files.empty());
    EXPECT_TRUE(c.error.empty());
    EXPECT_TRUE(ParseCommandLine({ "--autostart" }, "/").autostart);
    EXPECT_TRUE(ParseCommandLine({ "--quit" }, "/").quit);
    EXPECT_TRUE(ParseCommandLine({ "--drag" }, "/").drag);
    EXPECT_TRUE(ParseCommandLine({ "--shelf" }, "/").shelf);
    const auto shelf = ParseCommandLine({ "--shelf", "a.png" }, "/x");
    EXPECT_TRUE(shelf.shelf);
    EXPECT_EQ(shelf.files, std::vector<std::string>{ "/x/a.png" });
    EXPECT_EQ(ParseCommandLine({ "--", "--shelf" }, "/x").files, std::vector<std::string>{ "/x/--shelf" });
}

TEST(LinuxCommandLine, FilesAreTakenFromTheCallersFolder)
{
    // Open With gives paths (%F) or URIs (%U); a terminal gives them relative to its own folder.
    EXPECT_EQ(ParseCommandLine({ "--wheel", "a.png", "../b/c.jpg", "/abs/d.heic" }, "/home/u/Pictures").files,
              (Files{ "/home/u/Pictures/a.png", "/home/u/b/c.jpg", "/abs/d.heic" }));
    EXPECT_EQ(ParseCommandLine({ "a.png" }, "/home/u").files, Files{ "/home/u/a.png" });
    EXPECT_EQ(ParseCommandLine({ "file:///home/u/a%20b.png" }, "/").files, Files{ "/home/u/a b.png" });
    // A colon is an ordinary character in a name; after "--" so is a leading "--".
    EXPECT_EQ(ParseCommandLine({ "a:b.png" }, "/x").files, Files{ "/x/a:b.png" });
    EXPECT_EQ(ParseCommandLine({ "--", "--quit" }, "/x").files, Files{ "/x/--quit" });
    EXPECT_FALSE(ParseCommandLine({ "--", "--quit" }, "/x").quit);
}

TEST(LinuxCommandLine, WhatIsntAFileIsSaid)
{
    EXPECT_EQ(ParseCommandLine({ "--frobnicate" }, "/").error, "unknown option --frobnicate");
    EXPECT_EQ(ParseCommandLine({ "https://example.com/a.png" }, "/").error, "not a local file: https://example.com/a.png");
    EXPECT_EQ(ParseCommandLine({ "file://server/share/a.png" }, "/").error, "not a local file: file://server/share/a.png");
}

// A folder can come with a slash at its end ("album/", or a file manager's URI): it is the same folder.
TEST(LinuxCommandLine, AFolderHasNoSlashAtItsEnd)
{
    const auto c = ParseCommandLine({ "--wheel", "album/", "/x/trip//", "file:///x/my%20folder/", "/" }, "/home/u");
    EXPECT_EQ(c.error, "");
    EXPECT_EQ(c.files, (std::vector<std::string>{ "/home/u/album", "/x/trip", "/x/my folder", "/" }));
}
