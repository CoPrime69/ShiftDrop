// The Linux side of platform/MoveItems.h, which has no shell to do it: renames that never replace
// anything (platform/Staging.h), and copies between filesystems (MoveItem.h).
#include "ErrorText.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "Utf.h"
#include "platform/Errors.h"
#include "platform/FileNames.h"
#include "platform/MoveItems.h"
#include "platform/Staging.h"
#include "platform/linux/Errno.h"
#include "platform/linux/MoveItem.h"

#include <gio/gio.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <linux/magic.h>
#include <memory>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <vector>

namespace sd::platform
{
    namespace
    {
        struct Unref
        {
            void operator()(GFile* f) const { g_object_unref(f); }
        };
        using File = std::unique_ptr<GFile, Unref>;

        File FileAt(const std::string& path) { return File(g_file_new_for_path(path.c_str())); }

        // A GIO error as errno has it.
        int ErrnoOf(GError* error)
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
                case G_IO_ERROR_NOT_SUPPORTED: e = ENOTSUP; break;
                case G_IO_ERROR_FILENAME_TOO_LONG: e = ENAMETOOLONG; break;
                case G_IO_ERROR_INVALID_FILENAME: e = EINVAL; break;   // a FAT drive takes no ":" or "?"
                default: break;
                }
            if (error)
                g_error_free(error);
            return e;
        }

        // The names in a folder. False: it can't be read (errno).
        bool Names(const std::string& folder, std::vector<std::string>& names)
        {
            DIR* dir = opendir(folder.c_str());
            if (!dir)
                return false;
            errno = 0;
            while (const dirent* entry = readdir(dir))
            {
                const std::string name = entry->d_name;
                if (name != "." && name != "..")
                    names.push_back(name);
                errno = 0;
            }
            const int why = errno;
            closedir(dir);
            errno = why;
            return why == 0;
        }

        // Something that was copied, as it was just before: only what still is that goes afterwards.
        struct Copied
        {
            std::string path;
            struct stat was;
        };

        // Can all of it be copied and then removed? Looked at before anything is written: what can't be
        // moved whole stays whole. 0, or why not (errno).
        struct Sizes
        {
            uint64_t all = 0, largest = 0;
        };
        int Check(const std::string& path, dev_t device, Sizes& sizes)
        {
            struct stat st{};
            if (lstat(path.c_str(), &st) != 0)
                return errno;
            if (st.st_dev != device)
                return EBUSY;   // another filesystem is mounted in there
            if (S_ISREG(st.st_mode))
            {
                sizes.all += static_cast<uint64_t>(st.st_size);
                sizes.largest = std::max(sizes.largest, static_cast<uint64_t>(st.st_size));
                return access(path.c_str(), R_OK) == 0 ? 0 : errno;
            }
            if (S_ISLNK(st.st_mode))
                return 0;
            if (!S_ISDIR(st.st_mode))
                return ENOTSUP;   // a pipe, a socket or a device
            std::vector<std::string> names;
            if (!Names(path, names))
                return errno;
            if (!names.empty() && access(path.c_str(), W_OK | X_OK) != 0)
                return errno;
            for (const auto& name : names)
                if (const int why = Check(path + "/" + name, device, sizes))
                    return why;
            return 0;
        }

        // Copies `from` to `to`, which a staging name of ours is or is in: made already when `made`. What
        // it copied is added to `copied`, a folder after what is in it. 0, or why not (errno).
        int Copy(const std::string& from, const std::string& to, bool made, std::vector<Copied>& copied)
        {
            Copied item{ from, {} };
            if (lstat(from.c_str(), &item.was) != 0)
                return errno;
            GError* error = nullptr;
            if (S_ISDIR(item.was.st_mode))
            {
                if (!made && mkdir(to.c_str(), 0700) != 0)
                    return errno;
                std::vector<std::string> names;
                if (!Names(from, names))
                    return errno;
                for (const auto& name : names)
                    if (const int why = Copy(from + "/" + name, to + "/" + name, false, copied))
                        return why;
                // Its permissions and times last: copying into it would change the times, and couldn't
                // into a read-only one. A filesystem that has no such thing (FAT) keeps none of them.
                g_file_copy_attributes(FileAt(from).get(), FileAt(to).get(), static_cast<GFileCopyFlags>(G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA),
                                       nullptr, &error);
                g_clear_error(&error);
            }
            else if (S_ISREG(item.was.st_mode) || S_ISLNK(item.was.st_mode))
            {
                // OVERWRITE replaces only the empty staging file just made. The times and permissions come
                // along, as a move keeps them.
                const auto flags = static_cast<GFileCopyFlags>((made ? G_FILE_COPY_OVERWRITE : 0) | G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA);
                if (!g_file_copy(FileAt(from).get(), FileAt(to).get(), flags, nullptr, nullptr, nullptr, &error))
                    return ErrnoOf(error);
            }
            else
                return ENOTSUP;
            copied.push_back(std::move(item));
            return 0;
        }

        // Removes a staging copy of ours, with what is in it.
        void RemoveOurs(const std::string& path)
        {
            struct stat st{};
            if (lstat(path.c_str(), &st) != 0)
                return;
            if (!S_ISDIR(st.st_mode))
            {
                unlink(path.c_str());
                return;
            }
            chmod(path.c_str(), 0700);   // it may be a copy of a read-only folder
            std::vector<std::string> names;
            Names(path, names);
            for (const auto& name : names)
                RemoveOurs(path + "/" + name);
            rmdir(path.c_str());
        }

        bool Unchanged(const struct stat& was, const struct stat& now)
        {
            return was.st_dev == now.st_dev && was.st_ino == now.st_ino && was.st_size == now.st_size && was.st_mtim.tv_sec == now.st_mtim.tv_sec &&
                   was.st_mtim.tv_nsec == now.st_mtim.tv_nsec;
        }

        // Removes the originals of what was copied. A file changed or put there since stays, and the
        // folders it is in with it. 0, or the first reason one had to stay (errno).
        int RemoveOriginals(const std::vector<Copied>& copied)
        {
            int why = 0;
            for (const auto& item : copied)
            {
                struct stat now{};
                int failed = 0;
                if (S_ISDIR(item.was.st_mode))
                    failed = rmdir(item.path.c_str()) == 0 ? 0 : errno;
                else if (lstat(item.path.c_str(), &now) != 0)
                    failed = errno == ENOENT ? 0 : errno;   // gone by itself
                else if (!Unchanged(item.was, now))
                    failed = EBUSY;
                else
                    failed = unlink(item.path.c_str()) == 0 ? 0 : errno;
                if (failed && !why)
                    why = failed;
            }
            return why;
        }

        // Everything written to the filesystem `folder` is on, out to the disk: an original only goes once
        // pulling out the USB stick its copy is on can't lose it.
        bool WriteOut(const std::string& folder)
        {
            const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (fd < 0)
                return false;
            const bool ok = syncfs(fd) == 0;
            const int why = errno;
            close(fd);
            errno = why;
            return ok;
        }

        std::string ParentOf(const std::string& path)
        {
            const auto parent = std::filesystem::path(path).parent_path().string();
            return parent.empty() ? "." : parent;
        }

        HRESULT MoveAcross(const std::wstring& fromW, const std::wstring& toW, bool* bothExist)
        {
            const auto from = Narrow(fromW), to = Narrow(toW);
            struct stat st{};
            if (lstat(from.c_str(), &st) != 0)
                return LastErrorCode();
            if (struct stat there{}; lstat(to.c_str(), &there) == 0)
                return HResultOfErrno(EEXIST);   // before copying it all for nothing
            Sizes sizes;
            if (const int why = Check(from, st.st_dev, sizes))
                return HResultOfErrno(why);
            // Taking it out of its folder changes that folder.
            if (access(ParentOf(from).c_str(), W_OK | X_OK) != 0)
                return LastErrorCode();
            struct statfs drive{};
            if (statfs(ParentOf(to).c_str(), &drive) == 0)
            {
                if (drive.f_blocks > 0 && drive.f_bsize > 0 && sizes.all / static_cast<uint64_t>(drive.f_bsize) >= drive.f_bavail)
                    return HResultOfErrno(ENOSPC);
                if (drive.f_type == MSDOS_SUPER_MAGIC && sizes.largest > UINT32_MAX)
                    return HResultOfErrno(EFBIG);   // FAT32 has no files over 4 GB
            }

            // Not CreateStagingFile: that goes where outputs do, this beside `to`. Not its name either, which
            // can be as long as a name may be.
            std::wstring stagingW;
            for (int attempt = 0;; ++attempt)
            {
                stagingW = Widen(ParentOf(to)) + L"/" + StagingName(L"move");
                const bool made = S_ISDIR(st.st_mode) ? CreateNewFolder(stagingW) : SUCCEEDED(CreateNewFile(stagingW));
                if (made)
                    break;
                if (errno != EEXIST || attempt == 16)
                    return LastErrorCode();
            }
            const auto staging = Narrow(stagingW);
            std::vector<Copied> copied;
            HRESULT hr = S_OK;
            if (const int why = Copy(from, staging, true, copied))
                hr = HResultOfErrno(why);
            else if (!WriteOut(ParentOf(to)))
                hr = LastErrorCode();
            else if (!RenameWithoutReplacing(stagingW, toW))
                hr = LastErrorCode();
            if (FAILED(hr))
            {
                RemoveOurs(staging);
                return hr;
            }
            // From here on it is there, whole. The rename reaches the disk before any original goes.
            int why = WriteOut(ParentOf(to)) ? 0 : errno;
            if (!why)
                why = RemoveOriginals(copied);
            if (!why)
                return S_OK;
            if (bothExist)
                *bothExist = true;
            return HResultOfErrno(why);
        }

        // Into `folder` as `name`, or the first free "name (2)", "name (3)"...
        void MoveInto(Moving& item, const std::wstring& folder, const std::wstring& name)
        {
            std::wstring stem = name, extension;
            if (const auto dot = name.rfind(L'.'); dot != std::wstring::npos && dot > 0 && !IsFolder(item.from))
            {
                stem = name.substr(0, dot);
                extension = name.substr(dot);
            }
            const auto from = ItemPath(item.from), at = folder.ends_with(L'/') ? folder : folder + L"/";
            HRESULT hr = S_OK;
            for (int n = 1; n < 10000; ++n)
            {
                const auto to = at + (n == 1 ? name : std::format(L"{} ({}){}", stem, n, extension));
                bool bothExist = false;
                hr = MoveWithoutReplacing(from, to, &bothExist);
                if (SUCCEEDED(hr))
                {
                    item.to = to;
                    return;
                }
                if (bothExist)
                {
                    item.error = std::format(L"it was copied to {}, but the original could not be removed: {}", to, HResultMessage(hr));
                    return;
                }
                if (hr != HResultOfErrno(EEXIST))
                    break;
            }
            item.error = HResultMessage(hr);
        }
    }

    HRESULT MoveWithoutReplacing(const std::wstring& from, const std::wstring& to, bool* bothExist)
    {
        // A rename that only changes the case, on a drive that ignores it: nothing else can be in the way.
        if (SameItem(from, to))
            return rename(Narrow(from).c_str(), Narrow(to).c_str()) == 0 ? S_OK : LastErrorCode();
        if (RenameWithoutReplacing(from, to))
            return S_OK;
        return errno == EXDEV ? MoveAcross(from, to, bothExist) : LastErrorCode();
    }

    void MoveItems(std::vector<Moving>& items, const std::wstring& folder)
    {
        for (auto& item : items)
            MoveInto(item, folder, FileName(ItemPath(item.from)));
    }

    void RenameItems(std::vector<Moving>& items)
    {
        for (auto& item : items)
            MoveInto(item, std::filesystem::path(ItemPath(item.from)).parent_path().wstring(), item.name);
    }

    // With the links on the way to it followed, but not the item itself: a link is moved, not what it
    // points to.
    std::wstring ItemPath(const std::wstring& path)
    {
        auto given = Narrow(path);
        while (given.size() > 1 && given.ends_with('/'))
            given.pop_back();
        const auto slash = given.rfind('/');
        if (slash == std::string::npos)
            return path;
        const auto folder = Narrow(FolderPath(Widen(given.substr(0, slash + 1))));
        return Widen((folder.ends_with('/') ? folder : folder + "/") + given.substr(slash + 1));
    }

    std::wstring FolderPath(const std::wstring& path)
    {
        char* real = realpath(Narrow(path).c_str(), nullptr);
        const auto out = real ? Widen(real) : path;
        free(real);
        return out;
    }

    bool SamePath(const std::wstring& a, const std::wstring& b) { return a == b; }
}
