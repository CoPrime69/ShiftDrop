// Showing files in the file manager (FileManager.h).
#include "platform/linux/app/FileManager.h"
#include "Utf.h"

#include <filesystem>
#include <memory>

namespace sd::linuxapp
{
    std::vector<std::string> RevealUris(const std::vector<std::wstring>& files)
    {
        constexpr size_t kFolders = 4;
        std::vector<std::wstring> folders;
        std::vector<std::string> uris;
        for (const auto& f : files)
        {
            const auto folder = std::filesystem::path(f).parent_path().wstring();
            bool known = false;
            for (const auto& seen : folders)
                known = known || seen == folder;
            if (!known)
            {
                if (folders.size() == kFolders)
                    continue;
                folders.push_back(folder);
            }
            gchar* uri = g_filename_to_uri(Narrow(f).c_str(), nullptr, nullptr);
            if (uri)
                uris.emplace_back(uri);
            g_free(uri);
        }
        return uris;
    }

    void ShowInFileManager(GDBusConnection* bus, const std::vector<std::wstring>& files, std::function<void(bool)> done)
    {
        const auto uris = RevealUris(files);
        if (uris.empty())
        {
            done(false);
            return;
        }
        GVariantBuilder list;
        g_variant_builder_init(&list, G_VARIANT_TYPE("as"));
        for (const auto& u : uris)
            g_variant_builder_add(&list, "s", u.c_str());
        // The file manager is started for the call if it isn't running (D-Bus activation).
        g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems",
                               g_variant_new("(ass)", &list, ""), nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
                               [](GObject* source, GAsyncResult* result, gpointer data) {
                                   const std::unique_ptr<std::function<void(bool)>> then(static_cast<std::function<void(bool)>*>(data));
                                   GError* error = nullptr;
                                   GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                                   if (reply)
                                       g_variant_unref(reply);
                                   if (error)
                                       g_error_free(error);
                                   (*then)(reply != nullptr);
                               },
                               new std::function<void(bool)>(std::move(done)));
    }
}
