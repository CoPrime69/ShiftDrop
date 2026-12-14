// The Linux side of platform/RecycleBin.h. Outputs go to the freedesktop.org Trash through GIO
// (g_file_trash), as the file manager puts them there, so Files' Trash shows them and can restore
// them. Items go back by a rename that never replaces anything (platform/Staging.h), and from another
// filesystem by a copy to a staging name of ours that is then renamed the same way.
#include "OutputPath.h"
#include "Utf.h"
#include "platform/Errors.h"
#include "platform/RecycleBin.h"
#include "platform/Staging.h"
#include "platform/linux/Errno.h"

#include <gio/gio.h>

#include <cerrno>
#include <filesystem>
#include <memory>
#include <sys/stat.h>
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

        // A file on another filesystem: copied to a new staging name of ours in `to`'s folder, renamed
        // to `to` without replacing anything, and only then the original removed. If any step fails,
        // only the staging copy goes (it is certainly ours), so a cut-off copy is never left where the
        // original was, and the original stays where it is. A folder can't be moved this way.
        HRESULT MoveAcross(const std::wstring& from, const std::wstring& to)
        {
            std::wstring staging;
            if (const HRESULT hr = CreateStagingFile(to, staging, [](const std::wstring& candidate) { return CreateNewFile(candidate); }); FAILED(hr))
                return hr;
            GError* error = nullptr;
            // OVERWRITE replaces only the empty staging file just made; the original's times and
            // permissions come along, as a move keeps them.
            const bool copied = g_file_copy(FileAt(from).get(), FileAt(staging).get(),
                                            static_cast<GFileCopyFlags>(G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA),
                                            nullptr, nullptr, nullptr, &error);
            HRESULT hr = copied ? S_OK : FromError(error);
            if (SUCCEEDED(hr) && !RenameWithoutReplacing(staging, to))
                hr = LastErrorCode();
            if (FAILED(hr))
            {
                RemoveFile(staging);
                return hr;
            }
            error = nullptr;
            if (!g_file_delete(FileAt(from).get(), nullptr, &error))
                return FromError(error);   // both copies are there now; nothing is lost
            return S_OK;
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

    HRESULT PutItemsBack(const std::vector<PutBack>& items, bool, HWND)
    {
        // A rename is a move into the same folder, under the old name: the same call does both.
        for (const auto& item : items)
        {
            const auto from = Narrow(item.from), to = Narrow(item.to);
            // The original folder may have been deleted since: make it again.
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(to).parent_path(), ec);
            // The old name finding the very same file is a rename that only changed the case, on a
            // filesystem that ignores case (a FAT or exFAT drive): nothing else can be in the way.
            struct stat a{}, b{};
            if (lstat(from.c_str(), &a) == 0 && lstat(to.c_str(), &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino)
            {
                if (rename(from.c_str(), to.c_str()) != 0)
                    return LastErrorCode();
                continue;
            }
            if (RenameWithoutReplacing(item.from, item.to))
                continue;
            if (errno != EXDEV)
                return LastErrorCode();
            if (const HRESULT hr = MoveAcross(item.from, item.to); FAILED(hr))
                return hr;
        }
        return S_OK;
    }
}
