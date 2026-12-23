#pragma once
#include "HistoryStore.h"
#include "HistoryView.h"

#include <gtk/gtk.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// "History…" from the tray, in GTK: the same window as Windows' (HistoryWindow.cpp), with the same
// sections, order and wording. The most recent runs under their day, each row the file it ran on,
// the action and when, Undone and Failed runs marked; Undo and Show files for the selected run; a
// search box and the Action and When filters over the list; Clear history empties it (after asking).
// What it shows and says comes from history:: (HistoryView.h), shared with Windows.
namespace sd::linuxapp
{
    class HistoryWindow
    {
    public:
        using Reveal = std::function<void(const std::vector<std::wstring>& paths)>;

        HistoryWindow(GtkApplication* app, HistoryStore* history, Reveal reveal);
        ~HistoryWindow();
        HistoryWindow(const HistoryWindow&) = delete;
        HistoryWindow& operator=(const HistoryWindow&) = delete;

        void Show();      // creates the window or brings it to the front, then refreshes
        void Refresh();   // no-op while the window has never been shown

    private:
        void Create();
        void Detach();   // before the window goes: no more calls from its controls
        void FillActions();
        void Fill(int64_t keep);
        history::Filter CurrentFilter() const;
        const RunRecord* Selected() const;
        int64_t SelectedId() const;
        void UpdateButtons();
        void OnUndo();
        void OnShowFiles();
        void OnClear();
        void SetStatus(const std::wstring& text);
        GtkWidget* MakeRow(const RunRecord& run);

        GtkApplication* m_app;
        HistoryStore* m_history;
        Reveal m_reveal;

        GtkWindow* m_window = nullptr;   // ours (a reference), hidden on close
        GtkWidget *m_search = nullptr, *m_action = nullptr, *m_when = nullptr, *m_clear = nullptr;
        GtkWidget *m_list = nullptr, *m_status = nullptr, *m_undo = nullptr, *m_show = nullptr;
        std::vector<RunRecord> m_runs;
        std::vector<size_t> m_shown;          // the list's rows: indices into m_runs
        std::vector<std::wstring> m_actions;  // the Action filter's choices after "All actions"
        std::vector<std::wstring> m_days;     // each shown row's day heading
        history::LocalTime m_now;
        bool m_filling = false;               // our own changes to the controls: not the user's
        // Answers that come after this is gone (the Clear question's) find it expired.
        std::shared_ptr<HistoryWindow*> m_alive = std::make_shared<HistoryWindow*>(this);
    };
}
