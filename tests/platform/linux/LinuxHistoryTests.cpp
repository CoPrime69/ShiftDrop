// The history tests that use Linux paths. Windows' are in tests/platform/win/WinHistoryTests.cpp; the
// others are in tests/HistoryTests.cpp.
#include "HistoryStore.h"
#include "HistoryView.h"
#include "TestUtil.h"

#include <algorithm>

using namespace sd;
using namespace sd::test;

TEST(History, RunsCarryTheirFileNames)
{
    TempDir dir;
    Recipes recipes(dir);
    auto history = OpenStore(dir);
    ASSERT_TRUE(history);
    const auto run = history->BeginRun(recipes.Get("to-png"), 2);
    history->FinishItem(history->BeginItem(run, L"/home/me/Trips/Rome/beach.jpg", L""), status::Done, L"/home/me/Trips/Rome/beach (converted).png", 1,
                        "a", L"", 1);
    history->FinishItem(history->BeginItem(run, L"/home/me/Trips/city.jpg", L""), status::Done, L"/home/me/Trips/city (converted).png", 1, "b", L"", 1);
    history->FinishRun(run);
    const auto runs = history->RecentRuns(5);
    ASSERT_EQ(runs.size(), 1u);
    auto files = runs[0].files;
    std::sort(files.begin(), files.end());
    EXPECT_EQ(files, (std::vector<std::wstring>{ L"beach.jpg", L"city.jpg" }));   // names only, no folders
}
