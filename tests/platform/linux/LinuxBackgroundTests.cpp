// The Background portal client (src/platform/linux/app/Background.h) against a stand-in portal on a
// private bus: it answers each request on the path the client works out, as xdg-desktop-portal does,
// and keeps what it was asked.
#include "DBusTestUtil.h"
#include "platform/linux/app/Background.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

using namespace sd;
using namespace sd::linuxapp;
using namespace sd::test;

namespace
{
    constexpr const char* kXml = R"xml(<node>
  <interface name="org.freedesktop.portal.Background">
    <method name="RequestBackground"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
    <method name="SetStatus"><arg type="a{sv}" direction="in"/></method>
  </interface>
  <interface name="org.freedesktop.host.portal.Registry">
    <method name="Register"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/></method>
  </interface>
</node>)xml";

    struct Portal
    {
        Connection connection;
        GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kXml, nullptr);
        guint owner = 0, background = 0, registry = 0;
        bool owned = false;
        guint32 answer = 0;            // 0: allowed; 1: the user said no
        bool grantAutostart = true;    // what the portal says it did with autostart
        std::vector<std::string> registered;
        int requests = 0;
        std::string reason, status;
        std::optional<bool> autostart;
        std::vector<std::string> commandline;

        explicit Portal(const Bus& bus) : connection(bus)
        {
            static const GDBusInterfaceVTable table = { &Portal::OnCall, nullptr, nullptr, {} };
            background = g_dbus_connection_register_object(connection.c, "/org/freedesktop/portal/desktop", info->interfaces[0], &table, this, nullptr, nullptr);
            registry = g_dbus_connection_register_object(connection.c, "/org/freedesktop/portal/desktop", info->interfaces[1], &table, this, nullptr, nullptr);
            owner = g_bus_own_name_on_connection(
                connection.c, "org.freedesktop.portal.Desktop", G_BUS_NAME_OWNER_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, gpointer self) { static_cast<Portal*>(self)->owned = true; }, nullptr, this, nullptr);
            RunUntil([&] { return owned; });
        }
        ~Portal()
        {
            g_bus_unown_name(owner);
            for (const guint o : { background, registry })
                g_dbus_connection_unregister_object(connection.c, o);
            g_dbus_node_info_unref(info);
        }

        static void OnCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* args,
                           GDBusMethodInvocation* call, gpointer data)
        {
            auto* p = static_cast<Portal*>(data);
            const std::string_view m = method;
            if (m == "Register")
            {
                const gchar* id = nullptr;
                g_variant_get(args, "(&sa{sv})", &id, nullptr);
                p->registered.push_back(id);
                g_dbus_method_invocation_return_value(call, nullptr);
            }
            else if (m == "SetStatus")
            {
                GVariant* options = g_variant_get_child_value(args, 0);
                const gchar* message = "";
                g_variant_lookup(options, "message", "&s", &message);
                p->status = message;
                g_variant_unref(options);
                g_dbus_method_invocation_return_value(call, nullptr);
            }
            else if (m == "RequestBackground")
            {
                ++p->requests;
                GVariant* options = g_variant_get_child_value(args, 1);
                const gchar *token = "", *reason = "";
                g_variant_lookup(options, "handle_token", "&s", &token);
                g_variant_lookup(options, "reason", "&s", &reason);
                p->reason = reason;
                gboolean autostart = FALSE;
                p->autostart.reset();
                if (g_variant_lookup(options, "autostart", "b", &autostart))
                    p->autostart = autostart;
                p->commandline.clear();
                if (GVariant* argv = g_variant_lookup_value(options, "commandline", G_VARIANT_TYPE("as")))
                {
                    gsize n = 0;
                    const gchar** strv = g_variant_get_strv(argv, &n);
                    p->commandline.assign(strv, strv + n);
                    g_free(strv);
                    g_variant_unref(argv);
                }
                const std::string path = PortalRequestPath(g_dbus_method_invocation_get_sender(call), token);
                g_dbus_method_invocation_return_value(call, g_variant_new("(o)", path.c_str()));
                GVariantBuilder results;
                g_variant_builder_init(&results, G_VARIANT_TYPE("a{sv}"));
                g_variant_builder_add(&results, "{sv}", "background", g_variant_new_boolean(TRUE));
                g_variant_builder_add(&results, "{sv}", "autostart", g_variant_new_boolean(autostart && p->grantAutostart));
                g_dbus_connection_emit_signal(p->connection.c, g_dbus_method_invocation_get_sender(call), path.c_str(), "org.freedesktop.portal.Request",
                                              "Response", g_variant_new("(ua{sv})", p->answer, &results), nullptr);
                g_variant_unref(options);
            }
        }
    };
}

TEST(LinuxBackground, StartAtSignInIsAskedFor)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    Background background(app.c, "io.example.ShiftDrop");
    std::optional<std::optional<BackgroundAnswer>> got;
    background.Request(L"Shows the wheel when you open files with it", true, { "shiftdrop", "--autostart" },
                       [&](std::optional<BackgroundAnswer> a) { got = a; });
    ASSERT_TRUE(RunUntil([&] { return got.has_value(); }));
    ASSERT_TRUE(got->has_value());
    EXPECT_TRUE((*got)->background);
    EXPECT_TRUE((*got)->autostart);
    EXPECT_EQ(portal.registered, std::vector<std::string>{ "io.example.ShiftDrop" });
    EXPECT_EQ(portal.reason, "Shows the wheel when you open files with it");
    EXPECT_EQ(portal.autostart, true);
    EXPECT_EQ(portal.commandline, (std::vector<std::string>{ "shiftdrop", "--autostart" }));

    // Turned off again: no command line, and the app registers only once.
    got.reset();
    background.Request(L"x", false, { "shiftdrop", "--autostart" }, [&](std::optional<BackgroundAnswer> a) { got = a; });
    ASSERT_TRUE(RunUntil([&] { return got.has_value(); }));
    ASSERT_TRUE(got->has_value());
    EXPECT_FALSE((*got)->autostart);
    EXPECT_EQ(portal.autostart, false);
    EXPECT_TRUE(portal.commandline.empty());
    EXPECT_EQ(portal.registered.size(), 1u);
}

TEST(LinuxBackground, TheDesktopMayRefuse)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    {
        // Said yes to the background but not to autostart (a desktop setting): the answer says so.
        portal.grantAutostart = false;
        Background background(app.c, "");
        std::optional<std::optional<BackgroundAnswer>> got;
        background.Request(L"x", true, { "shiftdrop" }, [&](std::optional<BackgroundAnswer> a) { got = a; });
        ASSERT_TRUE(RunUntil([&] { return got.has_value(); }));
        ASSERT_TRUE(got->has_value());
        EXPECT_TRUE((*got)->background);
        EXPECT_FALSE((*got)->autostart);
        EXPECT_TRUE(portal.registered.empty());   // no app id given: no registration
    }
    {
        // The user said no: no answer.
        portal.answer = 1;
        Background background(app.c, "");
        std::optional<std::optional<BackgroundAnswer>> got;
        background.Request(L"x", true, { "shiftdrop" }, [&](std::optional<BackgroundAnswer> a) { got = a; });
        ASSERT_TRUE(RunUntil([&] { return got.has_value(); }));
        EXPECT_FALSE(got->has_value());
    }
}

TEST(LinuxBackground, NoPortalIsNoAnswer)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    Background background(app.c, "io.example.ShiftDrop");
    std::optional<std::optional<BackgroundAnswer>> got;
    background.Request(L"x", true, { "shiftdrop" }, [&](std::optional<BackgroundAnswer> a) { got = a; });
    ASSERT_TRUE(RunUntil([&] { return got.has_value(); }));
    EXPECT_FALSE(got->has_value());
}

TEST(LinuxBackground, AnAnswerAfterItIsGoneIsDropped)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    bool called = false;
    {
        Background background(app.c, "io.example.ShiftDrop");
        background.Request(L"x", true, { "shiftdrop" }, [&](std::optional<BackgroundAnswer>) { called = true; });
    }
    Turn(200);
    EXPECT_FALSE(called);
}

TEST(LinuxBackground, StatusIsCutAtCharactersNotBytes)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    Background background(app.c, "");
    background.SetStatus(L"Ready");
    ASSERT_TRUE(RunUntil([&] { return portal.status == "Ready"; }));
    // 100 two-byte characters: 96 of them, whole.
    background.SetStatus(std::wstring(100, L'\x00e9'));
    ASSERT_TRUE(RunUntil([&] { return portal.status != "Ready"; }));
    EXPECT_EQ(portal.status.size(), 96u * 2u);
    EXPECT_TRUE(g_utf8_validate(portal.status.c_str(), -1, nullptr));
}
