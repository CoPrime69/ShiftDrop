// The Linux side of platform/RecycleBin.h. Outputs go to the freedesktop.org Trash through GIO
// (g_file_trash), as the file manager puts them there, so Files' Trash shows them and can restore
// them. Items go back as they were moved, without replacing anything (MoveItem.h).
#include "Utf.h"
#include "platform/RecycleBin.h"
#include "platform/linux/Errno.h"
#include "platform/linux/MoveItem.h"

#include <gio/gio.h>

#include <cerrno>
#include <filesystem>
#include <memory>
#include <system_error>

namespace sd::platform
{
    namespace
    {
        struct Unref
        {
            void operator()(GFile* f) const { g_object_unref(f); }
        };
        using File = std::unique_ptr<GFile, Unref>;

        File FileAt(const std::wstring& path) { return File(g_file_new_for_path(Narrow(path).c_str())); }

        // A GIO error in Windows' terms, as errno is (Errno.h).
        HRESULT FromError(GError* error)
        {
            int e = EIO;
            if (error && error->domain == G_IO_ERROR)
                switch (error->code)
                {
                case G_IO_ERROR_NOT_FOUND: e = ENOENT; break;
                case G_IO_ERROR_EXISTS: e = EEXIST; break;
                case G_IO_ERROR_PERMISSION_DENIED: e = EACCES; break;
                case G_IO_ERROR_NO_SPACE: e = ENOSPC; break;
                case G_IO_ERROR_READ_ONLY: e = EROFS; break;
                case G_IO_ERROR_NOT_SUPPORTED: e = ENOTSUP; break;   // a filesystem with no trash
                case G_IO_ERROR_WOULD_RECURSE: e = EXDEV; break;     // a folder on another filesystem
                case G_IO_ERROR_CANCELLED: e = ECANCELED; break;
                default: break;
                }
            if (error)
                g_error_free(error);
            return HResultOfErrno(e);
        }
    }

    const wchar_t* RecycleBinName()
    {
        return L"Trash";
    }

    HRESULT RecycleItems(const std::vector<std::wstring>& paths, HWND)
    {
        for (const auto& path : paths)
        {
            GError* error = nullptr;
            if (!g_file_trash(FileAt(path).get(), nullptr, &error))
                return FromError(error);
        }
        return S_OK;
    }

    HRESULT PutItemsBack(const std::vector<PutBack>& items, bool, HWND, std::vector<std::wstring>& alsoThere)
    {
        // A rename is a move into the same folder, under the old name: the same call does both.
        ItemMover mover;
        HRESULT hr = S_OK;
        for (const auto& item : items)
        {
            const auto from = WithoutEndSlash(item.from), to = WithoutEndSlash(item.to);
            // The original folder may have been deleted since: make it again.
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(Narrow(to)).parent_path(), ec);
            if (hr = mover.Move(from, to).hr; FAILED(hr))
                break;
        }
        for (const auto& stayed : mover.Finish())
            alsoThere.push_back(stayed.from);
        return hr;
    }
}
