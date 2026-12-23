#pragma once
#include <functional>

typedef struct _GtkApplication GtkApplication;

// The picture editor's window in GTK. The editor itself is the shared one (canvas/EditorView.h), drawn as
// on Windows; here are its window, the mouse and keys, the clipboard and the colour and file dialogs.
namespace sd::linuxapp
{
    // Registers it for canvas::OpenEditorWindow, and the PDF editors' windows (PageWindows.cpp) and the video and
    // audio editor's (MediaWindow.cpp) for theirs.
    // `dark`: do windows look dark now?
    void InstallEditors(GtkApplication* app, std::function<bool()> dark);
    // The accent, or light or dark, changed: the open ones take it on.
    void RefreshEditors();
    // The app quits: they close, and what they wait for (a menu, a dialog) with them.
    void CloseEditors();
}
