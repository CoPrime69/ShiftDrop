// Portal calls over GDBus (Portal.h).
#include "platform/linux/app/Portal.h"
#include "Log.h"
#include "Utf.h"
#include "platform/linux/DesktopSettings.h"

#include <unistd.h>

#include <atomic>
#include <format>

namespace sd::linuxapp
{
    namespace
    {
        std::atomic<unsigned> g_token{ 0 };
    }

    namespace
    {
        std::string CallerPath(const char* kind, const std::string& uniqueName, const std::string& token)
        {
            std::string sender = uniqueName.starts_with(':') ? uniqueName.substr(1) : uniqueName;
            for (char& c : sender)
                if (c == '.')
                    c = '_';
            return std::string(kPortalPath) + "/" + kind + "/" + sender + "/" + token;
        }
    }

    std::string PortalRequestPath(const std::string& uniqueName, const std::string& token)
    {
        return CallerPath("request", uniqueName, token);
    }

    std::string PortalSessionPath(const std::string& uniqueName, const std::string& token)
    {
        return CallerPath("session", uniqueName, token);
    }

    // One waiting request: its Response subscription and what to do with the answer.
    struct PortalClient::Pending
    {
        std::weak_ptr<PortalClient*> owner;
        guint sub = 0;
        Done done;
    };

    PortalClient::PortalClient(GDBusConnection* bus)
        : m_bus(G_DBUS_CONNECTION(g_object_ref(bus))), m_cancel(g_cancellable_new()), m_alive(std::make_shared<PortalClient*>(this))
    {
    }

    PortalClient::~PortalClient()
    {
        m_alive.reset();
        g_cancellable_cancel(m_cancel);
        for (const guint sub : m_subs)
            g_dbus_connection_signal_unsubscribe(m_bus, sub);
        g_object_unref(m_cancel);
        g_object_unref(m_bus);
    }

    std::string PortalClient::Token()
    {
        return std::format("shiftdrop{}_{}", getpid(), ++g_token);
    }

    void PortalClient::Request(const char* interface, const char* method, GVariant* args, const std::string& token, Done done)
    {
        auto* pending = new Pending{ m_alive, 0, std::move(done) };
        const std::string path = PortalRequestPath(g_dbus_connection_get_unique_name(m_bus), token);
        pending->sub = g_dbus_connection_signal_subscribe(
            m_bus, kPortalName, "org.freedesktop.portal.Request", "Response", path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection* c, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* args, gpointer data) {
                auto* p = static_cast<Pending*>(data);
                // Anything but the Response's own signature is a failed request, as a failed call is.
                guint32 code = 2;
                GVariant* results = nullptr;
                if (g_variant_is_of_type(args, G_VARIANT_TYPE("(ua{sv})")))
                    g_variant_get(args, "(u@a{sv})", &code, &results);
                // Taken out first: unsubscribing frees `p`.
                const auto owner = p->owner.lock();
                const Done done = p->done;
                const guint sub = p->sub;
                if (owner)
                    (*owner)->m_subs.erase(sub);
                g_dbus_connection_signal_unsubscribe(c, sub);
                if (owner)
                    done(code, results);
                if (results)
                    g_variant_unref(results);
            },
            pending, [](gpointer data) { delete static_cast<Pending*>(data); });
        m_subs.insert(pending->sub);
        struct Call
        {
            std::weak_ptr<PortalClient*> owner;
            GDBusConnection* bus;
            guint sub;
            Done done;
        };
        g_dbus_connection_call(m_bus, kPortalName, kPortalPath, interface, method, args, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, -1, m_cancel,
                               [](GObject* source, GAsyncResult* result, gpointer data) {
                                   const std::unique_ptr<Call> call(static_cast<Call*>(data));
                                   GError* error = nullptr;
                                   GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                                   if (reply)
                                   {
                                       g_variant_unref(reply);
                                       return;   // the Response will come
                                   }
                                   g_error_free(error);
                                   const auto owner = call->owner.lock();
                                   if (owner)
                                       (*owner)->m_subs.erase(call->sub);
                                   g_dbus_connection_signal_unsubscribe(call->bus, call->sub);
                                   if (owner)
                                       call->done(2, nullptr);
                               },
                               new Call{ m_alive, m_bus, pending->sub, pending->done });
    }

    void PortalClient::Register(const std::string& appId, std::function<void()> next)
    {
        // Once per connection (DesktopSettings.h): the portal refuses a second registration anyway.
        if (platform::AskedPortalRegistry(m_bus))
        {
            next();
            return;
        }
        platform::MarkPortalRegistryAsked(m_bus);
        struct Then
        {
            std::weak_ptr<PortalClient*> owner;
            std::wstring appId;
            std::function<void()> next;
        };
        g_dbus_connection_call(m_bus, kPortalName, kPortalPath, "org.freedesktop.host.portal.Registry", "Register",
                               g_variant_new("(s@a{sv})", appId.c_str(), g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0)), nullptr,
                               G_DBUS_CALL_FLAGS_NONE, -1, m_cancel,
                               [](GObject* source, GAsyncResult* result, gpointer data) {
                                   const std::unique_ptr<Then> then(static_cast<Then*>(data));
                                   GError* error = nullptr;
                                   if (GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error))
                                       g_variant_unref(reply);
                                   // Without a Registry (before 1.19) the portal goes on without it; any
                                   // other refusal shows later as a portal that won't serve this app.
                                   if (error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
                                       log::Warn(L"portal: registering {} failed: {}", then->appId, Widen(error->message));
                                   g_clear_error(&error);
                                   if (then->owner.lock())
                                       then->next();
                               },
                               new Then{ m_alive, Widen(appId), std::move(next) });
    }
}
