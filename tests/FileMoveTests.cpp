// Move to folder and Rename (FileMove.h), and undoing them, on every platform. What only Linux does
// itself (other drives, links, permissions) is in tests/platform/linux/LinuxMoveTests.cpp.
#include "FileMove.h"
#include "PathUtil.h"
#include "TestUtil.h"
#include "Undo.h"
#include "Utf.h"

#include <filesystem>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::unique_ptr<HistoryStore> history = OpenStore(dir);
    };

    std::wstring In(const std::wstring& folder, const char* name)
    {
        return (std::filesystem::path(folder) / std::filesystem::path(name).make_preferred()).wstring();
    }
}

TEST(Move, MovesRenamesOnCollisionAndUndoes)
{
    Fixture f;
    const auto target = f.dir / L"target";
    std::filesystem::create_directories(target);
    const auto a = f.dir / L"a.txt";
    const auto folder = f.dir / L"folder";
    WriteText(a, "mine");
    std::filesystem::create_directories(folder);
    WriteText(In(folder, "inside.txt"), "x");
    WriteText(In(target, "a.txt"), "already there");

    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { a, folder }, target, f.history.get(), runId);
    ASSERT_EQ(outcomes.size(), 2u);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    ASSERT_TRUE(outcomes[1].ok) << Narrow(outcomes[1].error);
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_EQ(ReadAll(In(target, "a.txt")), "already there");          // never overwritten
    EXPECT_NE(outcomes[0].destination, In(target, "a.txt"));            // renamed instead
    EXPECT_EQ(ReadAll(outcomes[0].destination), "mine");
    EXPECT_TRUE(std::filesystem::exists(In(target, "folder/inside.txt")));

    const auto run = f.history->RecentRuns(1)[0];
    EXPECT_TRUE(IsMoveRun(run));
    const auto report = UndoRun(*f.history, run, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.movedBack, 2);
    EXPECT_EQ(ReadAll(a), "mine");
    EXPECT_TRUE(std::filesystem::exists(In(folder, "inside.txt")));
    EXPECT_EQ(ReadAll(In(target, "a.txt")), "already there");
}

TEST(Move, SkipsItemsAlreadyThereAndRefusesFolderIntoItself)
{
    Fixture f;
    const auto a = f.dir / L"a.txt";
    const auto folder = f.dir / L"folder";
    WriteText(a, "x");
    std::filesystem::create_directories(In(folder, "sub"));
    int64_t runId = 0;
    auto outcomes = MoveToFolder(f.recipes.Get("move"), { a }, f.dir.path().wstring(), f.history.get(), runId);
    EXPECT_TRUE(outcomes[0].skipped);
    outcomes = MoveToFolder(f.recipes.Get("move"), { folder }, In(folder, "sub"), f.history.get(), runId);
    EXPECT_FALSE(outcomes[0].ok);
    EXPECT_TRUE(std::filesystem::exists(folder));
}

// An item given twice, and one in a folder that is given too: each is moved once, and that is a move
// that worked, with its undo.
TEST(Move, AnItemGivenTwiceMovesOnce)
{
    Fixture f;
    const auto target = f.dir / L"target", a = f.dir / L"a.txt", folder = f.dir / L"folder";
    std::filesystem::create_directories(target);
    std::filesystem::create_directories(folder);
    WriteText(a, "mine");
    WriteText(In(folder, "inside.txt"), "x");
    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { a, a, folder, In(folder, "inside.txt") }, target, f.history.get(), runId);
    ASSERT_EQ(outcomes.size(), 4u);
    EXPECT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    EXPECT_TRUE(outcomes[2].ok) << Narrow(outcomes[2].error);
    EXPECT_EQ(ReadAll(In(target, "a.txt")), "mine");
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_FALSE(std::filesystem::exists(folder));
    EXPECT_FALSE(std::filesystem::exists(In(target, "a (2).txt")));
    const auto items = f.history->Items(runId);
    ASSERT_EQ(items.size(), 4u);
    EXPECT_EQ(items[0].status, status::Done);
    EXPECT_EQ(items[0].output, outcomes[0].destination);
    EXPECT_EQ(FileName(items[0].output), L"a.txt");   // not the whole path: Windows gives it without 8.3 names
}

TEST(Move, UndoRefusedWhenOriginalPlaceIsTaken)
{
    Fixture f;
    const auto target = f.dir / L"target";
    std::filesystem::create_directories(target);
    const auto a = f.dir / L"a.txt";
    WriteText(a, "mine");
    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { a }, target, f.history.get(), runId);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    WriteText(a, "a new file with the old name");
    const auto report = UndoRun(*f.history, f.history->RecentRuns(1)[0], nullptr);
    EXPECT_FALSE(report.ok);
    EXPECT_EQ(report.occupied.size(), 1u);
    EXPECT_EQ(ReadAll(a), "a new file with the old name");
    EXPECT_EQ(ReadAll(outcomes[0].destination), "mine");
}

TEST(RenameFiles, RenamesAndUndoes)
{
    TempDir dir;
    std::wstring dbError;
    auto history = HistoryStore::Open(dir / L"history.db", dbError);
    ASSERT_TRUE(history) << Narrow(dbError);
    Recipes recipes{ dir };
    const Recipe& recipe = recipes.Get("rename");
    EXPECT_TRUE(recipe.IsFileAction());

    const auto a = dir / L"a.txt", b = dir / L"b.txt";
    WriteText(a, "first");
    WriteText(b, "second");
    const std::vector<Rename> renames{ { a, dir / L"note 1.txt" }, { b, dir / L"note 2.txt" } };
    int64_t runId = 0;
    const auto outcomes = RenameItems(recipe, renames, history.get(), runId);
    ASSERT_EQ(outcomes.size(), 2u);
    EXPECT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    EXPECT_TRUE(outcomes[1].ok) << Narrow(outcomes[1].error);
    EXPECT_EQ(ReadAll(dir / L"note 1.txt"), "first");
    EXPECT_EQ(ReadAll(dir / L"note 2.txt"), "second");
    EXPECT_FALSE(std::filesystem::exists(a));

    const auto run = history->RecentRuns(1)[0];
    EXPECT_TRUE(IsRenameRun(run));
    EXPECT_FALSE(IsMoveRun(run));
    const auto report = UndoRun(*history, run, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.movedBack, 2);
    EXPECT_EQ(ReadAll(a), "first");
    EXPECT_EQ(ReadAll(b), "second");
    EXPECT_FALSE(std::filesystem::exists(dir / L"note 1.txt"));
}

TEST(RenameFiles, NeverReplacesAndKeepsToItsFolder)
{
    Fixture f;
    const auto a = f.dir / L"a.txt", b = f.dir / L"b.txt", taken = f.dir / L"taken.txt", sub = f.dir / L"sub";
    WriteText(a, "a");
    WriteText(b, "b");
    WriteText(taken, "someone else's");
    std::filesystem::create_directories(sub);
    int64_t runId = 0;
    // Taken since the names were checked, a name in another folder, and the name it has.
    const auto outcomes = RenameItems(f.recipes.Get("rename"), { { a, taken }, { b, In(sub, "b.txt") }, { taken, taken } }, f.history.get(), runId);
    ASSERT_EQ(outcomes.size(), 3u);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    EXPECT_NE(outcomes[0].destination, taken);
    EXPECT_EQ(ReadAll(outcomes[0].destination), "a");
    EXPECT_EQ(ReadAll(taken), "someone else's");
    EXPECT_FALSE(outcomes[1].ok);
    EXPECT_EQ(ReadAll(b), "b");
    EXPECT_TRUE(outcomes[2].skipped);
}

TEST(Move, WhatIsGoneSaysSoAndTheRestStillMoves)
{
    Fixture f;
    const auto target = f.dir / L"target", a = f.dir / L"a.txt", gone = f.dir / L"gone.txt";
    std::filesystem::create_directories(target);
    WriteText(a, "mine");
    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { gone, a }, target, f.history.get(), runId);
    ASSERT_EQ(outcomes.size(), 2u);
    EXPECT_FALSE(outcomes[0].ok);
    EXPECT_FALSE(outcomes[0].error.empty());
    EXPECT_TRUE(outcomes[1].ok) << Narrow(outcomes[1].error);
    EXPECT_EQ(ReadAll(In(target, "a.txt")), "mine");
    const auto items = f.history->Items(runId);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].status, status::Failed);
    EXPECT_EQ(items[1].status, status::Done);
    EXPECT_EQ(items[1].output, outcomes[1].destination);
}
