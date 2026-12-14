#pragma once
#include "TrayMenu.h"

#include <gio/gio.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// The tray icon on Linux: a StatusNotifierItem, the D-Bus protocol every Linux tray host speaks (KDE
// Plasma, GNOME's AppIndicator extension, Xfce, Cinnamon, waybar...), with its menu exported as
// com.canonical.dbusmenu. All of it over GDBus, so nothing beyond GLib is needed (libappindicator's
// menus are GTK3, which can't share a process with GTK4). The menu is the one Windows shows
// (TrayMenu.h): a ticked entry gets a checkmark and an unticked one none, as on Windows, and a radio
// entry a radio toggle. dbusmenu has no default entry, so the bold of Windows' update offer is lost.
namespace sd::linuxapp
{
    struct TrayIconSpec
    {
        std::wstring id;         // the item's Id: the app's
        std::wstring title;      // its name, for hosts that show one
        std::wstring iconName;   // an icon theme name
        std::wstring tooltip;
    };

    class StatusNotifier
    {
    public:
        // Exports the item and its menu on `bus` and registers them with the tray host (the
        // StatusNotifierWatcher), now and whenever a host appears again (a shell restart). The calls
        // come on the main context that is the thread's default when this is made: `chosen` with a
        // menu entry's command (its IDM_* id), `activated` when a host that doesn't show the menu for a
        // click (ItemIsMenu) calls Activate instead. One per connection at a time: its objects have
        // fixed paths.
        StatusNotifier(GDBusConnection* bus, TrayIconSpec spec, std::function<void(UINT command)> chosen, std::function<void()> activated);
        ~StatusNotifier();
        StatusNotifier(const StatusNotifier&) = delete;
        StatusNotifier& operator=(const StatusNotifier&) = delete;

        // Is the icon shown? The watcher took it and says a host (a panel that shows items) is there;
        // a watcher can run with none. Without one (stock GNOME), the app shows another way in.
        bool HostSeen() const;
        // Replaces the menu; the host asks for it again.
        void SetMenu(std::vector<TrayMenuItem> menu);
        void SetTooltip(const std::wstring& text);
        // The bus name the item is exported under ("org.kde.StatusNotifierItem-<pid>-1").
        const std::string& BusName() const;

        static constexpr const char* kItemPath = "/StatusNotifierItem";
        static constexpr const char* kMenuPath = "/MenuBar";

        struct State;   // what the D-Bus handlers work on

    private:
        std::unique_ptr<State> m;
    };

    // The dbusmenu "label" of a menu entry: UTF-8, with '_' doubled, since a single one marks the
    // access key.
    std::string DbusMenuLabel(const std::wstring& label);
}
