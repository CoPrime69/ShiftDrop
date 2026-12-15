// The Settings portal's appearance keys (DesktopSettings.h). ReadOne gives the value itself (portal
// version 2, 2023); an older portal has only Read, which wraps it in one more variant.
#include "platform/linux/DesktopSettings.h"
#include "Log.h"
#include "Utf.h"

#include <cmath>

namespace sd::platform
{
    namespace
    {
        // A running portal answers within milliseconds; the first call may also start it (D-Bus
        // activation), which can take a second.
        constexpr int kTimeoutMs = 2000;
        constexpr const char* kRegistryAsked = "sd-portal-registry-asked";

        bool IsUnknownMethod(const GError* error)
        {
            return error && g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD);
        }

        // The value of org.freedesktop.appearance's `key`, or nullptr.
        GVariant* Read(GDBusConnection* bus, const char* key)
        {
            if (!bus)
                return nullptr;
            const auto call = [&](const char* method, GError** error) {
                return g_dbus_connection_call_sync(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                   "org.freedesktop.portal.Settings", method, g_variant_new("(ss)", "org.freedesktop.appearance", key),
                                                   G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, kTimeoutMs, nullptr, error);
            };
            bool wrapped = false;
            GError* error = nullptr;
            GVariant* reply = call("ReadOne", &error);
            // Only a portal without ReadOne (before version 2) is asked again with Read: no portal, a
            // key it doesn't have or a timeout would give the same answer twice as slowly.
            if (!reply && IsUnknownMethod(error))
            {
                reply = call("Read", nullptr);
                wrapped = true;
            }
            g_clear_error(&error);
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

    bool AskedPortalRegistry(GDBusConnection* bus)
    {
        return bus && g_object_get_data(G_OBJECT(bus), kRegistryAsked) != nullptr;
    }

    void MarkPortalRegistryAsked(GDBusConnection* bus)
    {
        if (bus)
            g_object_set_data(G_OBJECT(bus), kRegistryAsked, GINT_TO_POINTER(1));
    }

    bool RegisterWithPortal(GDBusConnection* bus, const std::string& appId)
    {
        if (!bus || AskedPortalRegistry(bus))
            return bus != nullptr;
        MarkPortalRegistryAsked(bus);
        GError* error = nullptr;
        GVariant* reply = g_dbus_connection_call_sync(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                      "org.freedesktop.host.portal.Registry", "Register",
                                                      g_variant_new("(s@a{sv})", appId.c_str(), g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0)),
                                                      nullptr, G_DBUS_CALL_FLAGS_NONE, kTimeoutMs, nullptr, &error);
        if (reply)
            g_variant_unref(reply);
        else
            log::Warn(L"portal: registering {} failed: {}", Widen(appId), Widen(error ? error->message : "no answer"));
        g_clear_error(&error);
        return reply != nullptr;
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
