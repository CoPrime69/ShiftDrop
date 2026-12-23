#pragma once
#include "platform/linux/app/Portal.h"

#include <gio/gio.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

// Running in the background and starting at sign-in, through the desktop's Background portal
// (org.freedesktop.portal.Background): the Linux side of "Start with Windows". The portal writes the
// autostart entry itself (~/.config/autostart), and the desktop lists the app among those running in
// the background, with the status line SetStatus gives.
namespace sd::linuxapp
{
    struct BackgroundAnswer
    {
        bool background = false;   // may keep running with no window open
        bool autostart = false;    // starts at sign-in
    };

    class Background
    {
    public:
        // `appId` registers the app with the portal first, as an app that isn't a Flatpak must; empty
        // to leave that out. Calls come on the main context that is the thread's default when this is
        // made.
        Background(GDBusConnection* bus, std::string appId);

        // Asks to keep running in the background, and to start at sign-in with `commandline` (when
        // `autostart`) or not to. `done` gets the answer, or nothing when the portal is missing or
        // failed. The desktop may ask the user the first time.
        void Request(const std::wstring& reason, bool autostart, std::vector<std::string> commandline,
                     std::function<void(std::optional<BackgroundAnswer>)> done);
        // The line the desktop shows under the app in its list of background apps (at most 96
        // characters). Nothing happens without a portal that has it (version 2).
        void SetStatus(const std::wstring& message);

    private:
        void Registered(std::function<void()> next);

        PortalClient m_portal;
        std::string m_appId;
        bool m_registered = false;
    };
}
