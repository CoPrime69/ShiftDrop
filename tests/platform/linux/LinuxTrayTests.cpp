// The Linux tray icon (src/platform/linux/app/StatusNotifier.h) over a private D-Bus of the test's own
// (GTestDBus starts a dbus-daemon), with a stand-in tray host: what a host sees, and what reaches the
// app when the user picks something. Calls are asynchronous, as the item answers on this thread.
#include "Utf.h"
#include "DBusTestUtil.h"
#include "TrayMenu.h"
#include "platform/linux/app/StatusNotifier.h"
#include "resource.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace sd;
using namespace sd::linuxapp;
using namespace sd::test;

namespace
{
    // A stand-in tray host: owns org.kde.StatusNotifierWatcher, keeps what registers with it, and says
    // whether a host (a panel that shows items) is there.
    struct Watcher
    {
        Connection connection;
        std::vector<std::string> registered;
        bool host;
        guint owner = 0, object = 0;
        bool owned = false;
        GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(
            R"(<node><interface name="org.kde.StatusNotifierWatcher"><method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>)"
            R"(<property name="IsStatusNotifierHostRegistered" type="b" access="read"/>)"
            R"(<signal name="StatusNotifierHostRegistered"/><signal name="StatusNotifierHostUnregistered"/></interface></node>)",
            nullptr);

        explicit Watcher(const Bus& bus, bool withHost = true) : connection(bus), host(withHost)
        {
            static const GDBusInterfaceVTable table = {
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* args, GDBusMethodInvocation* call, gpointer self) {
                    const gchar* service = nullptr;
                    g_variant_get(args, "(&s)", &service);
                    static_cast<Watcher*>(self)->registered.emplace_back(service);
                    g_dbus_method_invocation_return_value(call, nullptr);
                },
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GError**, gpointer self) -> GVariant* {
                    return g_variant_new_boolean(static_cast<Watcher*>(self)->host);
                },
                nullptr, {}
            };
            object = g_dbus_connection_register_object(connection.c, "/StatusNotifierWatcher", info->interfaces[0], &table, this, nullptr, nullptr);
            owner = g_bus_own_name_on_connection(
                connection.c, "org.kde.StatusNotifierWatcher", G_BUS_NAME_OWNER_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, gpointer self) { static_cast<Watcher*>(self)->owned = true; }, nullptr, this, nullptr);
            RunUntil([&] { return owned; });
        }
        ~Watcher()
        {
            g_bus_unown_name(owner);
            g_dbus_connection_unregister_object(connection.c, object);
            g_dbus_node_info_unref(info);
        }

        // A host starts, or stops.
        void SetHost(bool on)
        {
            host = on;
            g_dbus_connection_emit_signal(connection.c, nullptr, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                                          on ? "StatusNotifierHostRegistered" : "StatusNotifierHostUnregistered", nullptr, nullptr);
        }
    };

    std::string Text(GVariant* props, const char* name)
    {
        const gchar* s = nullptr;
        return props && g_variant_lookup(props, name, "&s", &s) ? std::string(s) : std::string();
    }

    // The menu's layout as a host reads it: each entry's dbusmenu id and properties, depth first.
    struct Entry
    {
        int id;
        int depth;
        GVariant* props;
    };
    void Walk(GVariant* layout, int depth, std::vector<Entry>& out)
    {
        gint32 id = 0;
        GVariant *props = nullptr, *children = nullptr;
        g_variant_get(layout, "(i@a{sv}@av)", &id, &props, &children);
        out.push_back({ id, depth, props });
        for (gsize i = 0; i < g_variant_n_children(children); ++i)
        {
            GVariant* boxed = g_variant_get_child_value(children, i);
            GVariant* child = g_variant_get_variant(boxed);
            Walk(child, depth + 1, out);
            g_variant_unref(child);
            g_variant_unref(boxed);
        }
        g_variant_unref(children);
    }

    TrayMenuItem Item(UINT id, std::wstring text)
    {
        TrayMenuItem item;
        item.id = id;
        item.text = std::move(text);
        return item;
    }

    std::vector<TrayMenuItem> Menu()
    {
        auto shelf = Item(10, L"Show Float shelf");
        shelf.checked = true;
        auto small = Item(21, L"Small"), large = Item(22, L"Large");
        small.radio = large.radio = true;
        small.checked = true;
        auto size = Item(0, L"Size");
        size.kind = TrayMenuItem::Kind::Submenu;
        size.children = { small, large };
        auto off = Item(30, L"Snap_to grid");
        off.enabled = false;
        TrayMenuItem separator;
        separator.kind = TrayMenuItem::Kind::Separator;
        return { shelf, separator, size, off, Item(99, L"Quit") };
    }
}

TEST(LinuxTray, RegistersWithTheHostAndAgainWhenItComesBack)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    auto watcher = std::make_unique<Watcher>(bus);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"ShiftDrop" }, nullptr, nullptr);
    ASSERT_TRUE(RunUntil([&] { return watcher->registered.size() == 1 && tray.HostSeen(); }));
    EXPECT_EQ(watcher->registered[0], tray.BusName());
    EXPECT_TRUE(tray.BusName().starts_with("org.kde.StatusNotifierItem-"));

    // The shell restarts: the host goes, and the item registers with the new one.
    watcher.reset();
    ASSERT_TRUE(RunUntil([&] { return !tray.HostSeen(); }));
    watcher = std::make_unique<Watcher>(bus);
    ASSERT_TRUE(RunUntil([&] { return watcher->registered.size() == 1 && tray.HostSeen(); }));
}

TEST(LinuxTray, NoHostIsSaid)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, nullptr, nullptr);
    Turn(300);   // time to look for one
    EXPECT_FALSE(tray.HostSeen());
}

TEST(LinuxTray, TheMenuAsAHostReadsIt)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, nullptr, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    tray.SetMenu(Menu());
    GVariant* reply = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "GetLayout",
                           g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(nullptr, 0)));
    ASSERT_NE(reply, nullptr);
    guint32 revision = 0;
    GVariant* layout = nullptr;
    g_variant_get(reply, "(u@(ia{sv}av))", &revision, &layout);
    std::vector<Entry> entries;
    Walk(layout, 0, entries);
    ASSERT_EQ(entries.size(), 8u);   // the root, five entries, two in the submenu
    EXPECT_EQ(Text(entries[0].props, "children-display"), "submenu");
    EXPECT_EQ(Text(entries[1].props, "label"), "Show Float shelf");
    EXPECT_EQ(Text(entries[1].props, "toggle-type"), "checkmark");
    gint32 state = -1;
    EXPECT_TRUE(g_variant_lookup(entries[1].props, "toggle-state", "i", &state));
    EXPECT_EQ(state, 1);
    EXPECT_EQ(Text(entries[2].props, "type"), "separator");
    EXPECT_EQ(Text(entries[3].props, "label"), "Size");
    EXPECT_EQ(Text(entries[3].props, "children-display"), "submenu");
    EXPECT_EQ(entries[4].depth, 2);
    EXPECT_EQ(Text(entries[4].props, "toggle-type"), "radio");
    EXPECT_EQ(Text(entries[6].props, "label"), "Snap__to grid");   // '_' doubled: one alone marks the access key
    gboolean enabled = TRUE;
    EXPECT_TRUE(g_variant_lookup(entries[6].props, "enabled", "b", &enabled));
    EXPECT_FALSE(enabled);
    // Only the asked-for properties, when the host names them.
    const gchar* const labelOnly[] = { "label" };
    GVariant* some = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "GetGroupProperties",
                          g_variant_new("(@ai@as)", g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0), g_variant_new_strv(labelOnly, 1)));
    ASSERT_NE(some, nullptr);
    GVariant* list = g_variant_get_child_value(some, 0);
    EXPECT_EQ(g_variant_n_children(list), entries.size());   // no ids asked for: every entry
    size_t withLabel = 0;
    for (gsize i = 0; i < g_variant_n_children(list); ++i)
    {
        GVariant* one = g_variant_get_child_value(list, i);
        GVariant* props = g_variant_get_child_value(one, 1);
        EXPECT_LE(g_variant_n_children(props), 1u);
        withLabel += g_variant_n_children(props);
        g_variant_unref(props);
        g_variant_unref(one);
    }
    EXPECT_EQ(withLabel, 6u);   // all but the root and the separator
    for (auto* v : { list, some, layout, reply })
        g_variant_unref(v);
    for (auto& e : entries)
        g_variant_unref(e.props);
}

TEST(LinuxTray, TheSameMenuAsWindows)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    std::vector<UINT> chosen;
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, [&](UINT c) { chosen.push_back(c); }, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    TrayExtras extras;
    extras.shelf = true;
    extras.update = L"Update to 0.8.0\x2026";
    const auto model = BuildTrayMenu(true, Appearance{}, extras);
    tray.SetMenu(model);
    GVariant* reply = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "GetLayout",
                           g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(nullptr, 0)));
    ASSERT_NE(reply, nullptr);
    GVariant* layout = nullptr;
    g_variant_get(reply, "(u@(ia{sv}av))", nullptr, &layout);
    std::vector<Entry> entries;
    Walk(layout, 0, entries);

    // Every entry of the model, in order, at its depth: the same menu Windows shows.
    std::vector<std::pair<int, std::string>> expected;
    const auto flatten = [&](auto& self, const std::vector<TrayMenuItem>& items, int depth) -> void {
        for (const auto& item : items)
        {
            expected.emplace_back(depth, item.kind == TrayMenuItem::Kind::Separator ? std::string("-") : DbusMenuLabel(item.text));
            self(self, item.children, depth + 1);
        }
    };
    flatten(flatten, model, 1);
    ASSERT_EQ(entries.size(), expected.size() + 1);   // and the root
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const auto& e = entries[i + 1];
        EXPECT_EQ(e.depth, expected[i].first) << i;
        if (expected[i].second == "-")
            EXPECT_EQ(Text(e.props, "type"), "separator") << i;
        else
            EXPECT_EQ(Text(e.props, "label"), expected[i].second) << i;
    }
    // Ticks as on Windows: "Start with Windows" (on here) and Auto, the size, ticked; Quit has no box.
    const auto find = [&](const char* label) -> const Entry* {
        for (const auto& e : entries)
            if (Text(e.props, "label") == label)
                return &e;
        ADD_FAILURE() << "no entry " << label;
        return nullptr;
    };
    const auto* start = find("Start with Windows");
    ASSERT_NE(start, nullptr);
    EXPECT_EQ(Text(start->props, "toggle-type"), "checkmark");
    gint32 state = -1;
    EXPECT_TRUE(g_variant_lookup(start->props, "toggle-state", "i", &state));
    EXPECT_EQ(state, 1);
    const auto* autoSize = find("Auto (fits the screen)");
    const auto* quit = find("Quit");
    const auto* shelf = find("Show Float shelf");
    ASSERT_TRUE(autoSize && quit && shelf);
    EXPECT_EQ(Text(autoSize->props, "toggle-type"), "radio");
    EXPECT_EQ(Text(quit->props, "toggle-type"), "");
    EXPECT_EQ(Text(shelf->props, "toggle-type"), "");   // off: no box, as on Windows

    // Choosing Quit sends IDM_QUIT; the hint at the top (disabled, id 0) sends nothing.
    for (const int id : { entries[1].id, quit->id })
    {
        GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "Event",
                           g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), 0u));
        if (r)
            g_variant_unref(r);
    }
    EXPECT_EQ(chosen, (std::vector<UINT>{ static_cast<UINT>(IDM_QUIT) }));
    g_variant_unref(layout);
    g_variant_unref(reply);
    for (auto& e : entries)
        g_variant_unref(e.props);
}

TEST(LinuxTray, ChoosingAnEntrySendsItsCommand)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    std::vector<UINT> chosen;
    bool activated = false;
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, [&](UINT c) { chosen.push_back(c); }, [&] { activated = true; });
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    tray.SetMenu(Menu());
    const auto click = [&](int id) {
        GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "Event",
                           g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), 0u));
        if (r)
            g_variant_unref(r);
    };
    // An entry that sends a command has that command as its id; the others are 1, 2... in order.
    click(10);   // Show Float shelf
    click(22);   // Large, in the submenu
    click(1);    // a separator: nothing
    click(30);   // disabled: nothing
    EXPECT_EQ(chosen, (std::vector<UINT>{ 10, 22 }));
    // EventGroup names the ids that don't exist.
    GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "EventGroup",
                       g_variant_new_parsed("([(99, 'clicked', <0>, uint32 0), (40, 'clicked', <0>, uint32 0)],)"));
    ASSERT_NE(r, nullptr);
    GVariant* errors = g_variant_get_child_value(r, 0);
    ASSERT_EQ(g_variant_n_children(errors), 1u);
    gint32 bad = 0;
    g_variant_get_child(errors, 0, "i", &bad);
    EXPECT_EQ(bad, 40);
    EXPECT_EQ(chosen.back(), 99u);   // Quit
    g_variant_unref(errors);
    g_variant_unref(r);
    // Clicking the icon itself.
    GVariant* a = Call(host.c, tray.BusName(), StatusNotifier::kItemPath, "org.kde.StatusNotifierItem", "Activate", g_variant_new("(ii)", 0, 0));
    if (a)
        g_variant_unref(a);
    EXPECT_TRUE(activated);
}

TEST(LinuxTray, ANewMenuIsAnnounced)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, nullptr, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    std::vector<guint32> revisions;
    const guint sub = g_dbus_connection_signal_subscribe(
        host.c, nullptr, "com.canonical.dbusmenu", "LayoutUpdated", StatusNotifier::kMenuPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
        [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* args, gpointer data) {
            guint32 revision = 0;
            gint32 parent = 0;
            g_variant_get(args, "(ui)", &revision, &parent);
            static_cast<std::vector<guint32>*>(data)->push_back(revision);
        },
        &revisions, nullptr);
    // A round trip first, so the subscription is in place on the bus.
    GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "AboutToShow", g_variant_new("(i)", 0));
    if (r)
        g_variant_unref(r);
    tray.SetMenu(Menu());
    tray.SetMenu({ Item(99, L"Quit") });
    ASSERT_TRUE(RunUntil([&] { return revisions.size() == 2; }));
    EXPECT_LT(revisions[0], revisions[1]);
    g_dbus_connection_signal_unsubscribe(host.c, sub);
}

TEST(LinuxTray, TheItemSaysWhatItIs)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"io.example.ShiftDrop", L"Drop files" }, nullptr, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    const auto get = [&](const char* name) {
        GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kItemPath, "org.freedesktop.DBus.Properties", "Get",
                           g_variant_new("(ss)", "org.kde.StatusNotifierItem", name));
        GVariant* boxed = r ? g_variant_get_child_value(r, 0) : nullptr;
        GVariant* value = boxed ? g_variant_get_variant(boxed) : nullptr;
        std::string out;
        if (value && (g_variant_is_of_type(value, G_VARIANT_TYPE_STRING) || g_variant_is_of_type(value, G_VARIANT_TYPE_OBJECT_PATH)))
            out = g_variant_get_string(value, nullptr);
        else if (value && g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN))
            out = g_variant_get_boolean(value) ? "true" : "false";
        for (auto* v : { value, boxed, r })
            if (v)
                g_variant_unref(v);
        return out;
    };
    EXPECT_EQ(get("Id"), "shiftdrop");
    EXPECT_EQ(get("Title"), "ShiftDrop");
    EXPECT_EQ(get("IconName"), "io.example.ShiftDrop");
    EXPECT_EQ(get("Status"), "Active");
    EXPECT_EQ(get("Category"), "ApplicationStatus");
    EXPECT_EQ(get("Menu"), StatusNotifier::kMenuPath);
    EXPECT_EQ(get("ItemIsMenu"), "true");   // a click shows the menu, as on Windows
}

TEST(LinuxTray, LabelsDoubleTheirUnderscores)
{
    EXPECT_EQ(DbusMenuLabel(L"Open recipes folder"), "Open recipes folder");
    EXPECT_EQ(DbusMenuLabel(L"a_b__c"), "a__b____c");
    EXPECT_EQ(DbusMenuLabel(L"Café"), "Caf\xC3\xA9");
}

// A host may send a click for the menu as it read it before a change (the update offer added at the
// top, say): the entry the user clicked is still the one whose command is sent.
TEST(LinuxTray, AClickOnAnOlderMenuSendsWhatWasClicked)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    std::vector<UINT> chosen;
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, [&](UINT c) { chosen.push_back(c); }, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    tray.SetMenu(BuildTrayMenu(false, Appearance{}, TrayExtras{}));
    TrayExtras extras;
    extras.update = L"Update to 0.8.0\x2026";   // two entries more at the top
    tray.SetMenu(BuildTrayMenu(false, Appearance{}, extras));
    for (const UINT id : { static_cast<UINT>(IDM_OPEN_LOGS), static_cast<UINT>(IDM_HISTORY) })
        if (GVariant* r = Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "Event",
                               g_variant_new("(isvu)", static_cast<gint32>(id), "clicked", g_variant_new_int32(0), 0u)))
            g_variant_unref(r);
    EXPECT_EQ(chosen, (std::vector<UINT>{ static_cast<UINT>(IDM_OPEN_LOGS), static_cast<UINT>(IDM_HISTORY) }));
}

// Unknown ids, as the dbusmenu spec has it: Event on one is an error, and so is an EventGroup of only
// unknown ones.
TEST(LinuxTray, UnknownEntriesAreErrors)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    std::vector<UINT> chosen;
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, [&](UINT c) { chosen.push_back(c); }, nullptr);
    ASSERT_TRUE(WaitForOwner(host.c, tray.BusName()));   // as a host calls it: once it is there
    tray.SetMenu(Menu());
    EXPECT_EQ(Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "Event",
                   g_variant_new("(isvu)", 4000, "clicked", g_variant_new_int32(0), 0u)),
              nullptr);
    EXPECT_EQ(Call(host.c, tray.BusName(), StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "EventGroup",
                   g_variant_new_parsed("([(4000, 'clicked', <0>, uint32 0), (4001, 'clicked', <0>, uint32 0)],)")),
              nullptr);
    EXPECT_TRUE(chosen.empty());
}

// Quit takes the tray down while the menu's events are being handled: nothing after it is sent, and
// nothing touches the tray that is gone.
TEST(LinuxTray, QuitMayTakeTheTrayDown)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus), host(bus);
    std::vector<UINT> chosen;
    std::unique_ptr<StatusNotifier> tray;
    tray = std::make_unique<StatusNotifier>(app.c, TrayIconSpec{ L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" },
                                            [&](UINT c) {
                                                chosen.push_back(c);
                                                if (c == 99)
                                                    tray.reset();
                                            },
                                            nullptr);
    tray->SetMenu(Menu());
    const std::string name = tray->BusName();
    ASSERT_TRUE(WaitForOwner(host.c, name));
    if (GVariant* r = Call(host.c, name, StatusNotifier::kMenuPath, "com.canonical.dbusmenu", "EventGroup",
                           g_variant_new_parsed("([(99, 'clicked', <0>, uint32 0), (10, 'clicked', <0>, uint32 0)],)")))
        g_variant_unref(r);
    EXPECT_EQ(tray, nullptr);
    EXPECT_EQ(chosen, std::vector<UINT>{ 99 });
}

// A watcher can run with no panel to show items: the icon isn't seen until a host comes.
TEST(LinuxTray, AWatcherWithNoHostShowsNothing)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    Watcher watcher(bus, false);
    StatusNotifier tray(app.c, { L"shiftdrop", L"ShiftDrop", L"shiftdrop", L"" }, nullptr, nullptr);
    ASSERT_TRUE(RunUntil([&] { return watcher.registered.size() == 1; }));
    Turn(100);
    EXPECT_FALSE(tray.HostSeen());
    watcher.SetHost(true);
    ASSERT_TRUE(RunUntil([&] { return tray.HostSeen(); }));
    watcher.SetHost(false);
    ASSERT_TRUE(RunUntil([&] { return !tray.HostSeen(); }));
}
