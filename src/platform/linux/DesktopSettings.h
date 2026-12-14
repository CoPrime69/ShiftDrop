#pragma once
#include <gio/gio.h>

#include <cstdint>
#include <optional>

// The desktop's appearance, from the Settings portal (org.freedesktop.appearance), which GNOME and KDE
// Plasma both provide: the user's accent colour (GNOME 47 and later) and whether they prefer dark.
namespace sd::platform
{
    // The accent as 0xRRGGBB, or nothing when the desktop has none (no portal, an older one, or none
    // set: the portal then gives values outside 0..1).
    std::optional<uint32_t> PortalAccentRgb(GDBusConnection* bus);
    // True for "prefer dark", false for "prefer light" or "no preference", nothing without a portal.
    std::optional<bool> PortalPrefersDark(GDBusConnection* bus);
}
