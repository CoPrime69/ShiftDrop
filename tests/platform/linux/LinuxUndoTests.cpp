// Undo on Linux (src/Undo.cpp, with platform/linux/RecycleBin.cpp): outputs go to the freedesktop.org
// Trash, moved and renamed items go back, and nothing is ever replaced. The test program's HOME is a
// throwaway folder (LinuxTestMain.cpp), so the Trash here is never the user's.
#include "FileIo.h"
#include "PathUtil.h"
#include "StagedOutput.h"
#include "TestUtil.h"
#include "Undo.h"
#include "platform/RecycleBin.h"

#include <cstdlib>
#include <format>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <string>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::unique_ptr<HistoryStore> history = OpenStore(dir);

        // A finished conversion of `source` with one output, as an engine records it.
        RunRecord Convert(const std::wstring& source, const std::string& bytes = "pixels")
        {
            const auto& recipe = recipes.Get("to-png");
            const auto runId = history->BeginRun(recipe, 1);
            {
                StagedOutput out(history.get(), runId, source);
                EXPECT_TRUE(out.Ready()) << Narrow(out.Error());
                EXPECT_TRUE(WriteFileBytes(out.Path(), std::string_view(bytes), WriteMode::Existing));
                EXPECT_TRUE(out.Commit(L"converted", L".png").ok);
            }
            history->FinishRun(runId);
            return history->RecentRuns(1).at(0);
        }

        // A finished Move (or Rename) run that took `from` to `to`, recorded as FileMove records one.
        RunRecord Moved(const char* recipeId, const std::wstring& from, const std::wstring& to)
        {
            const auto runId = history->BeginRun(recipes.Get(recipeId), 1);
            const auto item = history->BeginItem(runId, from, L"");
            history->FinishItem(item, status::Done, to, 0, "", L"", 1);
            history->FinishRun(runId);
            return history->RecentRuns(1).at(0);
        }
    };
}

TEST(LinuxUndo, OutputsGoToTheTrash)
{
    Fixture f;
    const auto source = f.dir / L"photo.jpg";
    WriteText(source, "jpeg");
    const auto run = f.Convert(source);
    const auto output = f.dir / L"photo (converted).png";
    ASSERT_TRUE(PathExists(output));

    const auto report = UndoRun(*f.history, run, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.recycled, 1);
    EXPECT_EQ(report.message, L"Moved 1 file(s) to the Trash.");
    EXPECT_FALSE(PathExists(output));
    EXPECT_TRUE(PathExists(source));
    // Its .trashinfo says where it came from, percent-escaped but for the slashes, so Files can put
    // it back. It is found by that line rather than by its name, which the Trash changes when it
    // already holds a file of that name.
    std::string from = "Path=";
    for (const char c : Narrow(output))
    {
        const auto u = static_cast<unsigned char>(c);
        const bool plain = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') ||
                           std::string_view("/-._~").find(c) != std::string_view::npos;
        from += plain ? std::string(1, c) : std::format("%{:02X}", u);
    }
    EXPECT_NE(from.find("/photo%20%28converted%29.png"), std::string::npos) << from;
    const std::filesystem::path trash = std::filesystem::path(std::getenv("XDG_DATA_HOME")) / "Trash";
    std::filesystem::path trashed;
    for (const auto& entry : std::filesystem::directory_iterator(trash / "info"))
        if (ReadAll(entry.path().wstring()).find(from + "\n") != std::string::npos)
            trashed = trash / "files" / entry.path().stem();   // info/<name>.trashinfo describes files/<name>
    ASSERT_FALSE(trashed.empty()) << "no .trashinfo has " << from;
    EXPECT_EQ(ReadAll(trashed.wstring()), "pixels");
    EXPECT_EQ(f.history->Items(run.id).at(0).status, std::string(status::Undone));
}

TEST(LinuxUndo, AnOutputChangedSinceIsNotTouched)
{
    Fixture f;
    const auto source = f.dir / L"photo.jpg";
    WriteText(source, "jpeg");
    const auto run = f.Convert(source);
    const auto output = f.dir / L"photo (converted).png";
    WriteText(output, "edited by hand");
    const auto report = UndoRun(*f.history, run, nullptr);
    EXPECT_FALSE(report.ok);
    ASSERT_EQ(report.modified.size(), 1u);
    EXPECT_EQ(ReadAll(output), "edited by hand");
}

TEST(LinuxUndo, MovesAndRenamesGoBack)
{
    Fixture f;
    // A move into another folder, whose original folder has been deleted since.
    const auto original = (f.dir.path() / "inbox" / "report.pdf").wstring();
    const auto moved = f.dir / L"report.pdf";
    WriteText(moved, "report");
    const auto move = f.Moved("move", original, moved);
    auto report = UndoRun(*f.history, move, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.movedBack, 1);
    EXPECT_EQ(ReadAll(original), "report");
    EXPECT_FALSE(PathExists(moved));

    // A rename in place.
    const auto renamed = f.dir / L"2026 report.pdf";
    const auto old = f.dir / L"report draft.pdf";
    WriteText(renamed, "draft");
    report = UndoRun(*f.history, f.Moved("rename", old, renamed), nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(ReadAll(old), "draft");
    EXPECT_FALSE(PathExists(renamed));
}

TEST(LinuxUndo, PuttingBackNeverReplacesAnything)
{
    Fixture f;
    const auto original = f.dir / L"a.txt";
    const auto moved = (f.dir.path() / "b.txt").wstring();
    WriteText(moved, "moved");
    WriteText(original, "new file in the old place");
    const auto report = UndoRun(*f.history, f.Moved("move", original, moved), nullptr);
    EXPECT_FALSE(report.ok);
    EXPECT_EQ(report.occupied.size(), 1u);
    EXPECT_EQ(ReadAll(original), "new file in the old place");
    EXPECT_EQ(ReadAll(moved), "moved");

    // Taken between the check and the move: the seam itself refuses.
    std::filesystem::remove(std::filesystem::path(original));
    WriteText(original, "taken at the last moment");
    std::vector<platform::PutBack> back{ { moved, original } };
    std::vector<std::wstring> alsoThere;
    EXPECT_TRUE(FAILED(platform::PutItemsBack(back, false, nullptr, alsoThere)));
    EXPECT_EQ(ReadAll(original), "taken at the last moment");
    EXPECT_EQ(ReadAll(moved), "moved");
}

TEST(LinuxUndo, PuttingBackAcrossFilesystems)
{
    // /dev/shm is its own filesystem (tmpfs) on Fedora and in CI's container: a rename from there
    // to the test folder fails with EXDEV, so the item is copied and the original removed.
    std::error_code ec;
    const auto other = std::filesystem::path("/dev/shm") / std::format("sdtest-{}-across", getpid());
    std::filesystem::create_directories(other, ec);
    struct stat a{}, b{};
    Fixture f;
    if (ec || stat(other.c_str(), &a) != 0 || stat(f.dir.path().c_str(), &b) != 0 || a.st_dev == b.st_dev)
        GTEST_SKIP() << "no second filesystem at /dev/shm";

    const auto moved = (other / "report.pdf").wstring();
    const auto original = f.dir / L"report.pdf";
    WriteText(moved, "report");
    std::vector<platform::PutBack> back{ { moved, original } };
    std::vector<std::wstring> alsoThere;
    ASSERT_TRUE(SUCCEEDED(platform::PutItemsBack(back, false, nullptr, alsoThere)));
    EXPECT_EQ(ReadAll(original), "report");
    EXPECT_FALSE(PathExists(moved));
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);

    // The name taken meanwhile: the copy made on the way is removed, and the item stays where it is.
    WriteText(moved, "moved again");
    WriteText(f.dir / L"taken.pdf", "someone else's");
    back = { { moved, f.dir / L"taken.pdf" } };
    EXPECT_TRUE(FAILED(platform::PutItemsBack(back, false, nullptr, alsoThere)));
    EXPECT_EQ(ReadAll(f.dir / L"taken.pdf"), "someone else's");
    EXPECT_EQ(ReadAll(moved), "moved again");
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
    std::filesystem::remove_all(other, ec);
}
