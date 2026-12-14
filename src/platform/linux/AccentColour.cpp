// The Linux side of accent::WindowsRgb (Accent.h): the desktop's accent colour, from the Settings
// portal (platform/linux/DesktopSettings.h), as Windows reads the user's accent. Where the desktop has
// none (no portal, or GNOME before 47), GNOME's default blue, as Windows' default blue is the fallback
// there.
#include "Accent.h"
#include "platform/linux/DesktopSettings.h"

namespace sd::accent
{
    uint32_t WindowsRgb()
    {
        GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        const auto rgb = platform::PortalAccentRgb(bus);
        if (bus)
            g_object_unref(bus);
        return rgb.value_or(0x3584E4);
    }
}
