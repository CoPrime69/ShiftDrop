// The tray icon over D-Bus (StatusNotifier.h): org.kde.StatusNotifierItem at /StatusNotifierItem and
// com.canonical.dbusmenu at /MenuBar, with GDBus. The specs: freedesktop.org's StatusNotifierItem
// (as KDE implements it) and libdbusmenu's com.canonical.dbusmenu, version 3.
#include "platform/linux/app/StatusNotifier.h"
#include "Log.h"
#include "Utf.h"

#include <unistd.h>

#include <atomic>
#include <format>
#include <map>

namespace sd::linuxapp
{
    namespace
    {
        constexpr const char* kXml = R"xml(<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="i" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="OverlayIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="AttentionIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionMovieName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <method name="ContextMenu"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="Activate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="Scroll"><arg name="delta" type="i" direction="in"/><arg name="orientation" type="s" direction="in"/></method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewOverlayIcon"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus"><arg name="status" type="s"/></signal>
  </interface>
  <interface name="com.canonical.dbusmenu">
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
    <method name="GetLayout">
      <arg name="parentId" type="i" direction="in"/>
      <arg name="recursionDepth" type="i" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="revision" type="u" direction="out"/>
      <arg name="layout" type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="properties" type="a(ia{sv})" direction="out"/>
    </method>
    <method name="GetProperty">
      <arg name="id" type="i" direction="in"/>
      <arg name="name" type="s" direction="in"/>
      <arg name="value" type="v" direction="out"/>
    </method>
    <method name="Event">
      <arg name="id" type="i" direction="in"/>
      <arg name="eventId" type="s" direction="in"/>
      <arg name="data" type="v" direction="in"/>
      <arg name="timestamp" type="u" direction="in"/>
    </method>
    <method name="EventGroup">
      <arg name="events" type="a(isvu)" direction="in"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <method name="AboutToShow">
      <arg name="id" type="i" direction="in"/>
      <arg name="needUpdate" type="b" direction="out"/>
    </method>
    <method name="AboutToShowGroup">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="updatesNeeded" type="ai" direction="out"/>
      <arg name="idErrors" type="ai" direction="out"/>
    </method>
    <signal name="ItemsPropertiesUpdated">
      <arg name="updatedProps" type="a(ia{sv})"/>
      <arg name="removedProps" type="a(ias)"/>
    </signal>
    <signal name="LayoutUpdated"><arg name="revision" type="u"/><arg name="parent" type="i"/></signal>
    <signal name="ItemActivationRequested"><arg name="id" type="i"/><arg name="timestamp" type="u"/></signal>
  </interface>
</node>)xml";

        constexpr const char* kItemInterface = "org.kde.StatusNotifierItem";
        constexpr const char* kMenuInterface = "com.canonical.dbusmenu";
        constexpr const char* kWatcherName = "org.kde.StatusNotifierWatcher";
        constexpr const char* kWatcherPath = "/StatusNotifierWatcher";

        // One menu entry as dbusmenu numbers it. The root is 0; an entry that sends a command has that
        // command (its IDM_* id), so a click on a menu the host read before a change still sends what the
        // user clicked; the rest (separators, submenus, the hint) are 1, 2... in order, far below them.
        struct Node
        {
            const TrayMenuItem* item = nullptr;   // nullptr for the root
            std::vector<int> children;
        };

        std::atomic<int> g_nextItem{ 1 };
    }

    std::string DbusMenuLabel(const std::wstring& label)
    {
        std::string out;
        for (const char c : Narrow(label))
        {
            out.push_back(c);
            if (c == '_')
                out.push_back('_');
        }
        return out;
    }

    struct StatusNotifier::State
    {
        GDBusConnection* bus = nullptr;
        TrayIconSpec spec;
        std::function<void(UINT)> chosen;
        std::function<void()> activated;
        std::string busName;
        GDBusNodeInfo* info = nullptr;
        guint itemObject = 0, menuObject = 0, nameOwner = 0, watcherWatch = 0;
        bool itemRegistered = false;   // the watcher took the item
        bool hostRegistered = false;   // and says a host shows items (a watcher can run with no panel)
        guint hostSubs[2] = {};
        GCancellable* cancel = nullptr;
        // A reply that comes after this is gone (cancelled, but already on its way) finds it expired.
        std::shared_ptr<State*> alive = std::make_shared<State*>(this);

        std::vector<TrayMenuItem> menu;
        std::map<int, Node> nodes;   // by dbusmenu id
        guint32 revision = 1;

        void Number()
        {
            nodes.clear();
            nodes[0] = Node{};
            int next = 1;
            const auto add = [&](auto& self, const std::vector<TrayMenuItem>& items, int parent) -> void {
                for (const auto& item : items)
                {
                    int id = item.kind == TrayMenuItem::Kind::Command ? static_cast<int>(item.id) : 0;
                    if (id <= 0 || nodes.contains(id))
                        while (nodes.contains(id = next++))
                        {
                        }
                    nodes[id] = Node{ &item, {} };
                    nodes[parent].children.push_back(id);
                    self(self, item.children, id);
                }
            };
            add(add, menu, 0);
        }

        bool Wanted(GVariant* names, const char* name) const
        {
            if (!names || g_variant_n_children(names) == 0)
                return true;
            const gchar** list = g_variant_get_strv(names, nullptr);
            bool found = false;
            for (const gchar** n = list; *n && !found; ++n)
                found = std::string_view(*n) == name;
            g_free(list);
            return found;
        }

        GVariant* Properties(int id, GVariant* names) const
        {
            GVariantBuilder b;
            g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
            const auto put = [&](const char* name, GVariant* value) {
                if (Wanted(names, name))
                    g_variant_builder_add(&b, "{sv}", name, value);
                else
                    g_variant_unref(g_variant_ref_sink(value));
            };
            const Node& node = nodes.at(id);
            if (!node.item)
                put("children-display", g_variant_new_string("submenu"));
            else if (node.item->kind == TrayMenuItem::Kind::Separator)
                put("type", g_variant_new_string("separator"));
            else
            {
                const TrayMenuItem& item = *node.item;
                put("label", g_variant_new_string(DbusMenuLabel(item.text).c_str()));
                put("enabled", g_variant_new_boolean(item.enabled));
                if (item.radio || item.checked)   // as on Windows, an unticked entry shows no box
                {
                    put("toggle-type", g_variant_new_string(item.radio ? "radio" : "checkmark"));
                    put("toggle-state", g_variant_new_int32(item.checked ? 1 : 0));
                }
                if (item.kind == TrayMenuItem::Kind::Submenu)
                    put("children-display", g_variant_new_string("submenu"));
            }
            return g_variant_builder_end(&b);
        }

        GVariant* Layout(int id, int depth, GVariant* names) const
        {
            GVariantBuilder children;
            g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
            if (depth != 0)
                for (const int child : nodes.at(id).children)
                    g_variant_builder_add(&children, "v", Layout(child, depth < 0 ? -1 : depth - 1, names));
            return g_variant_new("(i@a{sv}av)", id, Properties(id, names), &children);
        }

        bool Valid(int id) const { return nodes.contains(id); }

        void Register()
        {
            g_dbus_connection_call(bus, kWatcherName, kWatcherPath, kWatcherName, "RegisterStatusNotifierItem", g_variant_new("(s)", busName.c_str()),
                                   nullptr, G_DBUS_CALL_FLAGS_NONE, -1, cancel,
                                   [](GObject* source, GAsyncResult* result, gpointer token) {
                                       const std::unique_ptr<std::weak_ptr<State*>> weak(static_cast<std::weak_ptr<State*>*>(token));
                                       GError* error = nullptr;
                                       GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                                       if (const auto self = weak->lock())
                                       {
                                           (*self)->itemRegistered = reply != nullptr;
                                           if (reply)
                                               (*self)->AskHost();
                                       }
                                       if (reply)
                                           g_variant_unref(reply);
                                       if (error)
                                           g_error_free(error);
                                   },
                                   new std::weak_ptr<State*>(alive));
        }

        // Is a host registered with the watcher? Asked after registering, and when one goes (others may stay).
        void AskHost()
        {
            g_dbus_connection_call(bus, kWatcherName, kWatcherPath, "org.freedesktop.DBus.Properties", "Get",
                                   g_variant_new("(ss)", kWatcherName, "IsStatusNotifierHostRegistered"), G_VARIANT_TYPE("(v)"),
                                   G_DBUS_CALL_FLAGS_NONE, -1, cancel,
                                   [](GObject* source, GAsyncResult* result, gpointer token) {
                                       const std::unique_ptr<std::weak_ptr<State*>> weak(static_cast<std::weak_ptr<State*>*>(token));
                                       GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr);
                                       bool host = false;
                                       if (reply)
                                       {
                                           GVariant* value = nullptr;
                                           g_variant_get(reply, "(v)", &value);
                                           host = g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(value);
                                           g_variant_unref(value);
                                           g_variant_unref(reply);
                                       }
                                       if (const auto self = weak->lock())
                                           (*self)->hostRegistered = host;
                                   },
                                   new std::weak_ptr<State*>(alive));
        }

        void Emit(const char* path, const char* interface, const char* signal, GVariant* args) const
        {
            g_dbus_connection_emit_signal(bus, nullptr, path, interface, signal, args, nullptr);
        }
    };

    namespace
    {
        void OnItemCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant*, GDBusMethodInvocation* invocation,
                        gpointer data)
        {
            auto* s = static_cast<StatusNotifier::State*>(data);
            // The icon itself: hosts show the menu for a click (ItemIsMenu), and call Activate only if they
            // don't; the menu (ContextMenu) is the host's to show, from /MenuBar. The host has its answer
            // first: what the app does may take a while (a window), or take the tray down.
            g_dbus_method_invocation_return_value(invocation, nullptr);
            if (std::string_view(method) == "Activate" && s->activated)
            {
                const auto activated = s->activated;
                activated();
            }
        }

        GVariant* OnItemProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**, gpointer data)
        {
            const auto* s = static_cast<const StatusNotifier::State*>(data);
            const std::string_view n = name;
            const auto text = [](const std::wstring& w) { return g_variant_new_string(Narrow(w).c_str()); };
            if (n == "Category")
                return g_variant_new_string("ApplicationStatus");
            if (n == "Id")
                return text(s->spec.id);
            if (n == "Title")
                return text(s->spec.title);
            if (n == "Status")
                return g_variant_new_string("Active");
            if (n == "WindowId")
                return g_variant_new_int32(0);
            if (n == "IconName")
                return text(s->spec.iconName);
            if (n == "IconThemePath" || n == "OverlayIconName" || n == "AttentionIconName" || n == "AttentionMovieName")
                return g_variant_new_string("");
            if (n == "IconPixmap" || n == "OverlayIconPixmap" || n == "AttentionIconPixmap")
                return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
            if (n == "ToolTip")
                return g_variant_new("(s@a(iiay)ss)", Narrow(s->spec.iconName).c_str(), g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0),
                                     Narrow(s->spec.title).c_str(), Narrow(s->spec.tooltip).c_str());
            // A click on the icon shows the menu, as it does on Windows.
            if (n == "ItemIsMenu")
                return g_variant_new_boolean(TRUE);
            if (n == "Menu")
                return g_variant_new_object_path(StatusNotifier::kMenuPath);
            return nullptr;
        }

        void OnMenuCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* args, GDBusMethodInvocation* invocation,
                        gpointer data)
        {
            auto* s = static_cast<StatusNotifier::State*>(data);
            const std::string_view m = method;
            if (m == "GetLayout")
            {
                gint32 parent = 0, depth = -1;
                GVariant* names = nullptr;
                g_variant_get(args, "(ii@as)", &parent, &depth, &names);
                if (!s->Valid(parent))
                {
                    g_variant_unref(names);
                    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no menu item %d", parent);
                    return;
                }
                GVariant* layout = s->Layout(parent, depth, names);
                g_variant_unref(names);
                g_dbus_method_invocation_return_value(invocation, g_variant_new("(u@(ia{sv}av))", s->revision, layout));
            }
            else if (m == "GetGroupProperties")
            {
                GVariant *ids = nullptr, *names = nullptr;
                g_variant_get(args, "(@ai@as)", &ids, &names);
                GVariantBuilder b;
                g_variant_builder_init(&b, G_VARIANT_TYPE("a(ia{sv})"));
                const auto add = [&](int id) {
                    if (s->Valid(id))
                        g_variant_builder_add(&b, "(i@a{sv})", id, s->Properties(id, names));
                };
                const gsize count = g_variant_n_children(ids);
                if (count == 0)
                    for (const auto& [id, node] : s->nodes)
                        add(id);
                for (gsize i = 0; i < count; ++i)
                {
                    gint32 id = 0;
                    g_variant_get_child(ids, i, "i", &id);
                    add(id);
                }
                g_variant_unref(ids);
                g_variant_unref(names);
                g_dbus_method_invocation_return_value(invocation, g_variant_new("(a(ia{sv}))", &b));
            }
            else if (m == "GetProperty")
            {
                gint32 id = 0;
                const gchar* name = nullptr;
                g_variant_get(args, "(i&s)", &id, &name);
                GVariant* all = s->Valid(id) ? s->Properties(id, nullptr) : nullptr;
                GVariant* value = all ? g_variant_lookup_value(all, name, nullptr) : nullptr;
                if (all)
                    g_variant_unref(g_variant_ref_sink(all));
                if (!value)
                    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no property %s on %d", name, id);
                else
                    g_dbus_method_invocation_return_value(invocation, g_variant_new("(v)", value));
                if (value)
                    g_variant_unref(value);
            }
            else if (m == "Event" || m == "EventGroup")
            {
                // Collected first: the callback may replace the menu, and with it the nodes.
                std::vector<UINT> commands;
                std::vector<gint32> unknown;
                gsize events = 0;
                const auto one = [&](gint32 id, const gchar* event) {
                    ++events;
                    if (!s->Valid(id))
                    {
                        unknown.push_back(id);
                        return;
                    }
                    const TrayMenuItem* item = s->nodes.at(id).item;
                    if (std::string_view(event) == "clicked" && item && item->kind == TrayMenuItem::Kind::Command && item->id && item->enabled)
                        commands.push_back(item->id);
                };
                if (m == "Event")
                {
                    gint32 id = 0;
                    const gchar* event = nullptr;
                    g_variant_get(args, "(i&svu)", &id, &event, nullptr, nullptr);
                    one(id, event);
                }
                else
                {
                    GVariantIter* list = nullptr;
                    g_variant_get(args, "(a(isvu))", &list);
                    gint32 id = 0;
                    const gchar* event = nullptr;
                    GVariant* payload = nullptr;
                    guint32 time = 0;
                    while (g_variant_iter_loop(list, "(i&svu)", &id, &event, &payload, &time))
                        one(id, event);
                    g_variant_iter_free(list);
                }
                // As the spec has it: Event on an unknown id is an error, and so is EventGroup when every
                // id is; otherwise EventGroup names the unknown ones.
                if (!unknown.empty() && unknown.size() == events)
                    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "no menu entry %d", unknown.front());
                else if (m == "Event")
                    g_dbus_method_invocation_return_value(invocation, nullptr);
                else
                {
                    GVariantBuilder errors;
                    g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
                    for (const gint32 id : unknown)
                        g_variant_builder_add(&errors, "i", id);
                    g_dbus_method_invocation_return_value(invocation, g_variant_new("(ai)", &errors));
                }
                // The app may take the tray down for a command (Quit), `s` with it: the callback is a copy,
                // and nothing more is sent once the tray is gone.
                const auto chosen = s->chosen;
                const std::weak_ptr<StatusNotifier::State*> alive = s->alive;
                for (const UINT command : commands)
                {
                    if (alive.expired() || !chosen)
                        break;
                    chosen(command);
                }
            }
            else if (m == "AboutToShow")
                g_dbus_method_invocation_return_value(invocation, g_variant_new("(b)", FALSE));
            else if (m == "AboutToShowGroup")
                g_dbus_method_invocation_return_value(invocation, g_variant_new("(@ai@ai)", g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0),
                                                                                g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0)));
            else
                g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no method %s", method);
        }

        GVariant* OnMenuProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**, gpointer)
        {
            const std::string_view n = name;
            if (n == "Version")
                return g_variant_new_uint32(3);
            if (n == "TextDirection")
                return g_variant_new_string("ltr");
            if (n == "Status")
                return g_variant_new_string("normal");
            if (n == "IconThemePath")
                return g_variant_new_strv(nullptr, 0);
            return nullptr;
        }

        const GDBusInterfaceVTable kItemVTable = { OnItemCall, OnItemProperty, nullptr, {} };
        const GDBusInterfaceVTable kMenuVTable = { OnMenuCall, OnMenuProperty, nullptr, {} };
    }

    StatusNotifier::StatusNotifier(GDBusConnection* bus, TrayIconSpec spec, std::function<void(UINT)> chosen, std::function<void()> activated)
        : m(std::make_unique<State>())
    {
        m->bus = G_DBUS_CONNECTION(g_object_ref(bus));
        m->spec = std::move(spec);
        m->chosen = std::move(chosen);
        m->activated = std::move(activated);
        m->cancel = g_cancellable_new();
        m->busName = std::format("org.kde.StatusNotifierItem-{}-{}", getpid(), g_nextItem++);
        m->Number();
        m->info = g_dbus_node_info_new_for_xml(kXml, nullptr);
        m->itemObject = g_dbus_connection_register_object(m->bus, kItemPath, g_dbus_node_info_lookup_interface(m->info, kItemInterface), &kItemVTable,
                                                          m.get(), nullptr, nullptr);
        m->menuObject = g_dbus_connection_register_object(m->bus, kMenuPath, g_dbus_node_info_lookup_interface(m->info, kMenuInterface), &kMenuVTable,
                                                          m.get(), nullptr, nullptr);
        // A host showing up or going, as the watcher says it.
        const char* hostSignals[] = { "StatusNotifierHostRegistered", "StatusNotifierHostUnregistered" };
        for (int i = 0; i < 2; ++i)
            m->hostSubs[i] = g_dbus_connection_signal_subscribe(
                m->bus, kWatcherName, kWatcherName, hostSignals[i], kWatcherPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* signal, GVariant*, gpointer self) {
                    auto* s = static_cast<State*>(self);
                    if (std::string_view(signal) == "StatusNotifierHostRegistered")
                        s->hostRegistered = true;
                    else
                        s->AskHost();
                },
                m.get(), nullptr);
        if (!m->itemObject || !m->menuObject)
            log::Warn(L"tray: the item's objects are taken on this connection (one StatusNotifier per connection)");
        // The name first, then the host: registering with a name not yet ours would be refused.
        m->nameOwner = g_bus_own_name_on_connection(
            m->bus, m->busName.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE,
            [](GDBusConnection*, const gchar*, gpointer self) {
                auto* s = static_cast<State*>(self);
                // Whenever a host appears (now, or after the shell restarts), the item registers again.
                s->watcherWatch = g_bus_watch_name_on_connection(
                    s->bus, kWatcherName, G_BUS_NAME_WATCHER_FLAGS_NONE,
                    [](GDBusConnection*, const gchar*, const gchar*, gpointer self2) { static_cast<State*>(self2)->Register(); },
                    [](GDBusConnection*, const gchar*, gpointer self2) {
                        auto* s2 = static_cast<State*>(self2);
                        s2->itemRegistered = s2->hostRegistered = false;
                    },
                    s, nullptr);
            },
            nullptr, m.get(), nullptr);
    }

    StatusNotifier::~StatusNotifier()
    {
        m->alive.reset();
        g_cancellable_cancel(m->cancel);
        for (const guint sub : m->hostSubs)
            if (sub)
                g_dbus_connection_signal_unsubscribe(m->bus, sub);
        if (m->watcherWatch)
            g_bus_unwatch_name(m->watcherWatch);
        if (m->nameOwner)
            g_bus_unown_name(m->nameOwner);
        if (m->itemObject)
            g_dbus_connection_unregister_object(m->bus, m->itemObject);
        if (m->menuObject)
            g_dbus_connection_unregister_object(m->bus, m->menuObject);
        if (m->info)
            g_dbus_node_info_unref(m->info);
        g_object_unref(m->cancel);
        g_object_unref(m->bus);
    }

    bool StatusNotifier::HostSeen() const { return m->itemRegistered && m->hostRegistered; }

    const std::string& StatusNotifier::BusName() const { return m->busName; }

    void StatusNotifier::SetMenu(std::vector<TrayMenuItem> menu)
    {
        m->menu = std::move(menu);
        m->Number();
        ++m->revision;
        m->Emit(kMenuPath, kMenuInterface, "LayoutUpdated", g_variant_new("(ui)", m->revision, 0));
    }

    void StatusNotifier::SetTooltip(const std::wstring& text)
    {
        m->spec.tooltip = text;
        m->Emit(kItemPath, kItemInterface, "NewToolTip", nullptr);
    }
}
