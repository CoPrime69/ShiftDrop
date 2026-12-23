#pragma once
#include "Ask.h"

#include <gtk/gtk.h>

// The question window in GTK: what a job asks the user (Ask.h), as Windows' question window
// (AskWindow.h) shows it. The question in bold, a line under it, then a password field (with "That
// password didn't work" on a retry), the options to pick one from, or nothing; the buttons at the
// bottom, the first the suggested one and Cancel last. Enter presses the first, Esc is Cancel. Shown
// modally on the UI thread, over the window that asks when there is one; the HWND it hands Ask is
// its GtkWindow, which Presenter::close takes back to close it as Cancel when the job stops.
namespace sd::linuxapp
{
    // For ask::InstallUi.
    ask::Presenter QuestionWindows(GtkApplication* app);
}
