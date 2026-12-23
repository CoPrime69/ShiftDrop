// The Linux windows' style sheet (src/platform/linux/app/Style.h): the accent GTK draws with is
// ShiftDrop's tone for the theme, with the text that reads on it.
#include "platform/linux/app/Style.h"

#include <gtk/gtk.h>
#include <gtest/gtest.h>

using namespace sd;
using namespace sd::linuxapp;

TEST(LinuxStyle, TheAccentIsShiftDrops)
{
    const accent::Variants tones{ 0x0B7A69, 0x2DD4B4, 0x0A6B5C };
    const auto light = StyleSheet(tones, false);
    EXPECT_NE(light.find("@define-color accent_bg_color #0A6B5C;"), std::string::npos);
    EXPECT_NE(light.find("@define-color accent_fg_color #FFFFFF;"), std::string::npos);
    const auto dark = StyleSheet(tones, true);
    EXPECT_NE(dark.find("@define-color accent_bg_color #2DD4B4;"), std::string::npos);
    EXPECT_NE(dark.find("@define-color accent_fg_color #15171E;"), std::string::npos);
}

// GTK reads all of it: a rule it can't parse would be dropped without a word.
TEST(LinuxStyle, GtkParsesIt)
{
    for (const bool dark : { false, true })
    {
        GtkCssProvider* provider = gtk_css_provider_new();
        int errors = 0;
        g_signal_connect(provider, "parsing-error", G_CALLBACK(+[](GtkCssProvider*, GtkCssSection* section, GError* error, int* count) {
                             ++*count;
                             char* where = gtk_css_section_to_string(section);
                             ADD_FAILURE() << where << ": " << error->message;
                             g_free(where);
                         }),
                         &errors);
        gtk_css_provider_load_from_string(provider, StyleSheet(accent::Variants{ 0x0B7A69, 0x2DD4B4, 0x0A6B5C }, dark).c_str());
        EXPECT_EQ(errors, 0);
        g_object_unref(provider);
    }
}
