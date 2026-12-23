#include "platform/linux/app/InspectorWindow.h"
#include "Log.h"
#include "PathUtil.h"
#include "Utf.h"
#include "inspect/InspectorView.h"
#include "inspect/MetadataReader.h"

#include <gtk/gtk.h>

#include <algorithm>
#include <format>
#include <mutex>
#include <stop_token>
#include <thread>

namespace sd::linuxapp
{
    namespace
    {
        using namespace sd::inspect;
        constexpr int kMargin = 24, kGap = 8, kNameW = 220;

        std::string N(std::wstring_view s) { return Narrow(s); }

        GtkWidget* Label(const std::wstring& text, const char* cssClass = nullptr, float xalign = 0.f)
        {
            GtkWidget* l = gtk_label_new(N(text).c_str());
            gtk_label_set_xalign(GTK_LABEL(l), xalign);
            if (cssClass)
                gtk_widget_add_css_class(l, cssClass);
            return l;
        }

        void Describe(GtkWidget* w, std::wstring_view label, std::wstring_view description = {})
        {
            gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, N(label).c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                           N(description).c_str(), -1);
        }

        // One window, and the worker that reads its files. The worker outlives a closed window: it then
        // stops, and what it hands back is dropped.
        struct Inspector
        {
            std::vector<std::wstring> paths;
            std::shared_ptr<const FfmpegEngine> ffmpeg;
            std::vector<FileMetadata> files;
            std::vector<bool> loaded;
            size_t tab = 0;
            std::vector<Field> rows;   // as shown, in list order
            GtkWindow* window = nullptr;
            GtkWidget* search = nullptr;
            GtkWidget* list = nullptr;
            GtkWidget* status = nullptr;
            std::vector<GtkWidget*> tabs;
            std::stop_source stop;
            std::jthread worker;
            bool filling = false;

            std::vector<const Field*> Selected() const
            {
                std::vector<int> indices;
                GList* selected = gtk_list_box_get_selected_rows(GTK_LIST_BOX(list));
                for (GList* it = selected; it; it = it->next)
                    indices.push_back(gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(it->data)));
                g_list_free(selected);
                std::sort(indices.begin(), indices.end());   // in list order, as Windows copies them
                std::vector<const Field*> out;
                for (const int i : indices)
                    if (i >= 0 && static_cast<size_t>(i) < rows.size())
                        out.push_back(&rows[static_cast<size_t>(i)]);
                return out;
            }

            void Copy(CopyKind kind)
            {
                std::vector<const Field*> chosen;
                if (kind == CopyKind::All)
                    for (const auto& r : rows)
                        chosen.push_back(&r);
                else
                    chosen = Selected();
                if (chosen.empty())
                    return;
                gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(window)), N(CopyText(chosen, kind, L"\n")).c_str());
                gtk_label_set_text(GTK_LABEL(status), N(CopiedText(chosen)).c_str());
            }

            // Rebuilds the list for the current tab and search text.
            void Fill()
            {
                filling = true;
                gtk_list_box_remove_all(GTK_LIST_BOX(list));
                rows.clear();
                const auto& file = files[tab];
                std::wstring text;
                if (!loaded[tab])
                    text = kReading;
                else if (!file.error.empty())
                    text = std::format(L"{}: {}", FileName(paths[tab]), file.error);
                else
                {
                    const std::wstring query = Widen(gtk_editable_get_text(GTK_EDITABLE(search)));
                    for (const auto& group : GroupFields(Filter(file.fields, query)))
                        for (const auto& field : group.fields)
                        {
                            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
                            gtk_widget_add_css_class(row, "sd-field");
                            GtkWidget* name = Label(field.name, "dim-label");
                            gtk_widget_set_size_request(name, kNameW, -1);
                            gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
                            GtkWidget* value = Label(OneLine(field.value));
                            gtk_label_set_ellipsize(GTK_LABEL(value), PANGO_ELLIPSIZE_END);
                            gtk_widget_set_hexpand(value, TRUE);
                            gtk_widget_set_tooltip_text(value, N(field.value).c_str());
                            gtk_box_append(GTK_BOX(row), name);
                            gtk_box_append(GTK_BOX(row), value);
                            GtkWidget* item = gtk_list_box_row_new();
                            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(item), row);
                            Describe(item, field.name + L": " + field.value, field.group);
                            rows.push_back(field);   // first: the header function reads its group
                            gtk_list_box_append(GTK_LIST_BOX(list), item);
                        }
                    gtk_list_box_invalidate_headers(GTK_LIST_BOX(list));
                    text = ListStatus(rows.size(), file.fields.size(), !query.empty());
                }
                gtk_label_set_text(GTK_LABEL(status), N(text).c_str());
                filling = false;
            }
        };

        struct Read
        {
            std::weak_ptr<Inspector> to;
            size_t index;
            FileMetadata file;
        };

        void Build(const std::shared_ptr<Inspector>& self)
        {
            auto& s = *self;
            GApplication* app = g_application_get_default();
            s.window = GTK_WINDOW(app ? gtk_application_window_new(GTK_APPLICATION(app)) : gtk_window_new());
            gtk_window_set_title(s.window, N(WindowTitle(s.paths)).c_str());
            gtk_window_set_default_size(s.window, 760, 560);
            gtk_widget_set_size_request(GTK_WIDGET(s.window), 480, 320);
            gtk_widget_add_css_class(GTK_WIDGET(s.window), "sd-history");
            // The window holds the inspector, and lets it go when it is closed.
            g_object_set_data_full(G_OBJECT(s.window), "sd-inspector", new std::shared_ptr<Inspector>(self), [](gpointer p) {
                auto* held = static_cast<std::shared_ptr<Inspector>*>(p);
                (*held)->stop.request_stop();
                (*held)->window = nullptr;
                delete held;
            });

            GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            gtk_widget_set_margin_start(page, kMargin);
            gtk_widget_set_margin_end(page, kMargin);
            gtk_widget_set_margin_top(page, 16);
            gtk_widget_set_margin_bottom(page, 16);
            // A tab per file, only for several files.
            if (s.paths.size() > 1)
            {
                GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
                gtk_widget_add_css_class(bar, "linked");
                gtk_widget_set_margin_bottom(bar, 12);
                for (size_t i = 0; i < s.paths.size(); ++i)
                {
                    GtkWidget* tab = gtk_toggle_button_new_with_label(N(FileName(s.paths[i])).c_str());
                    if (!s.tabs.empty())
                        gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(tab), GTK_TOGGLE_BUTTON(s.tabs.front()));
                    g_object_set_data(G_OBJECT(tab), "sd-tab", GSIZE_TO_POINTER(i));
                    g_signal_connect(tab, "toggled", G_CALLBACK(+[](GtkToggleButton* b, Inspector* in) {
                                         if (gtk_toggle_button_get_active(b) && !in->filling)
                                         {
                                             in->tab = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(b), "sd-tab"));
                                             in->Fill();
                                         }
                                     }),
                                     &s);
                    s.tabs.push_back(tab);
                    gtk_box_append(GTK_BOX(bar), tab);
                }
                gtk_box_append(GTK_BOX(page), bar);
            }
            s.search = gtk_search_entry_new();
            gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(s.search), N(kSearchHint).c_str());
            gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(s.search), 0);
            Describe(s.search, kSearchName);
            gtk_box_append(GTK_BOX(page), s.search);
            GtkWidget* note = Label(kReadOnlyNote, "caption");
            gtk_widget_add_css_class(note, "dim-label");
            gtk_widget_set_margin_top(note, 8);
            gtk_box_append(GTK_BOX(page), note);

            s.list = gtk_list_box_new();
            gtk_list_box_set_selection_mode(GTK_LIST_BOX(s.list), GTK_SELECTION_MULTIPLE);
            gtk_widget_add_css_class(s.list, "sd-runs");
            gtk_widget_add_css_class(s.list, "sd-fields");
            Describe(s.list, L"Fields", L"Ctrl+C copies the value");
            gtk_list_box_set_header_func(
                GTK_LIST_BOX(s.list),
                [](GtkListBoxRow* row, GtkListBoxRow* before, gpointer data) {
                    const auto* in = static_cast<const Inspector*>(data);
                    const int i = gtk_list_box_row_get_index(row);
                    if (i < 0 || static_cast<size_t>(i) >= in->rows.size() ||
                        (before && i > 0 && in->rows[static_cast<size_t>(i)].group == in->rows[static_cast<size_t>(i) - 1].group))
                    {
                        gtk_list_box_row_set_header(row, nullptr);
                        return;
                    }
                    GtkWidget* header = Label(in->rows[static_cast<size_t>(i)].group, "heading");
                    gtk_widget_add_css_class(header, "sd-day");
                    gtk_list_box_row_set_header(row, header);
                },
                &s, nullptr);
            GtkWidget* scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), s.list);
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
            gtk_widget_set_vexpand(scroll, TRUE);
            GtkWidget* card = gtk_frame_new(nullptr);
            gtk_widget_add_css_class(card, "sd-card");
            gtk_widget_set_margin_top(card, 12);
            gtk_frame_set_child(GTK_FRAME(card), scroll);
            gtk_box_append(GTK_BOX(page), card);

            GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, kGap);
            gtk_widget_set_margin_top(foot, 14);
            s.status = Label(L"", "caption");
            gtk_widget_add_css_class(s.status, "dim-label");
            gtk_widget_set_hexpand(s.status, TRUE);
            GtkWidget* close = gtk_button_new_with_label("Close");
            gtk_actionable_set_action_name(GTK_ACTIONABLE(close), "window.close");
            gtk_box_append(GTK_BOX(foot), s.status);
            gtk_box_append(GTK_BOX(foot), close);
            gtk_box_append(GTK_BOX(page), foot);
            gtk_window_set_child(s.window, page);

            // Copying: Ctrl+C and the menu, as on Windows.
            GSimpleActionGroup* actions = g_simple_action_group_new();
            const auto add = [&](const char* name, CopyKind kind) {
                GSimpleAction* a = g_simple_action_new(name, nullptr);
                g_object_set_data(G_OBJECT(a), "sd-kind", GINT_TO_POINTER(static_cast<int>(kind)));
                g_signal_connect(a, "activate", G_CALLBACK(+[](GSimpleAction* act, GVariant*, Inspector* in) {
                                     in->Copy(static_cast<CopyKind>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(act), "sd-kind"))));
                                 }),
                                 &s);
                g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(a));
                g_object_unref(a);
            };
            add("copy-value", CopyKind::Value);
            add("copy-field", CopyKind::FieldAndValue);
            add("copy-all", CopyKind::All);
            gtk_widget_insert_action_group(GTK_WIDGET(s.window), "inspector", G_ACTION_GROUP(actions));
            g_object_unref(actions);
            GtkEventController* keys = gtk_shortcut_controller_new();
            const auto shortcut = [&](guint key, GdkModifierType mods, const char* action) {
                gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                                     gtk_shortcut_new(gtk_keyval_trigger_new(key, mods), gtk_named_action_new(action)));
            };
            shortcut(GDK_KEY_Escape, GdkModifierType(0), "window.close");
            shortcut(GDK_KEY_c, GDK_CONTROL_MASK, "inspector.copy-value");
            gtk_widget_add_controller(GTK_WIDGET(s.window), keys);
            GtkEventController* find = gtk_shortcut_controller_new();
            gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(find),
                                                 gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_f, GDK_CONTROL_MASK),
                                                                  gtk_callback_action_new(
                                                                      +[](GtkWidget*, GVariant*, gpointer data) -> gboolean {
                                                                          gtk_widget_grab_focus(static_cast<Inspector*>(data)->search);
                                                                          return TRUE;
                                                                      },
                                                                      &s, nullptr)));
            gtk_widget_add_controller(GTK_WIDGET(s.window), find);

            GMenu* menu = g_menu_new();
            GMenu* one = g_menu_new();
            g_menu_append(one, N(kCopyValue).c_str(), "inspector.copy-value");
            g_menu_append(one, N(kCopyField).c_str(), "inspector.copy-field");
            g_menu_append_section(menu, nullptr, G_MENU_MODEL(one));
            GMenu* all = g_menu_new();
            g_menu_append(all, N(kCopyAll).c_str(), "inspector.copy-all");
            g_menu_append_section(menu, nullptr, G_MENU_MODEL(all));
            // On the card, not the list: a list box takes every child for a row.
            GtkWidget* popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
            gtk_widget_set_parent(popover, card);
            gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
            g_object_unref(one);
            g_object_unref(all);
            g_object_unref(menu);
            GtkGesture* right = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
            g_object_set_data(G_OBJECT(right), "sd-popover", popover);
            g_signal_connect(right, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int, double x, double y, Inspector* in) {
                                 // The row under the mouse joins the selection, as a right-click does on Windows.
                                 if (GtkListBoxRow* row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(in->list), static_cast<int>(y));
                                     row && !gtk_list_box_row_is_selected(row))
                                 {
                                     gtk_list_box_unselect_all(GTK_LIST_BOX(in->list));
                                     gtk_list_box_select_row(GTK_LIST_BOX(in->list), row);
                                 }
                                 auto* p = GTK_POPOVER(g_object_get_data(G_OBJECT(g), "sd-popover"));
                                 graphene_point_t onCard;
                                 const graphene_point_t onList = GRAPHENE_POINT_INIT(static_cast<float>(x), static_cast<float>(y));
                                 if (!gtk_widget_compute_point(in->list, gtk_widget_get_parent(GTK_WIDGET(p)), &onList, &onCard))
                                     onCard = onList;
                                 GdkRectangle at;
                                 at.x = static_cast<int>(onCard.x);
                                 at.y = static_cast<int>(onCard.y);
                                 at.width = at.height = 1;
                                 gtk_popover_set_pointing_to(p, &at);
                                 gtk_popover_popup(p);
                             }),
                             &s);
            gtk_widget_add_controller(s.list, GTK_EVENT_CONTROLLER(right));
            g_signal_connect(card, "destroy", G_CALLBACK(+[](GtkWidget*, GtkWidget* p) { gtk_widget_unparent(p); }), popover);

            g_signal_connect_swapped(s.search, "search-changed", G_CALLBACK(+[](Inspector* in) {
                                         if (!in->filling)
                                             in->Fill();
                                     }),
                                     &s);
            if (!s.tabs.empty())
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s.tabs.front()), TRUE);
        }
    }

    void OpenInspector(const std::vector<std::wstring>& files, std::shared_ptr<const FfmpegEngine> ffmpeg)
    {
        if (files.empty())
            return;
        auto self = std::make_shared<Inspector>();
        self->paths = files;
        self->ffmpeg = std::move(ffmpeg);
        self->files.resize(files.size());
        self->loaded.assign(files.size(), false);
        Build(self);
        self->Fill();
        gtk_window_present(self->window);
        gtk_widget_grab_focus(self->search);
        log::Info(L"inspect: {} file(s)", files.size());
        // Read in order on a worker; each file shows as soon as it is read.
        self->worker = std::jthread([weak = std::weak_ptr<Inspector>(self), paths = files, ffmpeg = self->ffmpeg, stop = self->stop.get_token()] {
            for (size_t i = 0; i < paths.size() && !stop.stop_requested(); ++i)
            {
                auto* read = new Read{ weak, i, inspect::ReadMetadata(paths[i], ffmpeg.get(), stop) };
                g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer p) -> gboolean {
                    std::unique_ptr<Read> r(static_cast<Read*>(p));
                    if (auto in = r->to.lock(); in && in->window)
                    {
                        in->files[r->index] = std::move(r->file);
                        in->loaded[r->index] = true;
                        if (r->index == in->tab)
                            in->Fill();
                    }
                    return G_SOURCE_REMOVE;
                }, read, nullptr);
            }
        });
        self->worker.detach();
    }
}
