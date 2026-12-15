// What Linux's Move and Rename do themselves (platform/linux/MoveItems.cpp): copies to another
// filesystem, links, permissions, and names Windows wouldn't have. The rest is in FileMoveTests.cpp.
#include "FileMove.h"
#include "PathUtil.h"
#include "TestUtil.h"
#include "Undo.h"
#include "Utf.h"
#include "platform/linux/MoveItem.h"
#include "rename/RenamePattern.h"

#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

using namespace sd;
using namespace sd::test;
namespace fs = std::filesystem;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::unique_ptr<HistoryStore> history = OpenStore(dir);
        fs::path other;   // a folder on another filesystem; empty without one

        Fixture()
        {
            // /dev/shm is one of its own (tmpfs) on Fedora and in CI's container; /var/tmp is the disk,
            // where the tests' folder is on /tmp, a tmpfs as well.
            for (const char* at : { "/dev/shm", "/var/tmp" })
            {
                const auto candidate = fs::path(at) / std::format("sdtest-{}-move", getpid());
                std::error_code ec;
                fs::remove_all(candidate, ec);
                if (!fs::create_directories(candidate, ec))
                    continue;
                if (Device(candidate) != Device(dir.path()))
                {
                    other = candidate;
                    return;
                }
                fs::remove_all(candidate, ec);
            }
        }
        ~Fixture()
        {
            std::error_code ec;
            if (!other.empty())
                fs::remove_all(other, ec);
        }
        static dev_t Device(const fs::path& path)
        {
            struct stat st{};
            return stat(path.c_str(), &st) == 0 ? st.st_dev : 0;
        }
        MoveOutcome Move(const fs::path& from, const fs::path& to)
        {
            int64_t runId = 0;
            return MoveToFolder(recipes.Get("move"), { from.wstring() }, to.wstring(), history.get(), runId).at(0);
        }
    };

    void Put(const fs::path& path, const std::string& text)
    {
        fs::create_directories(path.parent_path());
        WriteText(path.wstring(), text);
    }
    std::string Read(const fs::path& path) { return ReadAll(path.wstring()); }
    size_t Entries(const fs::path& folder) { return static_cast<size_t>(std::distance(fs::directory_iterator(folder), {})); }

    struct timespec Modified(const fs::path& path)
    {
        struct stat st{};
        lstat(path.c_str(), &st);
        return st.st_mtim;
    }
    void SetModified(const fs::path& path, time_t when)
    {
        const struct timespec times[2] = { { when, 0 }, { when, 123456000 } };
        utimensat(AT_FDCWD, path.c_str(), times, AT_SYMLINK_NOFOLLOW);
    }
}

TEST(LinuxMove, AFileToAnotherFilesystemAndBack)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const auto a = f.dir.path() / "a.sh";
    Put(a, "echo mine");
    fs::permissions(a, fs::perms(0750));
    SetModified(a, 1'600'000'000);
    Put(f.other / "a.sh", "already there");

    const auto out = f.Move(a, f.other);
    ASSERT_TRUE(out.ok) << Narrow(out.error);
    EXPECT_EQ(Narrow(out.destination), (f.other / "a (2).sh").string());
    EXPECT_FALSE(fs::exists(a));
    EXPECT_EQ(Read(f.other / "a (2).sh"), "echo mine");
    EXPECT_EQ(Read(f.other / "a.sh"), "already there");
    EXPECT_EQ(fs::status(f.other / "a (2).sh").permissions(), fs::perms(0750));
    EXPECT_EQ(Modified(f.other / "a (2).sh").tv_sec, 1'600'000'000);
    EXPECT_EQ(Entries(f.other), 2u);   // no staging copy left

    const auto report = UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(Read(a), "echo mine");
    EXPECT_EQ(Entries(f.other), 1u);
}

TEST(LinuxMove, AWholeFolderToAnotherFilesystemAndBack)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const auto album = f.dir.path() / "Album.2026";
    Put(album / "one.txt", "one");
    Put(album / "deep" / "er" / "two.txt", "two");
    Put(f.dir.path() / "outside.txt", "outside");
    fs::create_directories(album / "empty");
    fs::create_symlink("deep/er/two.txt", album / "link");
    fs::create_symlink(f.dir.path() / "outside.txt", album / "link out");
    fs::create_symlink("nowhere", album / "broken link");
    SetModified(album / "deep", 1'500'000'000);
    fs::permissions(album / "empty", fs::perms(0500));   // read-only, with nothing in it

    const auto check = [&](const fs::path& at) {
        EXPECT_EQ(Read(at / "one.txt"), "one");
        EXPECT_EQ(Read(at / "deep" / "er" / "two.txt"), "two");
        EXPECT_EQ(fs::read_symlink(at / "link"), "deep/er/two.txt");
        EXPECT_EQ(fs::read_symlink(at / "link out"), f.dir.path() / "outside.txt");
        EXPECT_EQ(fs::read_symlink(at / "broken link"), "nowhere");
        EXPECT_TRUE(fs::is_directory(at / "empty"));
        EXPECT_EQ(Modified(at / "deep").tv_sec, 1'500'000'000);
        EXPECT_EQ(Entries(at), 6u);
    };
    fs::create_directories(f.other / "Album.2026");   // the name is taken
    const auto out = f.Move(album, f.other);
    ASSERT_TRUE(out.ok) << Narrow(out.error);
    EXPECT_EQ(Narrow(out.destination), (f.other / "Album.2026 (2)").string());   // a folder has no extension
    EXPECT_FALSE(fs::exists(album));
    check(f.other / "Album.2026 (2)");
    EXPECT_EQ(Entries(f.other), 2u);
    EXPECT_EQ(Read(f.dir.path() / "outside.txt"), "outside") << "what a link points to never moves";

    const auto report = UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    check(album);
    EXPECT_EQ(Entries(f.other), 1u);
}

// Anything that can't be moved whole stays whole, with nothing left where it was going.
TEST(LinuxMove, WhatCantBeMovedWholeStaysWhole)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const auto expectWhole = [&](const fs::path& from) {
        const auto out = f.Move(from, f.other);
        EXPECT_FALSE(out.ok);
        EXPECT_FALSE(out.error.empty());
        EXPECT_EQ(Entries(f.other), 0u);
    };

    const auto pipes = f.dir.path() / "pipes";
    Put(pipes / "a.txt", "a");
    ASSERT_EQ(mkfifo((pipes / "z pipe").c_str(), 0600), 0);
    expectWhole(pipes);
    EXPECT_EQ(Read(pipes / "a.txt"), "a");
    EXPECT_EQ(Entries(pipes), 2u);

}

// The same for what its permissions keep in place.
TEST(LinuxMove, WhatMayNotBeReadOrRemovedStaysWhole)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    if (geteuid() == 0)
        GTEST_SKIP() << "root may read and remove anything";
    const auto expectWhole = [&](const fs::path& from) {
        const auto out = f.Move(from, f.other);
        EXPECT_FALSE(out.ok);
        EXPECT_FALSE(out.error.empty());
        EXPECT_EQ(Entries(f.other), 0u);
    };
    const auto secret = f.dir.path() / "secret";
    Put(secret / "a.txt", "a");
    Put(secret / "z.txt", "unreadable");
    fs::permissions(secret / "z.txt", fs::perms(0000));
    expectWhole(secret);
    EXPECT_EQ(Read(secret / "a.txt"), "a");
    EXPECT_EQ(Entries(secret), 2u);

    // What is in a read-only folder can be copied, but not taken out of it.
    const auto archive = f.dir.path() / "archive";
    Put(archive / "a.txt", "a");
    fs::permissions(archive, fs::perms(0500));
    expectWhole(archive);
    expectWhole(archive / "a.txt");
    EXPECT_EQ(Read(archive / "a.txt"), "a");
    fs::permissions(archive, fs::perms(0700));

    // Nor can anything be put into one.
    fs::permissions(f.other, fs::perms(0500));
    const auto a = f.dir.path() / "a.txt";
    Put(a, "a");
    expectWhole(a);
    EXPECT_EQ(Read(a), "a");
    fs::permissions(f.other, fs::perms(0700));
}

TEST(LinuxMove, ALinkIsMovedNotWhatItPointsTo)
{
    Fixture f;
    const auto target = f.dir.path() / "target", real = f.dir.path() / "real.txt", link = f.dir.path() / "link.txt";
    fs::create_directories(target);
    Put(real, "real");
    fs::create_symlink(real, link);
    const auto out = f.Move(link, target);
    ASSERT_TRUE(out.ok) << Narrow(out.error);
    EXPECT_EQ(fs::read_symlink(target / "link.txt"), real);
    EXPECT_EQ(Read(real), "real");

    // The folder by another way: a link to it is the folder the file is in already.
    fs::create_directory_symlink(target, f.dir.path() / "shortcut");
    EXPECT_TRUE(f.Move(target / "link.txt", f.dir.path() / "shortcut").skipped);
    EXPECT_TRUE(f.Move(f.dir.path() / "shortcut" / "link.txt", target).skipped);
    // And a folder isn't moved into itself that way round either.
    fs::create_directories(target / "sub");
    fs::create_directory_symlink(target / "sub", f.dir.path() / "way in");
    EXPECT_FALSE(f.Move(target, f.dir.path() / "way in").ok);
    EXPECT_TRUE(fs::is_directory(target / "sub"));
}

TEST(LinuxMove, NamesWindowsWouldntHave)
{
    Fixture f;
    EXPECT_EQ(rename::NameProblem(L"Screenshot at 10:30.png"), L"");
    EXPECT_EQ(rename::NameProblem(L"con.txt"), L"");
    EXPECT_EQ(rename::NameProblem(L"what? <yes>. "), L"");
    EXPECT_FALSE(rename::NameProblem(std::wstring(128, L'\u00e9')).empty());   // 256 bytes
    EXPECT_EQ(rename::NameProblem(std::wstring(127, L'\u00e9')), L"");

    // "a.txt" and "A.txt" are two files: one can't take the other's name.
    const auto lower = f.dir.path() / "a.txt", upper = f.dir.path() / "A.txt";
    Put(lower, "lower");
    Put(upper, "upper");
    rename::Pattern p;
    p.find = L"a";
    p.replace = L"A";
    p.matchCase = true;
    const auto plan = rename::MakePlan(p, { { lower.wstring() } });
    EXPECT_FALSE(plan.CanRun());
    int64_t runId = 0;
    const auto outcomes = RenameItems(f.recipes.Get("rename"), { { lower.wstring(), upper.wstring() } }, f.history.get(), runId);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    EXPECT_EQ(Read(f.dir.path() / "A (2).txt"), "lower");
    EXPECT_EQ(Read(upper), "upper");
}

// Two names of one file are two items: renaming one to the other's name must not drop either.
TEST(LinuxMove, HardLinksKeepBothTheirNames)
{
    Fixture f;
    const auto one = f.dir.path() / "one.txt", two = f.dir.path() / "two.txt";
    Put(one, "linked");
    fs::create_hard_link(one, two);
    int64_t runId = 0;
    const auto outcomes = RenameItems(f.recipes.Get("rename"), { { one.wstring(), two.wstring() } }, f.history.get(), runId);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    EXPECT_EQ(Narrow(outcomes[0].destination), (f.dir.path() / "two (2).txt").string());
    EXPECT_EQ(Read(two), "linked");
    EXPECT_EQ(Read(f.dir.path() / "two (2).txt"), "linked");
    EXPECT_FALSE(fs::exists(one));
}

// A name as long as names may be still moves: the staging name is not made from it.
TEST(LinuxMove, TheLongestNamesMove)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const std::string name = std::string(251, 'n') + ".txt";
    Put(f.dir.path() / name, "long");
    const auto out = f.Move(f.dir.path() / name, f.other);
    ASSERT_TRUE(out.ok) << Narrow(out.error);
    EXPECT_EQ(Read(f.other / name), "long");
}

// With copies going to a ShiftDrop folder, moving and undoing make no such folder.
TEST(LinuxMove, TheOutputNamingIsNotForMoves)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const NamingScope naming(OutputNaming::Subfolder);
    const auto a = f.dir.path() / "home" / "a.txt";
    Put(a, "a");
    ASSERT_TRUE(f.Move(a, f.other).ok);
    EXPECT_EQ(Entries(f.other), 1u);
    ASSERT_TRUE(UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr).ok);
    EXPECT_EQ(Entries(a.parent_path()), 1u);
    EXPECT_EQ(Read(a), "a");
}

// Changed or added to after it was copied: that stays where it is, and the copy is there in full.
TEST(LinuxMove, WhatChangedMeanwhileStaysToo)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const auto album = f.dir.path() / "album", quiet = f.dir.path() / "quiet.txt";
    Put(album / "a.txt", "a");
    Put(album / "b.txt", "b");
    Put(album / "sub" / "c.txt", "c");
    Put(quiet, "quiet");
    platform::ItemMover mover;
    ASSERT_EQ(mover.Move(album.wstring(), (f.other / "album").wstring()).hr, S_OK);
    ASSERT_EQ(mover.Move(quiet.wstring(), (f.other / "quiet.txt").wstring()).hr, S_OK);
    EXPECT_EQ(Read(album / "a.txt"), "a") << "the originals are there until it is all written out";
    Put(album / "a.txt", "a, and a line more");
    Put(album / "sub" / "new.txt", "new");

    const auto stayed = mover.Finish();
    ASSERT_EQ(stayed.size(), 1u);
    EXPECT_EQ(stayed[0].from, album.wstring());
    EXPECT_TRUE(stayed[0].error.ends_with(L"changed while it was moved")) << Narrow(stayed[0].error);
    EXPECT_EQ(Read(album / "a.txt"), "a, and a line more");
    EXPECT_EQ(Read(album / "sub" / "new.txt"), "new");
    EXPECT_FALSE(fs::exists(album / "b.txt"));
    EXPECT_FALSE(fs::exists(album / "sub" / "c.txt"));
    for (const auto& [name, text] : { std::pair{ "a.txt", "a" }, { "b.txt", "b" }, { "sub/c.txt", "c" } })
        EXPECT_EQ(Read(f.other / "album" / name), text);
    EXPECT_FALSE(fs::exists(quiet));
    EXPECT_EQ(Read(f.other / "quiet.txt"), "quiet");
    EXPECT_TRUE(mover.Finish().empty());
}

// To another drive the originals go last, so the same item again would still be there to copy.
TEST(LinuxMove, AnItemGivenTwiceIsCopiedOnce)
{
    Fixture f;
    if (f.other.empty())
        GTEST_SKIP() << "no second filesystem";
    const auto a = f.dir.path() / "a.txt", album = f.dir.path() / "album", one = album / "one.txt";
    Put(a, "a");
    Put(one, "one");
    Put(album / "two.txt", "two");
    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { a.wstring(), a.wstring(), one.wstring(), album.wstring(), (album / "two.txt").wstring() },
                                       f.other.wstring(), f.history.get(), runId);
    std::string ok;
    for (const auto& o : outcomes)
        ok += o.ok ? '1' : '0';
    EXPECT_EQ(ok, "10110");
    EXPECT_EQ(Entries(f.other), 3u);
    EXPECT_EQ(Read(f.other / "one.txt"), "one");
    EXPECT_EQ(Entries(f.other / "album"), 1u);
    EXPECT_FALSE(fs::exists(album));
}

TEST(LinuxMove, ASlashAtTheEndIsStillTheFolder)
{
    Fixture f;
    const auto album = f.dir.path() / "album", target = f.dir.path() / "target";
    Put(album / "a.txt", "a");
    fs::create_directories(target);
    int64_t runId = 0;
    const auto out = MoveToFolder(f.recipes.Get("move"), { album.wstring() + L"/" }, target.wstring() + L"/", f.history.get(), runId).at(0);
    ASSERT_TRUE(out.ok) << Narrow(out.error);
    EXPECT_EQ(Read(target / "album" / "a.txt"), "a");
    const auto report = UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(Read(album / "a.txt"), "a");
    EXPECT_EQ(Entries(target), 0u);
}

// On a drive that ignores case, as USB sticks do (FAT, exFAT). SHIFTDROP_CASEFOLD_DIR is a folder on one:
// a tmpfs mounted with "casefold", and "chattr +F" on the folder, will do.
TEST(LinuxMove, OnADriveThatIgnoresCase)
{
    const char* given = std::getenv("SHIFTDROP_CASEFOLD_DIR");
    if (!given || !*given)
        GTEST_SKIP() << "SHIFTDROP_CASEFOLD_DIR is not set";
    Fixture f;
    const auto drive = fs::path(given) / "test";
    fs::remove_all(drive);
    const auto names = [](const fs::path& folder) {
        std::set<std::string> all;
        for (const auto& e : fs::directory_iterator(folder))
            all.insert(e.path().filename().string());
        return all;
    };
    Put(drive / "img.png", "img");
    Put(drive / "trip" / "a.txt", "a");
    ASSERT_TRUE(fs::exists(drive / "IMG.PNG")) << "this drive tells case apart";

    // Only the case changes: it really does.
    rename::Pattern p;
    p.find = L"img";
    p.replace = L"IMG";
    p.matchCase = true;
    EXPECT_TRUE(rename::MakePlan(p, { { (drive / "img.png").wstring() } }).CanRun());
    int64_t runId = 0;
    const auto outcomes = RenameItems(f.recipes.Get("rename"), { { (drive / "img.png").wstring(), (drive / "IMG.png").wstring() }, { (drive / "trip").wstring(), (drive / "Trip").wstring() } },
                                      f.history.get(), runId);
    EXPECT_TRUE(outcomes[0].ok && outcomes[1].ok);
    EXPECT_EQ(names(drive), (std::set<std::string>{ "IMG.png", "Trip" }));
    EXPECT_EQ(Read(drive / "Trip" / "a.txt"), "a");
    ASSERT_TRUE(UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr).ok);
    EXPECT_EQ(names(drive), (std::set<std::string>{ "img.png", "trip" }));

    // Two names that are one there: the folder can't go, and is copied once, not under name after name.
    const auto source = f.dir.path() / "source";
    Put(source / "Makefile", "1");
    Put(source / "makefile", "2");
    const auto out = f.Move(source, drive);
    EXPECT_FALSE(out.ok);
    EXPECT_EQ(Narrow(out.error), "two names in it are the same one on that drive");
    EXPECT_EQ(names(drive), (std::set<std::string>{ "img.png", "trip" }));
    EXPECT_EQ(Entries(source), 2u);
    // A taken name is taken in any case.
    const auto shout = f.dir.path() / "IMG.PNG";
    Put(shout, "other");
    EXPECT_EQ(Narrow(f.Move(shout, drive).destination), (drive / "IMG (2).PNG").string());
    EXPECT_EQ(Read(drive / "img.png"), "img");
    fs::remove_all(drive);
}
