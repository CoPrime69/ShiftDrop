#include "platform/linux/app/RenameWindow.h"
#include "Brand.h"
#include "Log.h"
#include "PathUtil.h"
#include "Utf.h"
#include "rename/RenamePattern.h"

#include <gtk/gtk.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdlib>
#include <format>

namespace sd::linuxapp
{
    namespace
    {
        constexpr int kMargin = 24, kGap = 8;

        // {date}: the modified date, local time, as 2026-10-21 (sorts the same as it reads).
        rename::Item MakeItem(const std::wstring& path)
        {
            rename::Item item{ path, L"", false };
            struct stat st{};
            struct tm local{};
            if (stat(Narrow(path).c_str(), &st) != 0)
                return item;
            item.folder = S_ISDIR(st.st_mode);
            if (localtime_r(&st.st_mtim.tv_sec, &local))
                item.date = std::format(L"{:04}-{:02}-{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
            return item;
        }

        // Files' own order by name: "photo 2" before "photo 10".
        std::string SortKey(const std::wstring& path)
        {
            const auto name = Narrow(FileName(path));
            gchar* key = g_utf8_collate_key_for_filename(name.c_str(), -1);
            std::string out = key;
            g_free(key);
            return out;
        }

        GtkWidget* Label(const std::wstring& text, const char* cssClass = nullptr)
        {
            GtkWidget* l = gtk_label_new(Narrow(text).c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.f);
            if (cssClass)
                gtk_widget_add_css_class(l, cssClass);
            return l;
        }

        void Describe(GtkWidget* w, const std::wstring& label, const std::wstring& description = {})
        {
            gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(label).c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                           Narrow(description).c_str(), -1);
        }

        std::wstring TextOf(GtkWidget* entry) { return Widen(gtk_editable_get_text(GTK_EDITABLE(entry))); }
    }

    struct RenameWindow::State
    {
        GtkApplication* app;
        Confirm onConfirm;
        std::vector<rename::Item> items;
        rename::Plan plan;

        GtkWindow* window = nullptr;   // made once, then hidden and shown: what was typed stays
        GtkWidget *heading = nullptr, *patternLabel = nullptr, *pattern = nullptr, *find = nullptr, *replace = nullptr, *start = nullptr;
        GtkWidget *changeWhole = nullptr, *matchCase = nullptr, *count = nullptr, *status = nullptr, *button = nullptr;
        GtkStringList* rows = nullptr;       // one for each item; what they say comes from `items` and `plan`
        std::vector<GtkListItem*> shown;     // the rows there are widgets for now
        bool filling = false;

        void Update()
        {
            if (filling)
                return;
            rename::Pattern p;
            p.text = TextOf(pattern);
            p.find = TextOf(find);
            p.replace = TextOf(replace);
            p.matchCase = gtk_check_button_get_active(GTK_CHECK_BUTTON(matchCase));
            p.change = ChangeChosen();
            p.start = std::clamp(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(start)), 0, 999999);
            plan = rename::MakePlan(p, items);

            const auto says = rename::Summarise(plan, items.size());
            gtk_label_set_text(GTK_LABEL(status), Narrow(says.status).c_str());
            if (says.attention)
                gtk_widget_add_css_class(status, "error");
            else
                gtk_widget_remove_css_class(status, "error");
            gtk_label_set_text(GTK_LABEL(count), Narrow(says.count).c_str());
            gtk_button_set_label(GTK_BUTTON(button), Narrow(says.button).c_str());
            gtk_widget_set_sensitive(button, plan.CanRun());
            for (GtkListItem* row : shown)
                Bind(row);
        }

        rename::Change ChangeChosen() const
        {
            return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(changeWhole)) ? rename::Change::NameAndExtension : rename::Change::Name;
        }

        void Changed()
        {
            if (filling)
                return;
            // The pattern follows, so the names stay as they were until the user edits them.
            const auto change = ChangeChosen();
            const auto text = rename::PatternFor(change, TextOf(pattern));
            filling = true;
            gtk_editable_set_text(GTK_EDITABLE(pattern), Narrow(text).c_str());
            filling = false;
            gtk_label_set_text(GTK_LABEL(patternLabel), change == rename::Change::NameAndExtension ? "New file name" : "New name");
            Update();
        }

        void Insert(const wchar_t* field)
        {
            auto* edit = GTK_EDITABLE(pattern);
            gtk_editable_delete_selection(edit);
            int at = gtk_editable_get_position(edit);
            const auto text = Narrow(field);
            gtk_editable_insert_text(edit, text.c_str(), static_cast<int>(text.size()), &at);
            gtk_widget_grab_focus(pattern);
            gtk_editable_set_position(edit, at);
        }

        void Run()
        {
            if (!plan.CanRun())
                return;
            std::vector<Rename> renames;
            for (const auto& p : plan.items)
                if (p.Changes())
                    renames.push_back(Rename{ p.from, p.to });
            const auto confirm = std::move(onConfirm);
            log::Info(L"rename: {} of {} item(s) to rename", renames.size(), plan.items.size());
            Close();
            if (confirm)
                confirm(std::move(renames));
        }

        void Close()
        {
            gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
            gtk_string_list_splice(rows, 0, g_list_model_get_n_items(G_LIST_MODEL(rows)), nullptr);
            items.clear();
            plan = {};
            onConfirm = nullptr;
        }

        // Says in `row` what becomes of its file.
        void Bind(GtkListItem* row)
        {
            const size_t i = gtk_list_item_get_position(row);
            if (i >= items.size())
                return;
            GtkWidget* names = gtk_widget_get_first_child(gtk_list_item_get_child(row));
            GtkWidget* now = gtk_widget_get_first_child(names);
            GtkWidget* next = gtk_widget_get_last_child(gtk_widget_get_last_child(names));
            GtkWidget* note = gtk_widget_get_next_sibling(names);
            // A wrong pattern plans nothing: the list still shows the names as they are.
            const rename::Planned* p = i < plan.items.size() ? &plan.items[i] : nullptr;
            const auto name = FileName(items[i].path), to = p ? FileName(p->to) : L"", says = p ? rename::Note(*p) : L"";
            gtk_label_set_text(GTK_LABEL(now), Narrow(name).c_str());
            gtk_label_set_text(GTK_LABEL(next), Narrow(to).c_str());
            gtk_label_set_text(GTK_LABEL(note), Narrow(says).c_str());
            gtk_widget_set_tooltip_text(note, says.empty() ? nullptr : Narrow(says).c_str());
            const auto style = [](GtkWidget* w, const char* css, bool on) { on ? gtk_widget_add_css_class(w, css) : gtk_widget_remove_css_class(w, css); };
            const bool problem = p && !p->problem.empty(), warning = p && !problem && !p->warning.empty();
            style(next, "heading", p && p->Changes());
            style(next, "error", problem);
            style(note, "error", problem);
            style(note, "warning", warning);
            style(note, "dim-label", !problem && !warning);
            gtk_list_item_set_accessible_label(row, Narrow(std::format(L"{} to {}{}{}", name, to, says.empty() ? L"" : L", ", says)).c_str());
        }

        // The preview: a line for each file, "name now -> new name", with its note at the end.
        GtkWidget* Preview()
        {
            rows = gtk_string_list_new(nullptr);
            GtkListItemFactory* factory = gtk_signal_list_item_factory_new();
            g_signal_connect(factory, "setup", G_CALLBACK(+[](GtkListItemFactory*, GtkListItem* row, gpointer) {
                                 GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
                                 gtk_widget_set_margin_top(line, 6);
                                 gtk_widget_set_margin_bottom(line, 6);
                                 gtk_widget_set_margin_start(line, 12);
                                 gtk_widget_set_margin_end(line, 12);
                                 GtkWidget* now = Label(L"", "dim-label");
                                 GtkWidget* next = Label(L"");
                                 for (GtkWidget* l : { now, next })
                                     gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
                                 GtkWidget* names = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);   // two halves
                                 gtk_box_set_homogeneous(GTK_BOX(names), TRUE);
                                 gtk_widget_set_hexpand(names, TRUE);
                                 GtkWidget* half = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
                                 gtk_box_append(GTK_BOX(half), gtk_image_new_from_icon_name("go-next-symbolic"));
                                 gtk_box_append(GTK_BOX(half), next);
                                 gtk_box_append(GTK_BOX(names), now);
                                 gtk_box_append(GTK_BOX(names), half);
                                 GtkWidget* note = Label(L"", "caption");
                                 gtk_label_set_ellipsize(GTK_LABEL(note), PANGO_ELLIPSIZE_END);
                                 gtk_box_append(GTK_BOX(line), names);
                                 gtk_box_append(GTK_BOX(line), note);
                                 gtk_list_item_set_child(row, line);
                                 gtk_list_item_set_selectable(row, FALSE);
                                 gtk_list_item_set_activatable(row, FALSE);
                             }), nullptr);
            g_signal_connect(factory, "bind", G_CALLBACK(+[](GtkListItemFactory*, GtkListItem* row, State* s) {
                                 s->shown.push_back(row);
                                 s->Bind(row);
                             }), this);
            g_signal_connect(factory, "unbind", G_CALLBACK(+[](GtkListItemFactory*, GtkListItem* row, State* s) { std::erase(s->shown, row); }), this);
            GtkWidget* list = gtk_list_view_new(GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(g_object_ref(rows)))), factory);
            Describe(list, L"Preview", L"Every file's name now and its new name");
            gtk_widget_add_css_class(list, "sd-preview");
            GtkWidget* scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
            gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scroll), TRUE);
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
            gtk_widget_set_vexpand(scroll, TRUE);
            return scroll;
        }

        void Create()
        {
            window = GTK_WINDOW(gtk_window_new());
            g_object_ref_sink(window);
            gtk_window_set_application(window, app);
            gtk_window_set_default_size(window, 680, 640);
            GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, kGap);
            for (auto set : { gtk_widget_set_margin_start, gtk_widget_set_margin_end, gtk_widget_set_margin_top, gtk_widget_set_margin_bottom })
                set(page, kMargin);
            const auto add = [&](GtkWidget* w) { gtk_box_append(GTK_BOX(page), w); };
            const auto changed = [this](gpointer widget, const char* signal) {
                g_signal_connect_swapped(widget, signal, G_CALLBACK(+[](State* s) { s->Update(); }), this);
            };
            const auto entry = [&](const wchar_t* placeholder) {
                GtkWidget* e = gtk_entry_new();
                gtk_entry_set_placeholder_text(GTK_ENTRY(e), Narrow(placeholder).c_str());
                gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
                gtk_widget_set_hexpand(e, TRUE);
                changed(e, "changed");
                return e;
            };
            // A label over its control.
            const auto under = [](GtkWidget* label, GtkWidget* control) {
                GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
                gtk_box_append(GTK_BOX(box), label);
                gtk_box_append(GTK_BOX(box), control);
                return box;
            };

            heading = Label(L"", "title-3");
            gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
            add(heading);
            patternLabel = Label(L"New name", "heading");
            pattern = entry(L"{name}");
            gtk_editable_set_text(GTK_EDITABLE(pattern), "{name}");
            gtk_entry_set_max_length(GTK_ENTRY(pattern), 255);
            Describe(pattern, L"New name", L"The pattern every new name is made from");
            add(under(patternLabel, pattern));
            GtkWidget* fields = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            for (const auto& f : rename::Fields())
            {
                GtkWidget* b = gtk_button_new_with_label(Narrow(f.text).c_str());
                Describe(b, std::format(L"Add {}", f.text), std::format(L"Types {} into the new name: {}", f.text, f.what));
                gtk_widget_set_tooltip_text(b, Narrow(f.what).c_str());
                g_object_set_data(G_OBJECT(b), "sd-field", const_cast<wchar_t*>(f.text));
                g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton* self, State* s) {
                                     s->Insert(static_cast<const wchar_t*>(g_object_get_data(G_OBJECT(self), "sd-field")));
                                 }), this);
                gtk_box_append(GTK_BOX(fields), b);
            }
            add(fields);

            GtkWidget* both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
            gtk_box_set_homogeneous(GTK_BOX(both), TRUE);
            find = entry(L"Text to find");
            replace = entry(L"Nothing");
            Describe(find, L"Find");
            Describe(replace, L"Replace with");
            gtk_box_append(GTK_BOX(both), under(Label(L"Find", "heading"), find));
            gtk_box_append(GTK_BOX(both), under(Label(L"Replace with", "heading"), replace));
            gtk_widget_set_margin_top(both, kGap);
            add(both);

            GtkWidget* options = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
            start = gtk_spin_button_new_with_range(0, 999999, 1);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(start), 1);
            Describe(start, L"Start {n} at");
            changed(start, "value-changed");
            gtk_box_append(GTK_BOX(options), under(Label(L"Start {n} at", "heading"), start));
            GtkWidget* change = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(change, "linked");
            GtkWidget* name = gtk_toggle_button_new_with_label("Name");
            changeWhole = gtk_toggle_button_new_with_label("Name and extension");
            gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(changeWhole), GTK_TOGGLE_BUTTON(name));
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(name), TRUE);
            Describe(name, L"Change: Name");
            Describe(changeWhole, L"Change: Name and extension");
            g_signal_connect_swapped(changeWhole, "toggled", G_CALLBACK(+[](State* s) { s->Changed(); }), this);
            gtk_box_append(GTK_BOX(change), name);
            gtk_box_append(GTK_BOX(change), changeWhole);
            gtk_box_append(GTK_BOX(options), under(Label(L"Change", "heading"), change));
            matchCase = gtk_check_button_new_with_label("Match case");
            Describe(matchCase, L"Find matches case");
            gtk_widget_set_valign(matchCase, GTK_ALIGN_END);
            gtk_widget_set_halign(matchCase, GTK_ALIGN_END);
            gtk_widget_set_hexpand(matchCase, TRUE);
            changed(matchCase, "toggled");
            gtk_box_append(GTK_BOX(options), matchCase);
            gtk_widget_set_margin_top(options, kGap);
            add(options);

            GtkWidget* over = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, kGap);
            GtkWidget* preview = Label(L"Preview", "heading");
            gtk_widget_set_hexpand(preview, TRUE);
            count = Label(L"", "dim-label");
            gtk_box_append(GTK_BOX(over), preview);
            gtk_box_append(GTK_BOX(over), count);
            gtk_widget_set_margin_top(over, kGap);
            add(over);
            add(Preview());

            GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, kGap);
            status = Label(L"", "caption");
            gtk_label_set_wrap(GTK_LABEL(status), TRUE);
            gtk_widget_set_hexpand(status, TRUE);
            GtkWidget* cancel = gtk_button_new_with_label("Cancel");
            g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(+[](State* s) { s->Close(); }), this);
            button = gtk_button_new_with_label("Rename");
            gtk_widget_add_css_class(button, "suggested-action");
            g_signal_connect_swapped(button, "clicked", G_CALLBACK(+[](State* s) { s->Run(); }), this);
            gtk_box_append(GTK_BOX(bar), status);
            gtk_box_append(GTK_BOX(bar), cancel);
            gtk_box_append(GTK_BOX(bar), button);
            gtk_widget_set_margin_top(bar, kGap);
            add(bar);

            gtk_window_set_child(window, page);
            gtk_window_set_default_widget(window, button);
            GtkEventController* keys = gtk_event_controller_key_new();
            g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType, State* s) -> gboolean {
                                 if (key != GDK_KEY_Escape)
                                     return FALSE;
                                 s->Close();
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(GTK_WIDGET(window), keys);
            g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow*, State* s) -> gboolean {
                                 s->Close();
                                 return TRUE;
                             }), this);
        }
    };

    RenameWindow::RenameWindow(GtkApplication* app) : m(std::make_unique<State>())
    {
        m->app = app;
    }

    RenameWindow::~RenameWindow()
    {
        if (!m->window)
            return;
        m->filling = true;   // what the controls say while they go is nobody's
        gtk_window_destroy(m->window);
        g_object_unref(m->window);
        g_object_unref(m->rows);
    }

    void RenameWindow::Show(std::vector<std::wstring> files, Confirm onConfirm)
    {
        if (files.empty())
            return;
        auto& s = *m;
        std::stable_sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return SortKey(a) < SortKey(b); });
        if (!s.window)
        {
            s.filling = true;   // what a control says while the others are still being made
            s.Create();
            s.filling = false;
        }
        s.items.clear();
        s.plan = {};
        for (const auto& f : files)
            s.items.push_back(MakeItem(f));
        s.onConfirm = std::move(onConfirm);
        const std::vector<const char*> blank(s.items.size() + 1, "");
        auto lines = blank;
        lines.back() = nullptr;
        gtk_string_list_splice(s.rows, 0, g_list_model_get_n_items(G_LIST_MODEL(s.rows)), lines.data());

        const auto one = FileName(s.items[0].path);
        gtk_window_set_title(s.window, Narrow(s.items.size() == 1 ? std::format(L"Rename {} – " SD_NAME, one)
                                                                  : std::format(L"Rename {} items – " SD_NAME, s.items.size())).c_str());
        gtk_label_set_text(GTK_LABEL(s.heading), Narrow(s.items.size() == 1 ? std::format(L"Rename {}", one) : std::format(L"Rename {} files", s.items.size())).c_str());
        s.Update();
        gtk_window_present(s.window);
        gtk_widget_grab_focus(s.pattern);
        gtk_editable_select_region(GTK_EDITABLE(s.pattern), 0, -1);
        log::Info(L"rename: window for {} item(s)", s.items.size());
    }
}
