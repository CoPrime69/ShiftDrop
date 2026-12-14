// The GlobalShortcuts portal client (src/platform/linux/app/GlobalShortcuts.h) against a stand-in portal
// on a private bus: it answers each request on the path the client works out, as xdg-desktop-portal
// does, and keeps what it was asked.
#include "DBusTestUtil.h"
#include "platform/linux/app/GlobalShortcuts.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

using namespace sd;
using namespace sd::linuxapp;
using namespace sd::test;

namespace
{
    constexpr const char* kXml = R"xml(<node>
  <interface name="org.freedesktop.portal.GlobalShortcuts">
    <method name="CreateSession"><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
    <method name="BindShortcuts"><arg type="o" direction="in"/><arg type="a(sa{sv})" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  </interface>
  <interface name="org.freedesktop.host.portal.Registry">
    <method name="Register"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/></method>
  </interface>
  <interface name="org.freedesktop.portal.Session">
    <method name="Close"/>
  </interface>
</node>)xml";

    struct Portal
    {
        Connection connection;
        GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kXml, nullptr);
        guint owner = 0, desktop = 0, registry = 0, session = 0;
        bool owned = false;
        guint32 bindAnswer = 0;   // 0: the user said yes; 1: no
        std::string registered, sessionPath, caller;
        std::map<std::string, std::pair<std::string, std::string>> bound;   // id -> description, preferred trigger
        bool closed = false;

        explicit Portal(const Bus& bus) : connection(bus)
        {
            static const GDBusInterfaceVTable table = { &Portal::OnCall, nullptr, nullptr, {} };
            desktop = g_dbus_connection_register_object(connection.c, "/org/freedesktop/portal/desktop", info->interfaces[0], &table, this, nullptr, nullptr);
            registry = g_dbus_connection_register_object(connection.c, "/org/freedesktop/portal/desktop", info->interfaces[1], &table, this, nullptr, nullptr);
            owner = g_bus_own_name_on_connection(
                connection.c, "org.freedesktop.portal.Desktop", G_BUS_NAME_OWNER_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, gpointer self) { static_cast<Portal*>(self)->owned = true; }, nullptr, this, nullptr);
            RunUntil([&] { return owned; });
        }
        ~Portal()
        {
            g_bus_unown_name(owner);
            for (const guint o : { desktop, registry, session })
                if (o)
                    g_dbus_connection_unregister_object(connection.c, o);
            g_dbus_node_info_unref(info);
        }

        // The request's path, as the client also works it out, answered at once.
        void Respond(GDBusMethodInvocation* call, GVariant* options, guint32 code, GVariant* results)
        {
            const gchar* token = nullptr;
            g_variant_lookup(options, "handle_token", "&s", &token);
            const std::string path = PortalRequestPath(g_dbus_method_invocation_get_sender(call), token ? token : "");
            g_dbus_method_invocation_return_value(call, g_variant_new("(o)", path.c_str()));
            g_dbus_connection_emit_signal(connection.c, g_dbus_method_invocation_get_sender(call), path.c_str(), "org.freedesktop.portal.Request",
                                          "Response", g_variant_new("(u@a{sv})", code, results), nullptr);
        }

        static void OnCall(GDBusConnection*, const gchar* sender, const gchar*, const gchar* interface, const gchar* method, GVariant* args,
                           GDBusMethodInvocation* call, gpointer data)
        {
            auto* p = static_cast<Portal*>(data);
            const std::string_view m = method;
            p->caller = sender;
            if (std::string_view(interface) == "org.freedesktop.portal.Session" && m == "Close")
            {
                p->closed = true;
                g_dbus_method_invocation_return_value(call, nullptr);
            }
            else if (m == "Register")
            {
                const gchar* id = nullptr;
                g_variant_get(args, "(&sa{sv})", &id, nullptr);
                p->registered = id;
                g_dbus_method_invocation_return_value(call, nullptr);
            }
            else if (m == "CreateSession")
            {
                GVariant* options = g_variant_get_child_value(args, 0);
                const gchar* token = nullptr;
                g_variant_lookup(options, "session_handle_token", "&s", &token);
                p->sessionPath = "/org/freedesktop/portal/desktop/session/x/" + std::string(token ? token : "");
                static const GDBusInterfaceVTable table = { &Portal::OnCall, nullptr, nullptr, {} };
                p->session = g_dbus_connection_register_object(p->connection.c, p->sessionPath.c_str(), p->info->interfaces[2], &table, p, nullptr, nullptr);
                GVariantBuilder results;
                g_variant_builder_init(&results, G_VARIANT_TYPE("a{sv}"));
                g_variant_builder_add(&results, "{sv}", "session_handle", g_variant_new_string(p->sessionPath.c_str()));
                p->Respond(call, options, 0, g_variant_builder_end(&results));
                g_variant_unref(options);
            }
            else if (m == "BindShortcuts")
            {
                GVariant* list = g_variant_get_child_value(args, 1);
                GVariant* options = g_variant_get_child_value(args, 3);
                GVariantIter iter;
                g_variant_iter_init(&iter, list);
                const gchar* id = nullptr;
                GVariant* props = nullptr;
                while (g_variant_iter_loop(&iter, "(&s@a{sv})", &id, &props))
                {
                    const gchar *description = "", *trigger = "";
                    g_variant_lookup(props, "description", "&s", &description);
                    g_variant_lookup(props, "preferred_trigger", "&s", &trigger);
                    p->bound[id] = { description, trigger };
                }
                p->Respond(call, options, p->bindAnswer, g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0));
                g_variant_unref(options);
                g_variant_unref(list);
            }
        }

        void Press(const std::string& session, const char* id)
        {
            g_dbus_connection_emit_signal(connection.c, nullptr, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.GlobalShortcuts", "Activated",
                                          g_variant_new("(ost@a{sv})", session.c_str(), id, guint64{ 0 }, g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0)),
                                          nullptr);
        }
    };

    std::vector<Shortcut> Keys()
    {
        return { { "open-shelf", L"Open the Float shelf", "CTRL+ALT+D" }, { "wheel-copied", L"Open the wheel for copied files", "" } };
    }
}

TEST(LinuxShortcuts, BoundAndPressed)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    int ready = -1;
    std::vector<std::string> pressed;
    GlobalShortcuts keys(app.c, "io.example.ShiftDrop", Keys(), [&](bool ok) { ready = ok; }, [&](const std::string& id) { pressed.push_back(id); });
    ASSERT_TRUE(RunUntil([&] { return ready != -1; }));
    EXPECT_EQ(ready, 1);
    EXPECT_EQ(portal.registered, "io.example.ShiftDrop");
    ASSERT_EQ(portal.bound.size(), 2u);
    EXPECT_EQ(portal.bound["open-shelf"], (std::pair<std::string, std::string>{ "Open the Float shelf", "CTRL+ALT+D" }));
    EXPECT_EQ(portal.bound["wheel-copied"].second, "");   // no preferred key: the desktop asks

    portal.Press(portal.sessionPath, "open-shelf");
    portal.Press("/org/freedesktop/portal/desktop/session/x/someone_else", "open-shelf");   // another app's session
    portal.Press(portal.sessionPath, "wheel-copied");
    ASSERT_TRUE(RunUntil([&] { return pressed.size() == 2; }));
    Turn(50);
    EXPECT_EQ(pressed, (std::vector<std::string>{ "open-shelf", "wheel-copied" }));
}

TEST(LinuxShortcuts, TheUserSaysNo)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    portal.bindAnswer = 1;
    Connection app(bus);
    int ready = -1;
    GlobalShortcuts keys(app.c, "", Keys(), [&](bool ok) { ready = ok; }, nullptr);
    ASSERT_TRUE(RunUntil([&] { return ready != -1; }));
    EXPECT_EQ(ready, 0);
    EXPECT_EQ(portal.registered, "");   // no app id given: no registration
}

TEST(LinuxShortcuts, NoPortalIsSaid)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    int ready = -1;
    GlobalShortcuts keys(app.c, "io.example.ShiftDrop", Keys(), [&](bool ok) { ready = ok; }, nullptr);
    ASSERT_TRUE(RunUntil([&] { return ready != -1; }));
    EXPECT_EQ(ready, 0);
}

TEST(LinuxShortcuts, LettingGoClosesTheSession)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Portal portal(bus);
    Connection app(bus);
    {
        bool ready = false;
        GlobalShortcuts keys(app.c, "", Keys(), [&](bool) { ready = true; }, nullptr);
        ASSERT_TRUE(RunUntil([&] { return ready; }));
    }
    ASSERT_TRUE(RunUntil([&] { return portal.closed; }));
}

TEST(LinuxShortcuts, RequestPaths)
{
    EXPECT_EQ(PortalRequestPath(":1.42", "abc"), "/org/freedesktop/portal/desktop/request/1_42/abc");
}
