#include "platform/linux/app/DrawnWindow.h"
#include "Brand.h"
#include "Utf.h"

namespace sd::linuxapp
{
    GdkRectangle TallestScreen()
    {
        GListModel* monitors = gdk_display_get_monitors(gdk_display_get_default());
        GdkRectangle tallest{};
        for (guint i = 0; i < g_list_model_get_n_items(monitors); ++i)
        {
            auto* monitor = GDK_MONITOR(g_list_model_get_item(monitors, i));
            GdkRectangle area{};
            gdk_monitor_get_geometry(monitor, &area);
            if (area.height > tallest.height)
                tallest = area;
            g_object_unref(monitor);
        }
        return tallest.height > 0 && tallest.width > 0 ? tallest : GdkRectangle{ 0, 0, 1920, 1080 };
    }

    bool AnimationsOn()
    {
        gboolean on = TRUE;
        g_object_get(gtk_settings_get_default(), "gtk-enable-animations", &on, nullptr);
        return on;
    }

    GtkWindow* NewDrawnWindow(GtkApplication* app, GtkWidget* area)
    {
        auto* window = GTK_WINDOW(gtk_window_new());
        gtk_window_set_application(window, app);
        gtk_window_set_title(window, Narrow(SD_NAME).c_str());
        gtk_window_set_decorated(window, FALSE);
        gtk_window_set_resizable(window, FALSE);
        gtk_widget_add_css_class(GTK_WIDGET(window), "wheel");   // Style.cpp: nothing drawn behind it
        gtk_widget_set_focusable(area, TRUE);
        gtk_window_set_child(window, area);
        return window;
    }
}
