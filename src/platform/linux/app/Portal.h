#pragma once
#include <gio/gio.h>

#include <functional>
#include <memory>
#include <set>
#include <string>

// Calls to the desktop's portals (xdg-desktop-portal) over GDBus. A portal method returns at once
// with a Request object; the answer comes later, as that object's Response signal. The client
// subscribes to the object's path before it calls: the path follows from its own bus name and a
// token it chooses (PortalRequestPath).
namespace sd::linuxapp
{
    inline constexpr const char* kPortalName = "org.freedesktop.portal.Desktop";
    inline constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";

    // The object path the portal answers a request on: /org/freedesktop/portal/desktop/request/<the
    // caller's unique name without ':' and with '.' as '_'>/<token>.
    std::string PortalRequestPath(const std::string& uniqueName, const std::string& token);
    // A session's path, the same way: .../desktop/session/<the caller's name, so>/<token>.
    std::string PortalSessionPath(const std::string& uniqueName, const std::string& token);

    // The portal calls of one object (the shortcuts, the background request...). Answers that come
    // after it is gone are dropped, and its subscriptions and calls end with it. Main context only:
    // the one that is the thread's default when it is made.
    class PortalClient
    {
    public:
        // The Response: 0 done, 1 cancelled by the user, 2 anything else (a failed call is a 2 with
        // no results). `results` is borrowed for the call.
        using Done = std::function<void(guint32 code, GVariant* results)>;

        explicit PortalClient(GDBusConnection* bus);
        ~PortalClient();
        PortalClient(const PortalClient&) = delete;
        PortalClient& operator=(const PortalClient&) = delete;

        GDBusConnection* Bus() const { return m_bus; }
        GCancellable* Cancellable() const { return m_cancel; }   // cancelled when this goes
        // A new handle_token, unique in this process.
        static std::string Token();

        // Calls `method` of `interface` on the portal with `args` (floating; its options must carry
        // `token` as "handle_token"), then `done` with the Response.
        void Request(const char* interface, const char* method, GVariant* args, const std::string& token, Done done);

        // Tells the portal which app this is (org.freedesktop.host.portal.Registry), as an app that
        // isn't a Flatpak must before it asks for anything; then `next`, also when the portal is too old
        // to have a Registry (before 1.19), which goes on without it.
        void Register(const std::string& appId, std::function<void()> next);

    private:
        struct Pending;
        GDBusConnection* m_bus;
        GCancellable* m_cancel;
        std::set<guint> m_subs;   // Response subscriptions still waiting
        // Replies and signals that come after this is gone find it expired.
        std::shared_ptr<PortalClient*> m_alive;
    };
}
