// The PDF editors' windows in GTK (ViewWindow.h), with the shared page view (pdf/PageView.h) or Merge's list
// (pdf/MergeView.h) in them. Here are the menu, the file dialog and the question before closing.
#include "pdf/PageEditors.h"
#include "platform/linux/app/ViewWindow.h"

namespace sd::linuxapp
{
    namespace
    {
        // "Shift+R" as GTK writes a key: it shows it as the desktop does.
        std::string KeyName(std::string key)
        {
            std::string held;
            for (const auto& [from, to] : { std::pair{ "Shift+", "<Shift>" }, std::pair{ "Ctrl+", "<Control>" } })
                if (key.starts_with(from))
                {
                    key.erase(0, std::string_view(from).size());
                    held += to;
                }
            return held + (key == "Del" ? "Delete" : key == "Enter" ? "Return" : key);
        }

        GMenu* MakeMenu(const std::vector<pdf::MenuItem>& items)
        {
            GMenu* menu = g_menu_new();
            GMenu* group = g_menu_new();
            const auto end = [&] {
                if (g_menu_model_get_n_items(G_MENU_MODEL(group)))
                    g_menu_append_section(menu, nullptr, G_MENU_MODEL(group));
                g_object_unref(group);
            };
            for (const auto& item : items)
            {
                if (item.text.empty())
                {
                    end();
                    group = g_menu_new();
                    continue;
                }
                const size_t tab = item.text.find(L'\t');
                GMenuItem* line = g_menu_item_new(Narrow(item.text.substr(0, tab)).c_str(), nullptr);
                if (!item.items.empty() && item.enabled)
                {
                    GMenu* own = MakeMenu(item.items);
                    g_menu_item_set_submenu(line, G_MENU_MODEL(own));
                    g_object_unref(own);
                }
                else
                    g_menu_item_set_action_and_target(line, item.enabled ? "menu.pick" : "menu.off", "i", item.id);
                if (tab != std::wstring::npos)
                    g_menu_item_set_attribute(line, "accel", "s", KeyName(Narrow(item.text.substr(tab + 1))).c_str());
                g_menu_append_item(group, line);
                g_object_unref(line);
            }
            end();
            return menu;
        }

        class PageWindow final : public ViewWindow<pdf::PageHost>
        {
        public:
            explicit PageWindow(pdf::PageViewRequest request)
            {
                const bool small = request.kind == pdf::PageViewKind::Organize;
                m_view = pdf::MakePageView(std::move(request), *this);
                SizeTo(small ? 900 : 1240, small ? 640 : 820, small ? 560 : 760, small ? 400 : 500);
            }
            explicit PageWindow(pdf::MergeRequest request)
            {
                m_view = pdf::MakeMergeView(std::move(request), *this);
                SizeTo(560, 460, 380, 300);
            }

        private:
            ~PageWindow() override = default;

            int Menu(const std::vector<pdf::MenuItem>& items, D2D1_POINT_2F at) override
            {
                if (m_asking || m_closed)
                    return 0;
                struct Waiting
                {
                    GMainLoop* loop;
                    int picked = 0;
                } waiting{ g_main_loop_new(nullptr, FALSE) };
                GSimpleActionGroup* actions = g_simple_action_group_new();
                GSimpleAction* pick = g_simple_action_new("pick", G_VARIANT_TYPE_INT32);
                g_signal_connect(pick, "activate", G_CALLBACK(+[](GSimpleAction*, GVariant* id, Waiting* w) { w->picked = g_variant_get_int32(id); }), &waiting);
                g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(pick));
                GSimpleAction* off = g_simple_action_new("off", G_VARIANT_TYPE_INT32);
                g_simple_action_set_enabled(off, FALSE);
                g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(off));

                GMenu* model = MakeMenu(items);
                GtkWidget* menu = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(model), GTK_POPOVER_MENU_NESTED);
                g_object_unref(model);
                gtk_widget_insert_action_group(menu, "menu", G_ACTION_GROUP(actions));
                gtk_widget_set_parent(menu, m_over);
                gtk_popover_set_has_arrow(GTK_POPOVER(menu), FALSE);
                gtk_widget_set_halign(menu, GTK_ALIGN_START);
                const GdkRectangle here{ static_cast<int>(std::lround(at.x)), static_cast<int>(std::lround(at.y)), 1, 1 };
                gtk_popover_set_pointing_to(GTK_POPOVER(menu), &here);
                // It closes before what was chosen in it is done: wait for that too.
                g_signal_connect(menu, "closed", G_CALLBACK(+[](GtkPopover*, Waiting* w) {
                                     g_idle_add_once([](gpointer data) { g_main_loop_quit(static_cast<GMainLoop*>(data)); }, w->loop);
                                 }), &waiting);
                // Closing the window closes it.
                m_asking = g_cancellable_new();
                g_signal_connect_object(m_asking, "cancelled", G_CALLBACK(+[](GCancellable*, GtkPopover* popover) { gtk_popover_popdown(popover); }), menu, static_cast<GConnectFlags>(0));
                gtk_popover_popup(GTK_POPOVER(menu));
                g_main_loop_run(waiting.loop);
                g_main_loop_unref(waiting.loop);
                gtk_widget_unparent(menu);
                g_object_unref(pick);
                g_object_unref(off);
                g_object_unref(actions);
                g_clear_object(&m_asking);
                if (m_closed)
                    return 0;
                gtk_widget_grab_focus(m_area);
                return waiting.picked;
            }
            bool PickPdfs(std::vector<std::wstring>& files) override { return PickFiles(L"Add PDFs", L"PDF files", L"*.pdf", files); }
            bool ConfirmDiscard(const std::wstring&) override
            {
                GtkAlertDialog* ask = gtk_alert_dialog_new("Close without saving?");
                gtk_alert_dialog_set_detail(ask, "Your changes to the pages will be lost.");
                const char* buttons[] = { "Cancel", "Close without saving", nullptr };
                gtk_alert_dialog_set_buttons(ask, buttons);
                gtk_alert_dialog_set_cancel_button(ask, 0);
                gtk_alert_dialog_set_default_button(ask, 0);
                int chosen = 0;
                Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gtk_alert_dialog_choose(ask, m_window, stop, done, data); },
                    [&](GAsyncResult* result) { chosen = gtk_alert_dialog_choose_finish(ask, result, nullptr); });
                g_object_unref(ask);
                return chosen == 1 && !m_closed;
            }
            D2D1_SIZE_F DragDistance() const override
            {
                int pixels = 8;
                g_object_get(gtk_widget_get_settings(m_area), "gtk-dnd-drag-threshold", &pixels, nullptr);
                return { static_cast<float>(pixels), static_cast<float>(pixels) };
            }
            void Enable(bool on) override
            {
                gtk_widget_set_sensitive(GTK_WIDGET(m_window), on);
                if (on)
                {
                    gtk_window_present(m_window);
                    gtk_widget_grab_focus(m_area);
                }
            }
            void Show(bool) override
            {
                gtk_window_present(m_window);
                gtk_widget_grab_focus(m_area);
            }
            bool OpenPages(pdf::PageViewRequest request) override { return pdf::OpenPageView(std::move(request)); }
        };
    }
}

namespace sd::pdf
{
    bool OpenPageView(PageViewRequest request)
    {
        (new linuxapp::PageWindow(std::move(request)))->Open(nullptr);   // owns itself
        return true;
    }

    bool OpenMergeList(MergeRequest request)
    {
        const bool shown = !request.edit;
        (new linuxapp::PageWindow(std::move(request)))->Open(nullptr, shown);
        return true;
    }
}
