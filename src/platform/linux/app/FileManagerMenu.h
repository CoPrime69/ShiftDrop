#pragma once
#include <functional>
#include <string>
#include <vector>

// Settings › Right-click menu entry on Linux: ShiftDrop in the file manager's own menu, on any file or
// folder, as Windows' is in File Explorer's. GNOME Files, Nemo and Caja run the scripts in a folder of
// the user's (right-click › Scripts); Dolphin has service menus. Only files of ours are ever written or
// removed: one the user made under the same name stays as it is. In GNOME Files the entry has a shortcut
// too, Ctrl+Alt+Space, as Windows' has in File Explorer (there with Shift, which Files takes for itself).
namespace sd::linuxapp
{
    class FileManagerMenu
    {
    public:
        // `data` and `config`: the user's XDG folders. `installed`: is this program there?
        FileManagerMenu(std::string data, std::string config, std::function<bool(const char* program)> installed);
        static FileManagerMenu OfThisUser();

        // The held click in GNOME Files (files/HoldToOpen.cpp): is it installed, and is it on ([Files]
        // HoldToOpen in settings.ini, which it reads too)?
        static bool HoldInstalled();
        static bool HoldOn();
        static void SetHold(bool on);

        bool On() const;
        // Adds the entry to each file manager there is, starting `program`; false: it couldn't (logged).
        bool Add(const std::string& program);
        void Remove();

    private:
        struct Entry
        {
            std::string path;
            bool scripts;      // a script, not a service menu
            bool wanted;       // its file manager is installed
        };
        void Shortcut(bool on);   // of the script in GNOME Files

        std::vector<Entry> m_entries;
        std::string m_shortcuts;  // its file of them, a line each
    };
}
