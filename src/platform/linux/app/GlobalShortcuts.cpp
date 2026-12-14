// The GlobalShortcuts portal (GlobalShortcuts.h), over GDBus, through PortalClient (Portal.h).
#include "platform/linux/app/GlobalShortcuts.h"
#include "Utf.h"

namespace sd::linuxapp
{
    namespace
    {
        constexpr const char* kShortcuts = "org.freedesktop.portal.GlobalShortcuts";
    }

    struct GlobalShortcuts::State
    {
        explicit State(GDBusConnection* bus) : portal(bus) {}

        PortalClient portal;
        std::string appId;
        std::vector<Shortcut> shortcuts;
        std::function<void(bool)> ready;
        std::function<void(const std::string&)> activated;
        std::string session;
        guint activatedSub = 0;
        bool told = false;

        void Tell(bool ok)
        {
            if (!told && ready)
            {
                told = true;
                ready(ok);
            }
        }

        void Start()
        {
            if (appId.empty())
                CreateSession();
            else
                portal.Register(appId, [this] { CreateSession(); });
        }

        void CreateSession()
        {
            const std::string token = PortalClient::Token();
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
            g_variant_builder_add(&options, "{sv}", "session_handle_token", g_variant_new_string(PortalClient::Token().c_str()));
            portal.Request(kShortcuts, "CreateSession", g_variant_new("(a{sv})", &options), token, [this](guint32 code, GVariant* results) {
                const gchar* handle = nullptr;
                if (code != 0 || !results || !g_variant_lookup(results, "session_handle", "&s", &handle))
                {
                    Tell(false);
                    return;
                }
                session = handle;
                Listen();
                Bind();
            });
        }

        void Listen()
        {
            activatedSub = g_dbus_connection_signal_subscribe(
                portal.Bus(), kPortalName, kShortcuts, "Activated", kPortalPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* args, gpointer data) {
                    auto* s = static_cast<State*>(data);
                    const gchar *handle = nullptr, *id = nullptr;
                    g_variant_get(args, "(&o&sta{sv})", &handle, &id, nullptr, nullptr);
                    if (s->session == handle && s->activated)
                        s->activated(id);
                },
                this, nullptr);
        }

        void Bind()
        {
            GVariantBuilder list;
            g_variant_builder_init(&list, G_VARIANT_TYPE("a(sa{sv})"));
            for (const auto& s : shortcuts)
            {
                GVariantBuilder props;
                g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
                g_variant_builder_add(&props, "{sv}", "description", g_variant_new_string(Narrow(s.description).c_str()));
                if (!s.preferredTrigger.empty())
                    g_variant_builder_add(&props, "{sv}", "preferred_trigger", g_variant_new_string(s.preferredTrigger.c_str()));
                g_variant_builder_add(&list, "(sa{sv})", s.id.c_str(), &props);
            }
            const std::string token = PortalClient::Token();
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
            portal.Request(kShortcuts, "BindShortcuts", g_variant_new("(oa(sa{sv})sa{sv})", session.c_str(), &list, "", &options), token,
                           [this](guint32 code, GVariant*) { Tell(code == 0); });
        }
    };

    GlobalShortcuts::GlobalShortcuts(GDBusConnection* bus, std::string appId, std::vector<Shortcut> shortcuts, std::function<void(bool)> ready,
                                     std::function<void(const std::string&)> activated)
        : m(std::make_unique<State>(bus))
    {
        m->appId = std::move(appId);
        m->shortcuts = std::move(shortcuts);
        m->ready = std::move(ready);
        m->activated = std::move(activated);
        m->Start();
    }

    GlobalShortcuts::~GlobalShortcuts()
    {
        GDBusConnection* bus = m->portal.Bus();
        if (m->activatedSub)
            g_dbus_connection_signal_unsubscribe(bus, m->activatedSub);
        if (!m->session.empty())
            g_dbus_connection_call(bus, kPortalName, m->session.c_str(), "org.freedesktop.portal.Session", "Close", nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE,
                                   -1, nullptr, nullptr, nullptr);
        // m (and its PortalClient) goes next: waiting requests are cancelled and their answers dropped.
    }
}
