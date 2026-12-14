// The Settings portal's appearance keys (DesktopSettings.h). ReadOne gives the value itself (portal
// version 2, 2023); an older portal has only Read, which wraps it in one more variant.
#include "platform/linux/DesktopSettings.h"

#include <cmath>

namespace sd::platform
{
    namespace
    {
        constexpr int kTimeoutMs = 500;   // the portal answers at once, or isn't there

        // The value of org.freedesktop.appearance's `key`, or nullptr.
        GVariant* Read(GDBusConnection* bus, const char* key)
        {
            if (!bus)
                return nullptr;
            const auto call = [&](const char* method) {
                return g_dbus_connection_call_sync(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                   "org.freedesktop.portal.Settings", method, g_variant_new("(ss)", "org.freedesktop.appearance", key),
                                                   G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, kTimeoutMs, nullptr, nullptr);
            };
            bool wrapped = false;
            GVariant* reply = call("ReadOne");
            if (!reply)
            {
                reply = call("Read");
                wrapped = true;
            }
            if (!reply)
                return nullptr;
            GVariant* value = nullptr;
            g_variant_get(reply, "(v)", &value);
            g_variant_unref(reply);
            if (wrapped && value && g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT))
            {
                GVariant* inner = g_variant_get_variant(value);
                g_variant_unref(value);
                value = inner;
            }
            return value;
        }
    }

    std::optional<uint32_t> PortalAccentRgb(GDBusConnection* bus)
    {
        GVariant* value = Read(bus, "accent-color");
        if (!value)
            return std::nullopt;
        std::optional<uint32_t> rgb;
        if (g_variant_is_of_type(value, G_VARIANT_TYPE("(ddd)")))
        {
            double r = -1, g = -1, b = -1;
            g_variant_get(value, "(ddd)", &r, &g, &b);
            const auto in = [](double v) { return v >= 0.0 && v <= 1.0; };
            if (in(r) && in(g) && in(b))
            {
                const auto byte = [](double v) { return static_cast<uint32_t>(std::lround(v * 255.0)); };
                rgb = byte(r) << 16 | byte(g) << 8 | byte(b);
            }
        }
        g_variant_unref(value);
        return rgb;
    }

    std::optional<bool> PortalPrefersDark(GDBusConnection* bus)
    {
        GVariant* value = Read(bus, "color-scheme");
        if (!value)
            return std::nullopt;
        std::optional<bool> dark;
        if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
            dark = g_variant_get_uint32(value) == 1;   // 0: no preference, 1: dark, 2: light
        g_variant_unref(value);
        return dark;
    }
}
