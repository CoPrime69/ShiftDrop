#include "HistoryStore.h"
#include "HistoryView.h"
#include "PathUtil.h"
#include "TestUtil.h"
#include "Utf.h"

#include <algorithm>
#include <chrono>

using namespace sd;
using namespace sd::test;

TEST(History, RunStatusFollowsItems)
{
    TempDir dir;
    Recipes recipes(dir);
    auto history = OpenStore(dir);
    ASSERT_TRUE(history);

    const auto& png = recipes.Get("to-png");
    const auto all = history->BeginRun(png, 2);
    history->FinishItem(history->BeginItem(all, L"C:\\a.jpg", L""), status::Done, L"C:\\a (converted).png", 10, "ab", L"", 5);
    history->FinishItem(history->BeginItem(all, L"C:\\b.jpg", L""), status::Done, L"C:\\b (converted).png", 20, "cd", L"", 5);
    history->FinishRun(all);

    const auto some = history->BeginRun(png, 2);
    history->FinishItem(history->BeginItem(some, L"C:\\c.jpg", L""), status::Done, L"C:\\c (converted).png", 10, "ef", L"", 5);
    history->FinishItem(history->BeginItem(some, L"C:\\d.txt", L""), status::Failed, L"", 0, "", L"no decoder", 1);
    history->FinishRun(some);

    const auto none = history->BeginRun(png, 1);
    history->FinishItem(history->BeginItem(none, L"C:\\e.txt", L""), status::Failed, L"", 0, "", L"no decoder", 1);
    history->FinishRun(none);

    const auto runs = history->RecentRuns(10);
    ASSERT_EQ(runs.size(), 3u);
    EXPECT_EQ(runs[0].id, none);   // newest first
    EXPECT_EQ(runs[0].status, status::Failed);
    EXPECT_EQ(runs[1].status, status::Partial);
    EXPECT_EQ(runs[1].done, 1);
    EXPECT_EQ(runs[1].items, 2);
    EXPECT_EQ(runs[2].status, status::Done);
    EXPECT_EQ(runs[2].recipeId, "to-png");
    EXPECT_NE(runs[2].recipeJson.find("image.encode"), std::string::npos);   // the recipe as it ran

    const auto items = history->Items(all);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[1].output, L"C:\\b (converted).png");
    EXPECT_EQ(items[1].outputSize, 20u);
    EXPECT_EQ(items[1].outputSha256, "cd");
}

TEST(History, InterruptedItemsAreRecoveredOnce)
{
    TempDir dir;
    Recipes recipes(dir);
    int64_t run = 0;
    {
        auto history = OpenStore(dir);
        ASSERT_TRUE(history);
        run = history->BeginRun(recipes.Get("to-webp"), 1);
        history->BeginItem(run, L"C:\\a.png", L"C:\\~a.1234abcd.sdpart");   // the app "dies" here
    }
    auto history = OpenStore(dir);
    ASSERT_TRUE(history);
    const auto recovered = history->RecoverInterrupted();
    ASSERT_EQ(recovered.size(), 1u);
    EXPECT_EQ(recovered[0].staging, L"C:\\~a.1234abcd.sdpart");
    EXPECT_EQ(history->Items(run)[0].status, status::Interrupted);
    EXPECT_EQ(history->RecentRuns(1)[0].status, status::Interrupted);
    EXPECT_TRUE(history->RecoverInterrupted().empty());
}

// ---- What the History window shows (HistoryView.h) ------------------------------------------------

namespace
{
    using namespace std::chrono;

    RunRecord MakeRun(std::wstring label, std::wstring started, std::vector<std::wstring> files, const char* runStatus = status::Done)
    {
        RunRecord r;
        r.recipeLabel = std::move(label);
        r.started = std::move(started);
        r.files = std::move(files);
        r.status = runStatus;
        r.items = static_cast<int>(r.files.size());
        r.done = runStatus == std::string(status::Done) ? r.items : 0;
        return r;
    }

    constexpr year_month_day kToday{ year{ 2026 }, month{ 10 }, day{ 3 } };
}

TEST(History, SearchMatchesFileNamesAndActions)
{
    const std::vector<RunRecord> runs{
        MakeRun(L"PNG", L"2026-10-03 10:00:00", { L"Holiday 01.jpg", L"Holiday 02.jpg" }),
        MakeRun(L"Compress", L"2026-10-03 09:00:00", { L"report.pdf" }),
        MakeRun(L"Rename", L"2026-10-02 12:00:00", { L"notes.txt" }),
    };
    const auto find = [&](std::wstring search) {
        history::Filter f;
        f.search = std::move(search);
        return history::Apply(runs, f, kToday);
    };
    EXPECT_EQ(find(L""), (std::vector<size_t>{ 0, 1, 2 }));
    EXPECT_EQ(find(L"holiday"), (std::vector<size_t>{ 0 }));      // a file's name, any case
    EXPECT_EQ(find(L"compress"), (std::vector<size_t>{ 1 }));     // the action
    EXPECT_EQ(find(L"  png  HOLIDAY "), (std::vector<size_t>{ 0 }));   // every word, anywhere
    EXPECT_EQ(find(L"png report"), (std::vector<size_t>{}));      // no run has both
    EXPECT_EQ(find(L".txt"), (std::vector<size_t>{ 2 }));
    EXPECT_EQ(find(L"Trips"), (std::vector<size_t>{}));           // folders are not searched
}

TEST(History, FiltersByActionAndPeriod)
{
    const std::vector<RunRecord> runs{
        MakeRun(L"PNG", L"2026-10-03 00:00:00", { L"a.jpg" }),   // today, at midnight
        MakeRun(L"WebP", L"2026-10-02 23:59:59", { L"b.jpg" }),  // yesterday
        MakeRun(L"PNG", L"2026-09-27 08:00:00", { L"c.jpg" }),   // six days ago: still in the last 7 days
        MakeRun(L"PNG", L"2026-09-26 23:59:59", { L"d.jpg" }),   // seven days ago: not
    };
    // The periods start at midnight, across a month's end too.
    EXPECT_EQ(history::PeriodStart(history::Period::All, kToday), L"");
    EXPECT_EQ(history::PeriodStart(history::Period::Today, kToday), L"2026-10-03 00:00:00");
    EXPECT_EQ(history::PeriodStart(history::Period::Week, kToday), L"2026-09-27 00:00:00");
    EXPECT_EQ(history::PeriodStart(history::Period::Week, year_month_day{ year{ 2027 }, month{ 1 }, day{ 2 } }), L"2026-12-27 00:00:00");

    history::Filter f;
    f.period = history::Period::Today;
    EXPECT_EQ(history::Apply(runs, f, kToday), (std::vector<size_t>{ 0 }));
    f.period = history::Period::Week;
    EXPECT_EQ(history::Apply(runs, f, kToday), (std::vector<size_t>{ 0, 1, 2 }));
    f.period = history::Period::All;
    EXPECT_EQ(history::Apply(runs, f, kToday).size(), 4u);

    f.action = L"PNG";
    EXPECT_EQ(history::Apply(runs, f, kToday), (std::vector<size_t>{ 0, 2, 3 }));
    f.period = history::Period::Week;
    f.search = L"c.jpg";
    EXPECT_EQ(history::Apply(runs, f, kToday), (std::vector<size_t>{ 2 }));   // all three together

    // The Action filter's choices: each action once, by name.
    EXPECT_EQ(history::Actions(runs), (std::vector<std::wstring>{ L"PNG", L"WebP" }));
}

TEST(History, RowsShowUndoneAndFailed)
{
    const auto state = [](const char* s) { return history::StateOf(MakeRun(L"PNG", L"2026-10-03 10:00:00", { L"a.jpg" }, s)); };
    EXPECT_EQ(state(status::Done).text, L"Done");
    EXPECT_EQ(state(status::Done).tone, history::Tone::Normal);
    EXPECT_EQ(state(status::Undone).text, L"Undone");
    EXPECT_EQ(state(status::Undone).tone, history::Tone::Muted);
    EXPECT_EQ(state(status::Failed).text, L"Failed");
    EXPECT_EQ(state(status::Failed).tone, history::Tone::Problem);
    EXPECT_EQ(state(status::Interrupted).tone, history::Tone::Problem);
    EXPECT_EQ(state(status::Partial).text, L"Partly done");
    EXPECT_EQ(state(status::Running).text, L"Running");

    // Undo only for a run that made something and was not undone yet.
    auto partial = MakeRun(L"PNG", L"2026-10-03 10:00:00", { L"a.jpg", L"b.txt" }, status::Partial);
    partial.done = 1;
    EXPECT_TRUE(history::CanUndo(partial));
    EXPECT_TRUE(history::CanUndo(MakeRun(L"PNG", L"", { L"a.jpg" }, status::Done)));
    EXPECT_FALSE(history::CanUndo(MakeRun(L"PNG", L"", { L"a.jpg" }, status::Undone)));
    EXPECT_FALSE(history::CanUndo(MakeRun(L"PNG", L"", { L"a.jpg" }, status::Failed)));
}

TEST(History, ClearEmptiesTheListAndLeavesFilesAlone)
{
    TempDir dir;
    Recipes recipes(dir);
    auto history = OpenStore(dir);
    ASSERT_TRUE(history);
    const auto& png = recipes.Get("to-png");

    // A finished run whose output is on disk, a failed one, an undone one, and one still going.
    const auto output = dir / L"a (converted).png";
    WriteText(output, "png");
    const auto done = history->BeginRun(png, 1);
    history->FinishItem(history->BeginItem(done, dir / L"a.jpg", L""), status::Done, output, 3, "x", L"", 1);
    history->FinishRun(done);
    const auto failed = history->BeginRun(png, 1);
    history->FinishItem(history->BeginItem(failed, dir / L"b.txt", L""), status::Failed, L"", 0, "", L"no decoder", 1);
    history->FinishRun(failed);
    const auto undone = history->BeginRun(png, 1);
    history->FinishItem(history->BeginItem(undone, dir / L"c.jpg", L""), status::Done, dir / L"c (converted).png", 3, "y", L"", 1);
    history->FinishRun(undone);
    history->SetRunStatus(undone, status::Undone);
    const auto running = history->BeginRun(png, 1);
    history->BeginItem(running, dir / L"d.jpg", dir / L"~d.1234abcd.sdpart");

    EXPECT_EQ(history->Clear(), 3);
    const auto runs = history->RecentRuns(10);
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs[0].id, running);                    // still going: kept for crash recovery
    EXPECT_TRUE(history->Items(done).empty());         // the items went with their runs
    EXPECT_TRUE(PathExists(output));                   // no file is touched
    EXPECT_EQ(history->RecoverInterrupted().size(), 1u);   // the staging file can still be cleaned up

    // New runs are recorded as before, and a second clear finds the rest.
    const auto after = history->BeginRun(png, 1);
    history->FinishItem(history->BeginItem(after, dir / L"e.jpg", L""), status::Done, dir / L"e (converted).png", 3, "z", L"", 1);
    history->FinishRun(after);
    EXPECT_EQ(history->RecentRuns(10).front().id, after);
    EXPECT_EQ(history->Clear(), 2);   // the interrupted run is finished now, and the new one
    EXPECT_TRUE(history->RecentRuns(10).empty());
    EXPECT_EQ(history->Clear(), 0);
}

// A row's lines: the file it ran on, and when, said the way people say it.
TEST(History, RowsSayTheFileAndWhen)
{
    RunRecord run;
    run.recipeLabel = L"Convert to WebP";
    EXPECT_EQ(history::FilesText(run), L"Convert to WebP");
    run.files = { L"photo.heic" };
    EXPECT_EQ(history::FilesText(run), L"photo.heic");
    run.files = { L"photo.heic", L"b.jpg", L"c.jpg" };
    EXPECT_EQ(history::FilesText(run), L"photo.heic and 2 more");

    using namespace std::chrono;
    const history::LocalTime now{ year{ 2026 } / October / 21, 14, 30 };
    EXPECT_EQ(history::WhenText(L"2026-10-21 14:30:05", now), L"Just now");
    EXPECT_EQ(history::WhenText(L"2026-10-21 14:18:00", now), L"12 min ago");
    EXPECT_EQ(history::WhenText(L"2026-10-21 11:02:00", now), L"3 h ago");
    EXPECT_EQ(history::WhenText(L"2026-10-20 18:40:00", now), L"Yesterday 18:40");
    EXPECT_EQ(history::WhenText(L"2026-10-14 08:05:00", now), L"14 Oct 08:05");
    EXPECT_EQ(history::WhenText(L"2025-12-31 23:59:00", now), L"31 Dec 2025");
    EXPECT_EQ(history::WhenText(L"not a time", now), L"not a time");

    const auto today = year{ 2026 } / October / 21;
    EXPECT_EQ(history::DayTitle(L"2026-10-21 00:00:01", today), L"Today");
    EXPECT_EQ(history::DayTitle(L"2026-10-20 23:59:59", today), L"Yesterday");
    EXPECT_EQ(history::DayTitle(L"2026-10-14 08:05:00", today), L"Wednesday 14 October");
    EXPECT_EQ(history::DayTitle(L"2025-12-31 08:05:00", today), L"Wednesday 31 December 2025");
    EXPECT_EQ(history::DayTitle(L"", today), L"Earlier");
    history::LocalTime t;
    EXPECT_FALSE(history::ParseStarted(L"2026-02-30 10:00:00", t));
    EXPECT_TRUE(history::ParseStarted(L"2026-02-28 10:00", t));
    EXPECT_EQ(t.hour, 10);
}

// The window's own lines, the same on every platform: a row's detail, the Action filter's choices,
// the status line and what Show files shows.
TEST(History, TheWindowSaysWhatItShows)
{
    RunRecord run;
    run.recipeLabel = L"Convert to PNG";
    run.items = 1;
    run.done = 1;
    EXPECT_EQ(history::DetailText(run), L"Convert to PNG");
    run.items = 3;
    run.done = 3;
    EXPECT_EQ(history::DetailText(run), L"Convert to PNG \u00B7 3 files");
    run.done = 2;
    EXPECT_EQ(history::DetailText(run), L"Convert to PNG \u00B7 2 of 3 files");

    std::vector<RunRecord> runs(2);
    runs[0].recipeLabel = L"Reduce size";
    runs[1].recipeLabel = L"Convert to PNG";
    EXPECT_EQ(history::ActionChoices(runs, L""), (std::vector<std::wstring>{ L"Convert to PNG", L"Reduce size" }));
    EXPECT_EQ(history::ActionChoices(runs, L"Reduce size"), (std::vector<std::wstring>{ L"Convert to PNG", L"Reduce size" }));
    // Picked, then cleared: it stays, last, so the filter keeps its place.
    EXPECT_EQ(history::ActionChoices({}, L"Reduce size"), std::vector<std::wstring>{ L"Reduce size" });

    EXPECT_EQ(history::StatusText(0, 0), L"Nothing here yet: every file job shows up here.");
    EXPECT_EQ(history::StatusText(0, 5), L"No run matches the search and filters.");
    EXPECT_EQ(history::StatusText(2, 5), L"2 of 5 runs");
    EXPECT_EQ(history::StatusText(5, 5), L"");
    EXPECT_EQ(history::ClearedText(1), L"Cleared 1 run. No file was changed.");
    EXPECT_EQ(history::ClearedText(3), L"Cleared 3 runs. No file was changed.");
    EXPECT_EQ(std::size(history::kPeriodNames), 3u);   // in Period order
    EXPECT_EQ(std::wstring(history::kPeriodNames[static_cast<int>(history::Period::Week)]), L"Last 7 days");
    EXPECT_EQ(std::wstring(history::kWindowTitle), L"ShiftDrop history");
    EXPECT_TRUE(std::wstring(history::kClearText).starts_with(L"Only the list is cleared: files ShiftDrop made"));
}

TEST(History, ShowFilesShowsWhatIsStillThere)
{
    static std::vector<std::wstring> present;
    const auto exists = [](const std::wstring& p) { return std::find(present.begin(), present.end(), p) != present.end(); };
    const auto item = [](const char* status, std::wstring source, std::wstring output) {
        ItemRecord i;
        i.status = status;
        i.source = std::move(source);
        i.output = std::move(output);
        return i;
    };
    const std::vector<ItemRecord> items = { item(status::Done, L"/a/1.heic", L"/a/1.png"), item(status::Done, L"/a/2.heic", L"/a/2.png"),
                                            item(status::Failed, L"/a/3.heic", L""), item(status::Undone, L"/a/4.heic", L"/a/4.png") };
    present = { L"/a/1.png", L"/a/1.heic", L"/a/3.heic", L"/a/4.png", L"/a/4.heic" };
    // The outputs that are left; an undone item's output isn't one, even if a file has its name now.
    EXPECT_EQ(history::FilesToShow(items, exists), std::vector<std::wstring>{ L"/a/1.png" });
    // No output left: the sources that are.
    present = { L"/a/1.heic", L"/a/3.heic" };
    EXPECT_EQ(history::FilesToShow(items, exists), (std::vector<std::wstring>{ L"/a/1.heic", L"/a/3.heic" }));
    present.clear();
    EXPECT_TRUE(history::FilesToShow(items, exists).empty());
}

// The Float shelf's Recent conversions read History: the latest outputs, newest first, each once,
// without failed or undone items and without the file actions' moves and copies.
TEST(History, RecentOutputsForTheFloatShelf)
{
    TempDir dir;
    Recipes recipes(dir);
    auto history = OpenStore(dir);
    ASSERT_TRUE(history);

    const auto& png = recipes.Get("to-png");
    const auto first = history->BeginRun(png, 2);
    history->FinishItem(history->BeginItem(first, L"C:\\a.jpg", L""), status::Done, L"C:\\a (converted).png", 10, "ab", L"", 5);
    history->FinishItem(history->BeginItem(first, L"C:\\b.jpg", L""), status::Failed, L"", 0, "", L"no decoder", 1);
    history->FinishRun(first);
    const auto undone = history->BeginRun(png, 1);
    const auto undoneItem = history->BeginItem(undone, L"C:\\c.jpg", L"");
    history->FinishItem(undoneItem, status::Done, L"C:\\c (converted).png", 10, "cd", L"", 5);
    history->FinishRun(undone);
    history->SetItemStatus(undoneItem, status::Undone);
    const auto moved = history->BeginRun(recipes.Get("move"), 1);
    history->FinishItem(history->BeginItem(moved, L"C:\\d.jpg", L""), status::Done, L"D:\\d.jpg", 10, "ef", L"", 5);
    history->FinishRun(moved);
    const auto again = history->BeginRun(png, 2);
    history->FinishItem(history->BeginItem(again, L"C:\\e.jpg", L""), status::Done, L"C:\\e (converted).png", 10, "gh", L"", 5);
    history->FinishItem(history->BeginItem(again, L"C:\\a.jpg", L""), status::Done, L"C:\\a (converted).png", 10, "ab", L"", 5);
    history->FinishRun(again);

    const auto recent = history->RecentOutputs(10);
    ASSERT_EQ(recent.size(), 2u);
    EXPECT_EQ(recent[0], L"C:\\a (converted).png");   // made again last: newest, and once
    EXPECT_EQ(recent[1], L"C:\\e (converted).png");
    EXPECT_EQ(history->RecentOutputs(1).size(), 1u);
    EXPECT_TRUE(history->RecentOutputs(0).empty());
}
