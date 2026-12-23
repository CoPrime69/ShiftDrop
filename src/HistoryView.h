#pragma once
#include "Brand.h"
#include "HistoryStore.h"

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

// What the History window shows of the runs (HistoryWindow.cpp): the search, the Action and When
// filters, and how each row reads (Done, Undone, Failed...). Pure, so it is unit-tested.
namespace sd::history
{
    enum class Period
    {
        All,
        Today,
        Week,   // the last 7 days: today and the six days before it
    };

    struct Filter
    {
        std::wstring search;          // words matched in the action and the files' names, any case
        std::wstring action;          // one action's label; empty: every action
        Period period = Period::All;
    };

    // The first moment `period` covers, written as RunRecord::started writes times
    // ("2026-10-15 00:00:00"), when today is `today`; empty for Period::All.
    std::wstring PeriodStart(Period period, std::chrono::year_month_day today);

    // Does `run` pass `filter`? `since` is PeriodStart's answer for the filter's period.
    bool Matches(const RunRecord& run, const Filter& filter, std::wstring_view since);

    // The indices of the runs `filter` keeps, in their order.
    std::vector<size_t> Apply(const std::vector<RunRecord>& runs, const Filter& filter, std::chrono::year_month_day today);

    // Every action the runs used, once each, sorted by name: the Action filter's choices.
    std::vector<std::wstring> Actions(const std::vector<RunRecord>& runs);

    // How a row reads: its Result text and the colour of the whole row.
    enum class Tone
    {
        Normal,
        Muted,     // undone: its outputs went to the Recycle Bin (or the files went back)
        Problem,   // failed or interrupted
    };
    struct RowState
    {
        std::wstring text;
        Tone tone = Tone::Normal;
    };
    RowState StateOf(const RunRecord& run);

    // Undo is offered for a run that made something and has not been undone.
    bool CanUndo(const RunRecord& run);

    // A row's first line: the file it ran on ("photo.heic"), "photo.heic and 2 more" for several, or
    // the action's name when no file name was kept.
    std::wstring FilesText(const RunRecord& run);

    // A local time as RunRecord::started writes it, "2026-10-20 14:31:07"; false if it isn't one.
    struct LocalTime
    {
        std::chrono::year_month_day day;
        int hour = 0, minute = 0;
    };
    bool ParseStarted(std::wstring_view started, LocalTime& out);
    // The clock now, in local time like RunRecord::started.
    LocalTime LocalNow();

    // When a run started, as the row says it at `now`: "Just now", "12 min ago", "3 h ago" (today),
    // "Yesterday 18:40", "14 Oct 18:40", "14 Oct 2025" (another year); the text as it is when it
    // can't be read.
    std::wstring WhenText(std::wstring_view started, const LocalTime& now);

    // The day heading a run is listed under: "Today", "Yesterday", or "Tuesday 14 October" (with
    // the year when it isn't this one).
    std::wstring DayTitle(std::wstring_view started, std::chrono::year_month_day today);

    // ---- The window's choices and status line, the same on every platform ----------------------

    // The When filter's choices, in Period order.
    inline constexpr const wchar_t* kPeriodNames[] = { L"Any time", L"Today", L"Last 7 days" };
    // The Action filter's first choice: every action.
    inline constexpr wchar_t kAllActions[] = L"All actions";

    // A row's second line: the action and how many files ("Convert to PNG · 3 files", "... 2 of 3
    // files" when some failed); the action alone for one file.
    std::wstring DetailText(const RunRecord& run);

    // The Action filter's choices after kAllActions: Actions(runs). An action picked before
    // (`picked`) keeps its place in the list while the filter is on it, even once no run of it is
    // left (after Clear history): the filter then shows nothing, as it says.
    std::vector<std::wstring> ActionChoices(const std::vector<RunRecord>& runs, const std::wstring& picked);

    // The line under the list for `shown` of `total` runs: why it is empty, how many the search and
    // filters keep, or nothing when they keep every run.
    std::wstring StatusText(size_t shown, size_t total);

    // What Show files shows of a run's items: the outputs that are still there; when none is (an
    // undone or failed run), the sources that are. Empty when neither is: the status then says
    // kNoFilesText. `exists` is PathExists (PathUtil.h); tests give their own.
    std::vector<std::wstring> FilesToShow(const std::vector<ItemRecord>& items, bool (*exists)(const std::wstring& path));
    inline constexpr wchar_t kNoFilesText[] = L"Those files are no longer there.";

    // The status after Clear history emptied the list of `cleared` runs.
    std::wstring ClearedText(int cleared);

    // The window's title, and Clear history's question: what it asks, and its one choice.
    inline constexpr wchar_t kWindowTitle[] = L"" SD_NAME L" history";
    inline constexpr wchar_t kClearHeading[] = L"Clear history?";
    inline constexpr wchar_t kClearText[] = L"Only the list is cleared: files " SD_NAME L" made stay where they are and nothing is deleted. "
                                            L"Cleared runs can no longer be undone from History.";
    inline constexpr wchar_t kClearChoice[] = L"Clear history";
    inline constexpr wchar_t kClearChoiceNote[] = L"Remove every finished run from this list";
}
