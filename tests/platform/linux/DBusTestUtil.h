#pragma once
// A private D-Bus for the Linux app's tests (GTestDBus starts a dbus-daemon of its own), connections to
// it, and turning this thread's main context while waiting, as the code under test answers there.
#include <gio/gio.h>

#include <chrono>
#include <optional>
#include <string>
#include <functional>
#include <thread>
#include <vector>

namespace sd::test
{
    // Turns this thread's main context (its default one, or the global default) until `done`, for at most
    // a few seconds.
    inline bool RunUntil(const std::function<bool()>& done)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!done())
        {
            if (std::chrono::steady_clock::now() > end)
                return false;
            while (g_main_context_iteration(g_main_context_get_thread_default(), FALSE))
            {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

    // Turns the main context for `ms` milliseconds, whatever happens.
    inline void Turn(int ms)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end)
        {
            while (g_main_context_iteration(g_main_context_get_thread_default(), FALSE))
            {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // The tests need dbus-daemon to start a bus of their own.
    inline bool HaveDaemon()
    {
        gchar* path = g_find_program_in_path("dbus-daemon");
        g_free(path);
        return path != nullptr;
    }

    // A dbus-daemon of the test's own, with no services it could start. Going down, GTestDBus unsets
    // the session bus's address and $XDG_RUNTIME_DIR and $DISPLAY for the whole process; they are put
    // back as they were (LinuxTestMain.cpp's), so a later look for a session bus still finds none.
    struct Bus
    {
        static constexpr const char* kKept[] = { "DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR", "DISPLAY" };
        std::vector<std::optional<std::string>> saved;
        GTestDBus* daemon = g_test_dbus_new(G_TEST_DBUS_NONE);
        Bus()
        {
            for (const char* name : kKept)
            {
                const char* value = g_getenv(name);
                saved.push_back(value ? std::optional<std::string>(value) : std::nullopt);
            }
            g_test_dbus_up(daemon);
        }
        ~Bus()
        {
            g_test_dbus_down(daemon);
            g_object_unref(daemon);
            for (size_t i = 0; i < saved.size(); ++i)
                if (saved[i])
                    g_setenv(kKept[i], saved[i]->c_str(), TRUE);
                else
                    g_unsetenv(kKept[i]);
        }
        Bus(const Bus&) = delete;
        Bus& operator=(const Bus&) = delete;
        GDBusConnection* Connect() const
        {
            return g_dbus_connection_new_for_address_sync(g_test_dbus_get_bus_address(daemon),
                                                          static_cast<GDBusConnectionFlags>(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                                                            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
                                                          nullptr, nullptr, nullptr);
        }
    };

    // A connection, released at the end.
    struct Connection
    {
        GDBusConnection* c;
        explicit Connection(const Bus& bus) : c(bus.Connect()) {}
        ~Connection()
        {
            g_dbus_connection_close_sync(c, nullptr, nullptr);
            g_object_unref(c);
        }
        Connection(const Connection&) = delete;
        Connection& operator=(const Connection&) = delete;
    };

    // Waits until `name` has an owner on the bus `c` is on: a service owns its name a moment after it is
    // made, and a call to the name before that finds nobody.
    inline bool WaitForOwner(GDBusConnection* c, const std::string& name)
    {
        return RunUntil([&] {
            GVariant* r = g_dbus_connection_call_sync(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
                                                      g_variant_new("(s)", name.c_str()), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, nullptr);
            gboolean owned = FALSE;
            if (r)
            {
                g_variant_get(r, "(b)", &owned);
                g_variant_unref(r);
            }
            return owned != FALSE;
        });
    }

    // An asynchronous call, waited for.
    inline GVariant* Call(GDBusConnection* c, const std::string& dest, const char* path, const char* interface, const char* method, GVariant* args)
    {
        GVariant* reply = nullptr;
        bool done = false;
        struct Wait
        {
            GVariant** reply;
            bool* done;
        } wait{ &reply, &done };
        g_dbus_connection_call(c, dest.c_str(), path, interface, method, args, nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr,
                               [](GObject* source, GAsyncResult* result, gpointer data) {
                                   auto* w = static_cast<Wait*>(data);
                                   *w->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr);
                                   *w->done = true;
                               },
                               &wait);
        RunUntil([&] { return done; });
        return reply;
    }
}
