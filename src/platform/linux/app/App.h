#pragma once

// The Linux app: a GtkApplication, so one copy runs per user session and a second start hands its
// command line to it. It stays running with no window open (the tray, or the desktop's list of
// background apps, is how you reach it) until Quit.
namespace sd::linuxapp
{
    // The app's ID: its D-Bus name, its desktop entry's name and its icon's.
    inline constexpr char kAppId[] = "io.github.CoPrime69.ShiftDrop";

    int RunApp(int argc, char** argv);
}
