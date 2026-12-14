#pragma once
#include "platform/linux/app/Portal.h"

#include <gio/gio.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Keyboard shortcuts that work whichever app has the focus, on Wayland too, through the desktop's
// GlobalShortcuts portal (GNOME 48 and later, KDE Plasma 5.27 and later). The desktop asks the user to
// confirm each key, or pick another, in its own dialog the first time; the app never sees other apps'
// keys.
namespace sd::linuxapp
{
    struct Shortcut
    {
        std::string id;                 // what Activated reports ("open-shelf")
        std::wstring description;       // shown in the desktop's dialog and settings
        std::string preferredTrigger;   // the XDG shortcut format, "CTRL+ALT+D"; the user may change it
    };

    class GlobalShortcuts
    {
    public:
        // Asks the portal on `bus` for a session and binds `shortcuts` in it. `ready` is called once
        // with whether that worked (false: no such portal, or the user said no); then `activated` with
        // a shortcut's id each time it is pressed. Calls come on the main context that is the thread's
        // default when this is made. `appId` registers the app with the portal first, as an app that
        // isn't a Flatpak must ("io.github.CoPrime69.ShiftDrop"); empty to leave that out.
        GlobalShortcuts(GDBusConnection* bus, std::string appId, std::vector<Shortcut> shortcuts, std::function<void(bool ok)> ready,
                        std::function<void(const std::string& id)> activated);
        ~GlobalShortcuts();   // closes the session: the keys stop
        GlobalShortcuts(const GlobalShortcuts&) = delete;
        GlobalShortcuts& operator=(const GlobalShortcuts&) = delete;

        struct State;   // what the D-Bus callbacks work on

    private:
        std::unique_ptr<State> m;
    };
}
