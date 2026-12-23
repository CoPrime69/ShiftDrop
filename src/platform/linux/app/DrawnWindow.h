#pragma once
#include <gtk/gtk.h>

// What the windows that draw themselves share: the wheel and a job's panel.
namespace sd::linuxapp
{
    // The closest free fonts to Segoe UI Variable that the desktop may have.
    inline constexpr char kDrawnFonts[] = "Adwaita Sans, Inter, Cantarell, Noto Sans, sans-serif";

    // The wheel's window, by which the GNOME Shell extension knows it: the one that opens at the mouse.
    inline constexpr char kWheelTitle[] = "ShiftDrop wheel";

    // The size of the tallest screen, in DIPs: a window isn't on one yet when its own size is picked.
    GdkRectangle TallestScreen();
    bool AnimationsOn();
    // An undecorated window of fixed size with nothing drawn behind `area`, its only child (Style.cpp).
    GtkWindow* NewDrawnWindow(GtkApplication* app, GtkWidget* area);
}
