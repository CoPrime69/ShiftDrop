#pragma once
#include <gio/gio.h>

#include <cstdint>
#include <optional>
#include <string>

// The desktop's appearance, from the Settings portal (org.freedesktop.appearance), which GNOME and KDE
// Plasma both provide: the user's accent colour (GNOME 47 and later) and whether they prefer dark.
//
// An app that isn't a Flatpak tells the portals which app it is (RegisterWithPortal) before it uses
// any of them on a connection, these reads included: the portal ties a connection to an app the first
// time it is used, to no app at all when it hasn't been told, and then refuses what needs one (global
// shortcuts).
namespace sd::platform
{
    // Registers `appId` with the portals on `bus` (org.freedesktop.host.portal.Registry), waiting for
    // the answer. Once per connection: a later call (or PortalClient::Register) asks nothing and returns
    // true. False when the portal refused or has no Registry (before xdg-desktop-portal 1.19, which goes
    // on without it); the reason is logged.
    bool RegisterWithPortal(GDBusConnection* bus, const std::string& appId);
    // Has RegisterWithPortal (or PortalClient::Register) asked on this connection already?
    bool AskedPortalRegistry(GDBusConnection* bus);
    void MarkPortalRegistryAsked(GDBusConnection* bus);

    // The accent as 0xRRGGBB, or nothing when the desktop has none (no portal, an older one, or none
    // set: the portal then gives values outside 0..1).
    std::optional<uint32_t> PortalAccentRgb(GDBusConnection* bus);
    // True for "prefer dark", false for "prefer light" or "no preference", nothing without a portal.
    std::optional<bool> PortalPrefersDark(GDBusConnection* bus);
}
