// The Background portal (Background.h), through PortalClient (Portal.h).
#include "platform/linux/app/Background.h"
#include "Utf.h"

namespace sd::linuxapp
{
    namespace
    {
        constexpr const char* kBackground = "org.freedesktop.portal.Background";
    }

    Background::Background(GDBusConnection* bus, std::string appId) : m_portal(bus), m_appId(std::move(appId)) {}

    void Background::Registered(std::function<void()> next)
    {
        if (m_appId.empty() || m_registered)
        {
            next();
            return;
        }
        m_portal.Register(m_appId, [this, next = std::move(next)] {
            m_registered = true;
            next();
        });
    }

    void Background::Request(const std::wstring& reason, bool autostart, std::vector<std::string> commandline,
                             std::function<void(std::optional<BackgroundAnswer>)> done)
    {
        Registered([this, reason = Narrow(reason), autostart, commandline = std::move(commandline), done = std::move(done)] {
            const std::string token = PortalClient::Token();
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
            g_variant_builder_add(&options, "{sv}", "reason", g_variant_new_string(reason.c_str()));
            g_variant_builder_add(&options, "{sv}", "autostart", g_variant_new_boolean(autostart));
            if (autostart && !commandline.empty())
            {
                GVariantBuilder argv;
                g_variant_builder_init(&argv, G_VARIANT_TYPE("as"));
                for (const auto& arg : commandline)
                    g_variant_builder_add(&argv, "s", arg.c_str());
                g_variant_builder_add(&options, "{sv}", "commandline", g_variant_builder_end(&argv));
            }
            // No parent window: the request comes from the tray or Settings, not from a window the
            // portal could put its question over.
            m_portal.Request(kBackground, "RequestBackground", g_variant_new("(sa{sv})", "", &options), token,
                             [done](guint32 code, GVariant* results) {
                                 if (code != 0 || !results)
                                 {
                                     done(std::nullopt);
                                     return;
                                 }
                                 BackgroundAnswer answer;
                                 gboolean value = FALSE;
                                 if (g_variant_lookup(results, "background", "b", &value))
                                     answer.background = value;
                                 if (g_variant_lookup(results, "autostart", "b", &value))
                                     answer.autostart = value;
                                 done(answer);
                             });
        });
    }

    void Background::SetStatus(const std::wstring& message)
    {
        // 96 characters, not bytes: a cut never splits one.
        Registered([this, text = Narrow(message.substr(0, 96))] {
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&options, "{sv}", "message", g_variant_new_string(text.c_str()));
            g_dbus_connection_call(m_portal.Bus(), kPortalName, kPortalPath, kBackground, "SetStatus", g_variant_new("(a{sv})", &options), nullptr,
                                   G_DBUS_CALL_FLAGS_NONE, -1, m_portal.Cancellable(), nullptr, nullptr);
        });
    }
}
