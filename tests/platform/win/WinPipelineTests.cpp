// The pipeline tests that need Windows: Move to folder, through the shell's IFileOperation
// (FileMove.h), and undoing it. The others are in tests/PipelineTests.cpp, on every platform.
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
    WriteText(folder + L"\\inside.txt", "x");
    WriteText(target + L"\\a.txt", "already there");

    int64_t runId = 0;
    const auto outcomes = MoveToFolder(f.recipes.Get("move"), { a, folder }, target, f.history.get(), runId);
    ASSERT_EQ(outcomes.size(), 2u);
    ASSERT_TRUE(outcomes[0].ok) << Narrow(outcomes[0].error);
    ASSERT_TRUE(outcomes[1].ok) << Narrow(outcomes[1].error);
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_EQ(ReadAll(target + L"\\a.txt"), "already there");          // never overwritten
    EXPECT_NE(outcomes[0].destination, target + L"\\a.txt");            // renamed instead
    EXPECT_EQ(ReadAll(outcomes[0].destination), "mine");
    EXPECT_TRUE(std::filesystem::exists(target + L"\\folder\\inside.txt"));

    const auto run = f.history->RecentRuns(1)[0];
    EXPECT_TRUE(IsMoveRun(run));
    const auto report = UndoRun(*f.history, run, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.movedBack, 2);
    EXPECT_EQ(ReadAll(a), "mine");
    EXPECT_TRUE(std::filesystem::exists(folder + L"\\inside.txt"));
    EXPECT_EQ(ReadAll(target + L"\\a.txt"), "already there");
}

TEST(Move, SkipsItemsAlreadyThereAndRefusesFolderIntoItself)
{
    Fixture f;
    const auto a = f.dir / L"a.txt";
    const auto folder = f.dir / L"folder";
    WriteText(a, "x");
    std::filesystem::create_directories(folder + L"\\sub");
    int64_t runId = 0;
    auto outcomes = MoveToFolder(f.recipes.Get("move"), { a }, f.dir.path().wstring(), f.history.get(), runId);
    EXPECT_TRUE(outcomes[0].skipped);
    outcomes = MoveToFolder(f.recipes.Get("move"), { folder }, folder + L"\\sub", f.history.get(), runId);
    EXPECT_FALSE(outcomes[0].ok);
    EXPECT_TRUE(std::filesystem::exists(folder));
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
