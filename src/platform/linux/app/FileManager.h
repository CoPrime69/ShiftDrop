#pragma once
#include <gio/gio.h>

#include <functional>
#include <string>
#include <vector>

// Showing files in the file manager with them selected, the Linux side of shelf::ShowInFolder: the
// org.freedesktop.FileManager1 interface that GNOME Files, Dolphin, Nemo, Caja and Thunar all have.
namespace sd::linuxapp
{
    // The file URIs to show, in order: those in the first four folders the files are in, as Windows
    // opens at most four Explorer windows. Names that aren't valid UTF-8 can't reach here (the app
    // turns them away), and every other character is escaped as a URI needs.
    std::vector<std::string> RevealUris(const std::vector<std::wstring>& files);

    // Asks the file manager on `bus` to show `files`, then `done` with whether one took the call; no
    // file manager, a failed call or no files is false. The call comes on the main context that is
    // the thread's default.
    void ShowInFileManager(GDBusConnection* bus, const std::vector<std::wstring>& files, std::function<void(bool shown)> done);
}
