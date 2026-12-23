// Applying the Linux windows' style sheet (Style.h); StyleSheet() is in Style.cpp.
#include "platform/linux/app/Style.h"

#include <gtk/gtk.h>

namespace sd::linuxapp
{
    void ApplyStyle(GdkDisplay* display, const accent::Variants& accent, bool dark)
    {
        static GtkCssProvider* provider = nullptr;
        if (!provider)
        {
            provider = gtk_css_provider_new();
            gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        }
        gtk_css_provider_load_from_string(provider, StyleSheet(accent, dark).c_str());
        g_object_set(gtk_settings_get_for_display(display), "gtk-application-prefer-dark-theme", dark, nullptr);
    }
}
