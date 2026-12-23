#include "platform/linux/app/Carry.h"
#include "Log.h"
#include "Utf.h"

namespace sd::linuxapp
{
    GdkContentProvider* FilesToCarry(const std::vector<std::wstring>& files)
    {
        std::vector<GFile*> list;
        std::string copied = "copy";   // x-special/gnome-copied-files: the verb, then a URI a line
        for (const auto& path : files)
        {
            GFile* file = list.emplace_back(g_file_new_for_path(Narrow(path).c_str()));
            gchar* uri = g_file_get_uri(file);
            copied += '\n';
            copied += uri;
            g_free(uri);
        }
        GdkFileList* boxed = gdk_file_list_new_from_array(list.data(), list.size());
        GBytes* bytes = g_bytes_new(copied.data(), copied.size());
        GdkContentProvider* both[] = { gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, boxed), gdk_content_provider_new_for_bytes("x-special/gnome-copied-files", bytes) };
        GdkContentProvider* provider = gdk_content_provider_new_union(both, std::size(both));   // takes them
        g_bytes_unref(bytes);
        g_boxed_free(GDK_TYPE_FILE_LIST, boxed);
        for (GFile* file : list)
            g_object_unref(file);
        return provider;
    }

    std::vector<std::wstring> FilesIn(const GValue* dropped)
    {
        std::vector<std::wstring> files;
        GSList* all = gdk_file_list_get_files(static_cast<GdkFileList*>(g_value_get_boxed(dropped)));
        for (GSList* l = all; l; l = l->next)
            if (gchar* path = g_file_get_path(G_FILE(l->data)))
            {
                files.push_back(Widen(path));
                g_free(path);
            }
        g_slist_free(all);
        return files;
    }

    bool CopyFiles(GdkDisplay* display, const std::vector<std::wstring>& files)
    {
        GdkContentProvider* provider = FilesToCarry(files);
        const bool ok = gdk_clipboard_set_content(gdk_display_get_clipboard(display), provider);
        g_object_unref(provider);
        log::Info(L"carry: {} file(s) {}", files.size(), ok ? L"on the clipboard" : L"could not be copied");
        return ok;
    }
}
