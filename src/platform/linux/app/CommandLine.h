#pragma once
#include <string>
#include <vector>

// What the Linux app was started with. A second start hands its command line to the copy already
// running (GApplication), which acts on it: so "shiftdrop --wheel a.png" from the file manager's
// Open With opens the running copy's wheel on a.png.
namespace sd::linuxapp
{
    struct CommandLine
    {
        bool autostart = false;            // --autostart: started at sign-in, so no window opens
        bool quit = false;                 // --quit: the running copy quits
        bool drag = false;                 // --drag: the wheel, for files being dragged (the GNOME Shell extension)
        bool shelf = false;                // --shelf [FILE...]: the Float shelf in front, with the files on it
        std::vector<std::string> files;    // --wheel FILE... (or FILE... alone): absolute paths
        std::string error;                 // not empty: the arguments made no sense, and why
    };

    // `args` without the program's name; relative paths are taken from `cwd`, the caller's folder
    // (not the running copy's). file:// URIs, as a desktop entry's %U gives, become paths.
    CommandLine ParseCommandLine(const std::vector<std::string>& args, const std::string& cwd);
}
