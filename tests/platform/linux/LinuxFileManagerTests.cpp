// Showing files in the file manager (src/platform/linux/app/FileManager.h): the URIs it asks for, and
// the call against a stand-in org.freedesktop.FileManager1 on a private bus.
#include "DBusTestUtil.h"
#include "platform/linux/app/FileManager.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

using namespace sd;
using namespace sd::linuxapp;
using namespace sd::test;

TEST(LinuxFileManager, UrisAreEscaped)
{
    EXPECT_EQ(RevealUris({ L"/home/u/a b/50% #1.png", L"/home/u/résumé.pdf" }),
              (std::vector<std::string>{ "file:///home/u/a%20b/50%25%20%231.png", "file:///home/u/r%C3%A9sum%C3%A9.pdf" }));
    EXPECT_TRUE(RevealUris({}).empty());
}

TEST(LinuxFileManager, AtMostFourFolders)
{
    // As Windows opens at most four Explorer windows: files in a fifth folder are left out, and more
    // files in the first four are not.
    const auto uris = RevealUris({ L"/1/a", L"/2/a", L"/3/a", L"/4/a", L"/5/a", L"/1/b", L"/6/a", L"/4/b" });
    EXPECT_EQ(uris, (std::vector<std::string>{ "file:///1/a", "file:///2/a", "file:///3/a", "file:///4/a", "file:///1/b", "file:///4/b" }));
}

namespace
{
    constexpr const char* kXml = R"xml(<node>
  <interface name="org.freedesktop.FileManager1">
    <method name="ShowItems"><arg type="as" direction="in"/><arg type="s" direction="in"/></method>
  </interface>
</node>)xml";

    struct Files
    {
        Connection connection;
        GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kXml, nullptr);
        guint owner = 0, object = 0;
        bool owned = false;
        std::vector<std::string> shown;

        explicit Files(const Bus& bus) : connection(bus)
        {
            static const GDBusInterfaceVTable table = { &Files::OnCall, nullptr, nullptr, {} };
            object = g_dbus_connection_register_object(connection.c, "/org/freedesktop/FileManager1", info->interfaces[0], &table, this, nullptr, nullptr);
            owner = g_bus_own_name_on_connection(
                connection.c, "org.freedesktop.FileManager1", G_BUS_NAME_OWNER_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, gpointer self) { static_cast<Files*>(self)->owned = true; }, nullptr, this, nullptr);
            RunUntil([&] { return owned; });
        }
        ~Files()
        {
            g_bus_unown_name(owner);
            g_dbus_connection_unregister_object(connection.c, object);
            g_dbus_node_info_unref(info);
        }

        static void OnCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* args, GDBusMethodInvocation* call,
                           gpointer data)
        {
            auto* f = static_cast<Files*>(data);
            GVariant* uris = g_variant_get_child_value(args, 0);
            gsize n = 0;
            const gchar** strv = g_variant_get_strv(uris, &n);
            f->shown.assign(strv, strv + n);
            g_free(strv);
            g_variant_unref(uris);
            g_dbus_method_invocation_return_value(call, nullptr);
        }
    };
}

TEST(LinuxFileManager, TheFileManagerIsAsked)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Files files(bus);
    Connection app(bus);
    std::optional<bool> shown;
    ShowInFileManager(app.c, { L"/home/u/a.png", L"/home/u/b.png" }, [&](bool ok) { shown = ok; });
    ASSERT_TRUE(RunUntil([&] { return shown.has_value(); }));
    EXPECT_TRUE(*shown);
    EXPECT_EQ(files.shown, (std::vector<std::string>{ "file:///home/u/a.png", "file:///home/u/b.png" }));
}

TEST(LinuxFileManager, NoFileManagerIsSaid)
{
    if (!HaveDaemon())
        GTEST_SKIP() << "no dbus-daemon";
    Bus bus;
    Connection app(bus);
    std::optional<bool> shown;
    ShowInFileManager(app.c, { L"/home/u/a.png" }, [&](bool ok) { shown = ok; });
    ASSERT_TRUE(RunUntil([&] { return shown.has_value(); }));
    EXPECT_FALSE(*shown);
    shown.reset();
    ShowInFileManager(app.c, {}, [&](bool ok) { shown = ok; });   // nothing to show: no call
    ASSERT_TRUE(shown.has_value());
    EXPECT_FALSE(*shown);
}
