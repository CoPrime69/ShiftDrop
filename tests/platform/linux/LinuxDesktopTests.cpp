// The desktop's appearance from the Settings portal (src/platform/linux/DesktopSettings.h), against a
// stand-in portal on a private bus: a current one (ReadOne), an older one (Read only), and none.
#include "DBusTestUtil.h"
#include "platform/linux/DesktopSettings.h"

#include <gtest/gtest.h>

#include <atomic>
#include <string>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Settings
    {
        Connection connection;
        GDBusNodeInfo* info;
        guint owner = 0, object = 0;
        bool owned = false;
        GVariant* accent;   // what accent-color holds
        guint32 scheme = 1;

        Settings(const Bus& bus, bool readOne, GVariant* accentValue) : connection(bus), accent(g_variant_ref_sink(accentValue))
        {
            const std::string xml = std::string(R"xml(<node><interface name="org.freedesktop.portal.Settings">)xml") +
                                    (readOne ? R"xml(<method name="ReadOne"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>)xml" : "") +
                                    R"xml(<method name="Read"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method></interface></node>)xml";
            info = g_dbus_node_info_new_for_xml(xml.c_str(), nullptr);
            static const GDBusInterfaceVTable table = {
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* args, GDBusMethodInvocation* call, gpointer data) {
                    auto* s = static_cast<Settings*>(data);
                    const gchar *space = nullptr, *key = nullptr;
                    g_variant_get(args, "(&s&s)", &space, &key);
                    GVariant* value = std::string_view(key) == "accent-color" ? g_variant_ref(s->accent)
                                      : std::string_view(key) == "color-scheme" ? g_variant_ref_sink(g_variant_new_uint32(s->scheme))
                                                                                : nullptr;
                    if (!value)
                    {
                        g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.portal.Error.NotFound", "no such key");
                        return;
                    }
                    // The older Read wraps the value in one more variant.
                    GVariant* out = std::string_view(method) == "Read" ? g_variant_new_variant(value) : value;
                    g_dbus_method_invocation_return_value(call, g_variant_new("(v)", out));
                    g_variant_unref(value);
                },
                nullptr, nullptr, {}
            };
            object = g_dbus_connection_register_object(connection.c, "/org/freedesktop/portal/desktop", info->interfaces[0], &table, this, nullptr, nullptr);
            owner = g_bus_own_name_on_connection(
                connection.c, "org.freedesktop.portal.Desktop", G_BUS_NAME_OWNER_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, gpointer self) { static_cast<Settings*>(self)->owned = true; }, nullptr, this, nullptr);
            RunUntil([&] { return owned; });
        }
        ~Settings()
        {
            g_bus_unown_name(owner);
            g_dbus_connection_unregister_object(connection.c, object);
            g_dbus_node_info_unref(info);
            g_variant_unref(accent);
        }
    };

    // The sync calls under test block this thread, so the stand-in answers from a thread of its own.
    template <class Test>
    void WithPortal(bool readOne, GVariant* accent, guint32 scheme, Test test)
    {
        Bus bus;
        GMainContext* context = g_main_context_new();
        GMainLoop* loop = g_main_loop_new(context, FALSE);
        std::atomic<Settings*> portal{ nullptr };   // set on the stand-in's thread, read on this one
        std::thread thread([&] {
            g_main_context_push_thread_default(context);
            Settings s(bus, readOne, accent);
            s.scheme = scheme;
            portal = &s;
            g_main_loop_run(loop);
            portal = nullptr;
            g_main_context_pop_thread_default(context);
        });
        while (!portal)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        {
            Connection app(bus);
            test(app.c);
        }
        g_main_loop_quit(loop);
        thread.join();
        g_main_loop_unref(loop);
        g_main_context_unref(context);
    }
}

TEST(LinuxDesktop, AccentAndSchemeFromThePortal)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    for (const bool readOne : { true, false })
        WithPortal(readOne, g_variant_new("(ddd)", 0.20784313976764679, 0.51764708757400513, 0.89411765336990356), 1, [&](GDBusConnection* c) {
            EXPECT_EQ(platform::PortalAccentRgb(c), 0x3584E4u) << readOne;   // GNOME's blue, as the portal sends it
            EXPECT_EQ(platform::PortalPrefersDark(c), true) << readOne;
        });
    WithPortal(true, g_variant_new("(ddd)", 1.0, 0.0, 0.5), 2, [&](GDBusConnection* c) {
        EXPECT_EQ(platform::PortalAccentRgb(c), 0xFF0080u);
        EXPECT_EQ(platform::PortalPrefersDark(c), false);   // 2: prefer light
    });
}

TEST(LinuxDesktop, NoAccentWhenNoneIsSet)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    // The portal's answer when the desktop has no accent: values outside 0..1.
    WithPortal(true, g_variant_new("(ddd)", -1.0, -1.0, -1.0), 0, [&](GDBusConnection* c) {
        EXPECT_EQ(platform::PortalAccentRgb(c), std::nullopt);
        EXPECT_EQ(platform::PortalPrefersDark(c), false);   // 0: no preference
    });
    WithPortal(true, g_variant_new_string("not a colour"), 0, [&](GDBusConnection* c) { EXPECT_EQ(platform::PortalAccentRgb(c), std::nullopt); });
}

TEST(LinuxDesktop, NoPortalNoAnswer)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    EXPECT_EQ(platform::PortalAccentRgb(app.c), std::nullopt);
    EXPECT_EQ(platform::PortalPrefersDark(app.c), std::nullopt);
    EXPECT_EQ(platform::PortalAccentRgb(nullptr), std::nullopt);
}

// The tests never reach the desktop's own session bus: not before a test's private bus, and not after
// it, when GTestDBus has cleared the variables that point away from it (DBusTestUtil.h puts them back).
TEST(LinuxDesktop, TheTestsNeverReachTheDesktopsBus)
{
    const char* address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    ASSERT_NE(address, nullptr);
    const std::string before = address;
    EXPECT_NE(before.find("no-session-bus"), std::string::npos);
    EXPECT_NE(std::string(g_get_user_runtime_dir()).find("sdtest-home"), std::string::npos);
    if (HaveDaemon())
    {
        Bus bus;
        Connection c(bus);
    }
    address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    ASSERT_NE(address, nullptr);
    EXPECT_EQ(std::string(address), before);
    GDBusConnection* session = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    EXPECT_EQ(session, nullptr);
    if (session)
        g_object_unref(session);
}
