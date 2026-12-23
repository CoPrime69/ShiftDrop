// The History window in GTK (HistoryWindow.h): Windows' HistoryWindow.cpp, control for control.
#include "platform/linux/app/HistoryWindow.h"
#include "PathUtil.h"
#include "Undo.h"
#include "Utf.h"

#include <memory>

namespace sd::linuxapp
{
    namespace
    {
        constexpr int kRunLimit = 200;
        // Sizes as Windows' (App Windows page), in GTK's logical pixels.
        constexpr int kMargin = 24, kGap = 8, kActionW = 200, kWhenW = 150;

        // A button with an icon before its label, as the kit's are.
        GtkWidget* IconButton(const char* icon, const std::wstring& label)
        {
            GtkWidget* button = gtk_button_new();
            GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            if (icon)
                gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
            gtk_box_append(GTK_BOX(box), gtk_label_new(Narrow(label).c_str()));
            gtk_button_set_child(GTK_BUTTON(button), box);
            gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(label).c_str(), -1);
            return button;
        }

        void Describe(GtkWidget* w, const wchar_t* label, const wchar_t* description = nullptr)
        {
            if (description)
                gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(label).c_str(),
                                               GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, Narrow(description).c_str(), -1);
            else
                gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(label).c_str(), -1);
        }

        GtkWidget* Label(const std::wstring& text, const char* cssClass = nullptr, float xalign = 0.f)
        {
            GtkWidget* l = gtk_label_new(Narrow(text).c_str());
            gtk_label_set_xalign(GTK_LABEL(l), xalign);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            if (cssClass)
                gtk_widget_add_css_class(l, cssClass);
            return l;
        }

        GtkWidget* DropDown(const std::vector<std::wstring>& items)
        {
            GtkStringList* list = gtk_string_list_new(nullptr);
            for (const auto& i : items)
                gtk_string_list_append(list, Narrow(i).c_str());
            return gtk_drop_down_new(G_LIST_MODEL(list), nullptr);   // takes the list
        }
    }

    HistoryWindow::HistoryWindow(GtkApplication* app, HistoryStore* history, Reveal reveal)
        : m_app(app), m_history(history), m_reveal(std::move(reveal))
    {
    }

    HistoryWindow::~HistoryWindow()
    {
        m_alive.reset();
        if (m_window)
        {
            // GTK takes the controls down before it says the window is going, and a list losing its rows
            // says its selection changed: so nothing may call back into this from here on.
            Detach();
            gtk_window_destroy(m_window);
            g_object_unref(m_window);
        }
    }

    void HistoryWindow::Show()
    {
        if (!m_window)
            Create();
        Refresh();
        gtk_window_present(m_window);
        gtk_widget_grab_focus(m_list);
    }

    void HistoryWindow::Create()
    {
        m_window = GTK_WINDOW(gtk_application_window_new(m_app));
        g_object_ref(m_window);
        gtk_window_set_title(m_window, Narrow(history::kWindowTitle).c_str());
        gtk_window_set_default_size(m_window, 760, 560);
        gtk_widget_set_size_request(GTK_WIDGET(m_window), 520, 320);
        // Hidden instead of destroyed: the next "History…" opens at once with the same size.
        gtk_window_set_hide_on_close(m_window, TRUE);
        gtk_widget_add_css_class(GTK_WIDGET(m_window), "sd-history");
        // Esc closes it, as Windows' Close (IDCANCEL) does.
        GtkEventController* keys = gtk_shortcut_controller_new();
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                             gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)), gtk_named_action_new("window.close")));
        gtk_widget_add_controller(GTK_WIDGET(m_window), keys);

        // In reading order, which is the Tab order: the search, the filters, the list, the buttons.
        GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_margin_start(page, kMargin);
        gtk_widget_set_margin_end(page, kMargin);
        gtk_widget_set_margin_top(page, 14);
        gtk_widget_set_margin_bottom(page, 16);
        gtk_box_append(GTK_BOX(page), Label(L"History", "title-1"));

        GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, kGap);
        gtk_widget_set_margin_top(bar, 12);
        m_search = gtk_search_entry_new();
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(m_search), "Search files and actions");
        gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(m_search), 0);   // as the user types
        gtk_widget_set_hexpand(m_search, TRUE);
        Describe(m_search, L"Search files and actions");
        m_action = DropDown({ history::kAllActions });
        gtk_widget_set_size_request(m_action, kActionW, -1);
        Describe(m_action, L"Action", L"Show the runs of one action");
        m_when = DropDown({ history::kPeriodNames[0], history::kPeriodNames[1], history::kPeriodNames[2] });
        gtk_widget_set_size_request(m_when, kWhenW, -1);
        Describe(m_when, L"When", L"Show the runs of today or the last 7 days");
        m_clear = IconButton("user-trash-symbolic", history::kClearChoice);
        for (GtkWidget* w : { m_search, m_action, m_when, m_clear })
            gtk_box_append(GTK_BOX(bar), w);
        gtk_box_append(GTK_BOX(page), bar);

        // The list on a card, the buttons under it.
        m_list = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(m_list), GTK_SELECTION_SINGLE);
        gtk_widget_add_css_class(m_list, "sd-runs");
        Describe(m_list, L"Runs", L"Enter shows the files");
        gtk_list_box_set_header_func(
            GTK_LIST_BOX(m_list),
            [](GtkListBoxRow* row, GtkListBoxRow* before, gpointer data) {
                auto* self = static_cast<HistoryWindow*>(data);
                const int i = gtk_list_box_row_get_index(row);
                const bool first = !before || i <= 0;
                if (i < 0 || static_cast<size_t>(i) >= self->m_days.size() ||
                    (!first && self->m_days[static_cast<size_t>(i)] == self->m_days[static_cast<size_t>(i) - 1]))
                {
                    gtk_list_box_row_set_header(row, nullptr);
                    return;
                }
                // Under its day, newest first like the rows.
                GtkWidget* header = Label(self->m_days[static_cast<size_t>(i)], "heading");
                gtk_widget_add_css_class(header, "sd-day");
                gtk_list_box_row_set_header(row, header);
            },
            this, nullptr);
        GtkWidget* scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), m_list);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_widget_set_vexpand(scroll, TRUE);
        GtkWidget* card = gtk_frame_new(nullptr);
        gtk_widget_add_css_class(card, "sd-card");
        gtk_widget_set_margin_top(card, 14);
        gtk_frame_set_child(GTK_FRAME(card), scroll);
        gtk_box_append(GTK_BOX(page), card);

        GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, kGap);
        gtk_widget_set_margin_top(foot, 14);
        m_status = Label(L"", "caption");
        gtk_widget_add_css_class(m_status, "dim-label");
        gtk_widget_set_hexpand(m_status, TRUE);
        m_undo = IconButton("edit-undo-symbolic", L"Undo");
        m_show = IconButton("folder-symbolic", L"Show files");
        GtkWidget* close = gtk_button_new_with_label("Close");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(close), "window.close");
        for (GtkWidget* w : { m_status, m_undo, m_show, close })
            gtk_box_append(GTK_BOX(foot), w);
        gtk_box_append(GTK_BOX(page), foot);
        gtk_window_set_child(m_window, page);

        g_signal_connect_swapped(m_search, "search-changed", G_CALLBACK(+[](HistoryWindow* self) {
                                     if (!self->m_filling)
                                         self->Fill(self->SelectedId());
                                 }),
                                 this);
        for (GtkWidget* dd : { m_action, m_when })
            g_signal_connect_swapped(dd, "notify::selected", G_CALLBACK(+[](HistoryWindow* self) {
                                         if (!self->m_filling)
                                             self->Fill(self->SelectedId());
                                     }),
                                     this);
        g_signal_connect_swapped(m_list, "row-selected", G_CALLBACK(+[](HistoryWindow* self) { self->UpdateButtons(); }), this);
        g_signal_connect_swapped(m_list, "row-activated", G_CALLBACK(+[](HistoryWindow* self) { self->OnShowFiles(); }), this);
        g_signal_connect_swapped(m_undo, "clicked", G_CALLBACK(+[](HistoryWindow* self) { self->OnUndo(); }), this);
        g_signal_connect_swapped(m_show, "clicked", G_CALLBACK(+[](HistoryWindow* self) { self->OnShowFiles(); }), this);
        g_signal_connect_swapped(m_clear, "clicked", G_CALLBACK(+[](HistoryWindow* self) { self->OnClear(); }), this);
    }

    void HistoryWindow::Detach()
    {
        for (GtkWidget* w : { m_search, m_action, m_when, m_list, m_undo, m_show, m_clear })
            if (w)
                g_signal_handlers_disconnect_by_data(w, this);
        m_search = m_action = m_when = m_clear = m_list = m_status = m_undo = m_show = nullptr;
    }

    void HistoryWindow::Refresh()
    {
        if (!m_window || !m_history)
            return;
        const int64_t keep = SelectedId();   // before m_runs is replaced
        m_runs = m_history->RecentRuns(kRunLimit);
        FillActions();
        Fill(keep);
    }

    void HistoryWindow::FillActions()
    {
        const guint picked = gtk_drop_down_get_selected(GTK_DROP_DOWN(m_action));
        const std::wstring keep = picked != GTK_INVALID_LIST_POSITION && picked > 0 && picked <= m_actions.size() ? m_actions[picked - 1] : L"";
        m_actions = history::ActionChoices(m_runs, keep);
        m_filling = true;
        GtkStringList* list = gtk_string_list_new(nullptr);
        gtk_string_list_append(list, Narrow(history::kAllActions).c_str());
        guint select = 0;
        for (size_t i = 0; i < m_actions.size(); ++i)
        {
            gtk_string_list_append(list, Narrow(m_actions[i]).c_str());
            if (m_actions[i] == keep)
                select = static_cast<guint>(i) + 1;
        }
        gtk_drop_down_set_model(GTK_DROP_DOWN(m_action), G_LIST_MODEL(list));
        g_object_unref(list);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(m_action), select);
        m_filling = false;
    }

    history::Filter HistoryWindow::CurrentFilter() const
    {
        history::Filter filter;
        filter.search = Widen(gtk_editable_get_text(GTK_EDITABLE(m_search)));
        const guint action = gtk_drop_down_get_selected(GTK_DROP_DOWN(m_action));
        if (action != GTK_INVALID_LIST_POSITION && action > 0 && action <= m_actions.size())
            filter.action = m_actions[action - 1];
        const guint when = gtk_drop_down_get_selected(GTK_DROP_DOWN(m_when));
        filter.period = when == 1 ? history::Period::Today : when == 2 ? history::Period::Week : history::Period::All;
        return filter;
    }

    GtkWidget* HistoryWindow::MakeRow(const RunRecord& run)
    {
        const auto state = history::StateOf(run);
        const bool muted = state.tone == history::Tone::Muted, problem = state.tone == history::Tone::Problem;
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
        gtk_widget_add_css_class(row, "sd-run");
        if (muted)
            gtk_widget_add_css_class(row, "sd-muted");
        // A file's mark in a rounded square; a failed run's is the error mark.
        GtkWidget* mark = gtk_image_new_from_icon_name(problem ? "dialog-error-symbolic" : muted ? "edit-undo-symbolic" : "text-x-generic-symbolic");
        gtk_widget_add_css_class(mark, "sd-mark");
        gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
        if (problem)
            gtk_widget_add_css_class(mark, "sd-problem");
        gtk_box_append(GTK_BOX(row), mark);
        // The file and the action at the start; when, and a pill for what isn't plainly done, at the end.
        GtkWidget* text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(text, TRUE);
        gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(text), Label(history::FilesText(run), "sd-files"));
        GtkWidget* detail = Label(history::DetailText(run), "caption");
        gtk_widget_add_css_class(detail, "dim-label");
        gtk_box_append(GTK_BOX(text), detail);
        gtk_box_append(GTK_BOX(row), text);
        GtkWidget* end = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_valign(end, GTK_ALIGN_CENTER);
        const std::wstring when = history::WhenText(run.started, m_now);
        GtkWidget* whenLabel = Label(when, "caption", 1.f);
        gtk_widget_add_css_class(whenLabel, "dim-label");
        gtk_box_append(GTK_BOX(end), whenLabel);
        if (muted || problem || run.status == status::Partial)
        {
            GtkWidget* pill = Label(state.text, "sd-pill", 0.5f);
            gtk_widget_add_css_class(pill, problem ? "sd-problem" : muted ? "dim-label" : "sd-warn");
            gtk_widget_set_halign(pill, GTK_ALIGN_END);
            gtk_box_append(GTK_BOX(end), pill);
        }
        gtk_box_append(GTK_BOX(row), end);
        // Read as Windows' columns are: when, action, files, result.
        const std::string spoken = Narrow(when + L", " + run.recipeLabel + L", " + history::FilesText(run) + L", " + state.text);
        GtkWidget* item = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(item), row);
        gtk_accessible_update_property(GTK_ACCESSIBLE(item), GTK_ACCESSIBLE_PROPERTY_LABEL, spoken.c_str(), -1);
        return item;
    }

    void HistoryWindow::Fill(int64_t keep)
    {
        const auto filter = CurrentFilter();
        m_now = history::LocalNow();
        m_shown = history::Apply(m_runs, filter, m_now.day);
        m_days.clear();
        m_filling = true;
        gtk_list_box_remove_all(GTK_LIST_BOX(m_list));
        GtkListBoxRow* select = nullptr;
        for (const size_t i : m_shown)
        {
            const auto& run = m_runs[i];
            m_days.push_back(history::DayTitle(run.started, m_now.day));
            GtkWidget* row = MakeRow(run);
            gtk_list_box_append(GTK_LIST_BOX(m_list), row);
            if (!select || run.id == keep)
                select = GTK_LIST_BOX_ROW(row);
            if (run.id == keep)
                keep = -1;   // found: later rows don't take it
        }
        gtk_list_box_invalidate_headers(GTK_LIST_BOX(m_list));
        if (select)
            gtk_list_box_select_row(GTK_LIST_BOX(m_list), select);
        m_filling = false;
        SetStatus(history::StatusText(m_shown.size(), m_runs.size()));
        UpdateButtons();
    }

    const RunRecord* HistoryWindow::Selected() const
    {
        if (!m_list)
            return nullptr;
        GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(m_list));
        const int i = row ? gtk_list_box_row_get_index(row) : -1;
        return i >= 0 && static_cast<size_t>(i) < m_shown.size() ? &m_runs[m_shown[static_cast<size_t>(i)]] : nullptr;
    }

    int64_t HistoryWindow::SelectedId() const
    {
        const auto* run = Selected();
        return run ? run->id : 0;
    }

    void HistoryWindow::UpdateButtons()
    {
        const auto* run = Selected();
        gtk_widget_set_sensitive(m_undo, run && history::CanUndo(*run));
        gtk_widget_set_sensitive(m_show, run != nullptr);
        gtk_widget_set_sensitive(m_clear, !m_runs.empty());
    }

    void HistoryWindow::SetStatus(const std::wstring& text)
    {
        gtk_label_set_text(GTK_LABEL(m_status), Narrow(text).c_str());
    }

    void HistoryWindow::OnUndo()
    {
        const auto* run = Selected();
        if (!run || !history::CanUndo(*run))
            return;
        // Copy: Refresh() below replaces m_runs. Undo re-hashes every output here, on the UI thread, as
        // on Windows; the Trash needs no window to ask over.
        const RunRecord target = *run;
        const auto report = UndoRun(*m_history, target, nullptr);
        Refresh();
        SetStatus(report.message);
    }

    void HistoryWindow::OnShowFiles()
    {
        const auto* run = Selected();
        if (!run || !m_reveal)
            return;
        // Outputs that still exist; for undone or failed runs, the sources instead.
        if (const auto files = history::FilesToShow(m_history->Items(run->id), &PathExists); !files.empty())
            m_reveal(files);
        else
            SetStatus(history::kNoFilesText);
    }

    void HistoryWindow::OnClear()
    {
        if (!m_history || m_runs.empty())
            return;
        GtkAlertDialog* ask = gtk_alert_dialog_new("%s", Narrow(history::kClearHeading).c_str());
        gtk_alert_dialog_set_detail(ask, Narrow(history::kClearText).c_str());
        const std::string choice = Narrow(history::kClearChoice);
        const char* buttons[] = { "Cancel", choice.c_str(), nullptr };
        gtk_alert_dialog_set_buttons(ask, buttons);
        gtk_alert_dialog_set_cancel_button(ask, 0);
        gtk_alert_dialog_set_default_button(ask, 0);
        // Modal over the window. An answer that comes after the window is gone (the app quit) is dropped.
        gtk_alert_dialog_choose(
            ask, m_window, nullptr,
            [](GObject* source, GAsyncResult* result, gpointer data) {
                const std::unique_ptr<std::weak_ptr<HistoryWindow*>> weak(static_cast<std::weak_ptr<HistoryWindow*>*>(data));
                const int answer = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, nullptr);
                const auto alive = weak->lock();
                if (!alive || answer != 1)
                    return;
                HistoryWindow* self = *alive;
                const int cleared = self->m_history->Clear();
                self->Refresh();
                self->SetStatus(history::ClearedText(cleared));
                gtk_widget_grab_focus(self->m_search);   // the buttons went grey; keep the focus somewhere that works
            },
            new std::weak_ptr<HistoryWindow*>(m_alive));
        g_object_unref(ask);
    }
}
