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
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <linux/magic.h>
#include <map>
#include <memory>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <utility>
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

        // FAT and exFAT: the drives with rules of their own for names, and no links.
        bool IsFat(const struct statfs& drive)
        {
            constexpr long kExfat = 0x2011BAB0;
            return drive.f_type == MSDOS_SUPER_MAGIC || drive.f_type == kExfat;
        }
        bool FatTakes(const std::string& name)
        {
            if (name.ends_with('.') || name.ends_with(' '))
                return false;
            return std::none_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) < 32 || std::strchr("<>:\"\\|?*", c); });
        }

        // Is a filesystem mounted here? (Its device alone doesn't say: a Btrfs subvolume has one of its own.)
        bool IsMountPoint(const std::string& path)
        {
            struct statx st{};
            return statx(AT_FDCWD, path.c_str(), AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT, STATX_BASIC_STATS, &st) == 0 &&
                   (st.stx_attributes & st.stx_attributes_mask & STATX_ATTR_MOUNT_ROOT);
        }

        // Can all of an item be copied, and then removed? Looked at before anything is written: what can't
        // be moved whole stays whole.
        struct Checking
        {
            dev_t device = 0;          // the item's
            bool toFat = false;        // where it goes
            uint64_t space = 0, largest = 0;
            std::wstring error;

            int Refuse(int why, std::wstring says)
            {
                error = std::move(says);
                return why;
            }
            // 0, or why not (errno).
            int Check(const std::string& path)
            {
                struct stat st{};
                if (lstat(path.c_str(), &st) != 0)
                    return errno;
                if (st.st_dev != device || (S_ISDIR(st.st_mode) && IsMountPoint(path)))
                    return Refuse(EBUSY, L"another drive is mounted there");
                const auto name = path.substr(path.rfind('/') + 1);
                if (toFat && (S_ISLNK(st.st_mode) || !FatTakes(name)))
                    return Refuse(ENOTSUP, S_ISLNK(st.st_mode) ? std::format(L"that drive can't hold links, as \u201C{}\u201D is", Widen(name))
                                                               : std::format(L"that drive can't hold a name like \u201C{}\u201D", Widen(name)));
                if (S_ISREG(st.st_mode))
                {
                    const auto size = static_cast<uint64_t>(st.st_size);
                    space += std::min(size, static_cast<uint64_t>(st.st_blocks) * 512);   // a file with holes takes less
                    largest = std::max(largest, size);
                    return access(path.c_str(), R_OK) == 0 ? 0 : errno;
                }
                if (S_ISLNK(st.st_mode))
                    return 0;
                if (!S_ISDIR(st.st_mode))
                    return Refuse(ENOTSUP, std::format(L"\u201C{}\u201D is not a file", Widen(name)));   // a pipe, a socket or a device
                std::vector<std::string> names;
                if (!Names(path, names))
                    return errno;
                if (!names.empty() && access(path.c_str(), W_OK | X_OK) != 0)
                    return errno;
                for (const auto& inside : names)
                    if (const int why = Check(path + "/" + inside))
                        return why;
                return 0;
            }
        };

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

        // Not its inode number: FAT drives make those up, and change them.
        bool Unchanged(const struct stat& was, const struct stat& now)
        {
            return (was.st_mode & S_IFMT) == (now.st_mode & S_IFMT) && was.st_size == now.st_size && was.st_mtim.tv_sec == now.st_mtim.tv_sec &&
                   was.st_mtim.tv_nsec == now.st_mtim.tv_nsec;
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

        // Is `to` inside the folder `from`, whatever way round it is reached (a bind mount)?
        bool IsInside(const std::string& to, const struct stat& from)
        {
            struct stat st{};
            for (auto at = std::filesystem::path(ParentOf(to));; at = at.parent_path())
            {
                if (stat(at.c_str(), &st) == 0 && st.st_dev == from.st_dev && st.st_ino == from.st_ino)
                    return true;
                if (at == at.parent_path() || at.empty())
                    return false;
            }
        }

        // A new staging name of ours beside `to`. Not CreateStagingFile's: that goes where outputs do, and is
        // made from the item's name, which can be as long as a name may be. Only the user can read it: the
        // original may be private, and gets its own permissions at the end.
        HRESULT MakeStaging(const std::string& to, bool folder, std::wstring& staging)
        {
            for (int attempt = 0;; ++attempt)
            {
                staging = Widen(ParentOf(to)) + L"/" + StagingName(L"move");
                if (folder ? CreateNewFolder(staging) : SUCCEEDED(CreateNewFile(staging)))
                {
                    chmod(Narrow(staging).c_str(), folder ? 0700 : 0600);
                    return S_OK;
                }
                if (errno != EEXIST || attempt == 16)
                    return LastErrorCode();
            }
        }

        // Into `folder` as `name`, or the first free "name (2)", "name (3)"...
        void MoveInto(ItemMover& mover, Moving& item, const std::wstring& folder, const std::wstring& name)
        {
            std::wstring stem = name, extension;
            if (const auto dot = name.rfind(L'.'); dot != std::wstring::npos && dot > 0 && !IsFolder(item.from))
            {
                stem = name.substr(0, dot);
                extension = name.substr(dot);
            }
            const auto from = ItemPath(item.from), at = folder.ends_with(L'/') ? folder : folder + L"/";
            for (int n = 1;; ++n)
            {
                const auto to = at + (n == 1 ? name : std::format(L"{} ({}){}", stem, n, extension));
                const auto result = mover.Move(from, to);
                if (SUCCEEDED(result.hr))
                {
                    item.to = to;
                    return;
                }
                if (result.taken && n < 10000)
                    continue;
                item.error = result.error.empty() ? HResultMessage(result.hr) : result.error;
                return;
            }
        }

        // The originals go; an item whose original had to stay did not move, though its copy is there.
        void FinishItems(ItemMover& mover, std::vector<Moving>& items)
        {
            for (const auto& stayed : mover.Finish())
                for (auto& item : items)
                    if (item.to == stayed.to)
                    {
                        item.error = std::format(L"it was copied to {}, but the original could not be removed: {}", stayed.to, stayed.error);
                        item.to.clear();
                    }
        }
    }

    // Copies `from` to `to`, which a staging name of ours is or is in: made already when `made`. What it
    // copied is added to `copied`, a folder after what is in it. A file with two names in there (hard
    // links) becomes two files. 0, or why not (errno).
    int ItemMover::Copy(const std::string& from, const std::string& to, bool made, std::vector<Copied>& copied)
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

    ItemMover::Result ItemMover::MoveAcross(const std::wstring& fromW, const std::wstring& toW)
    {
        const auto because = [](int why, std::wstring error = {}) { return Result{ HResultOfErrno(why), false, std::move(error) }; };
        const auto from = Narrow(fromW), to = Narrow(toW);
        struct stat st{}, there{};
        if (lstat(from.c_str(), &st) != 0)
            return because(errno);
        if (lstat(to.c_str(), &there) == 0)
            return { HResultOfErrno(EEXIST), true, {} };   // before copying it all for nothing
        const bool folder = S_ISDIR(st.st_mode);
        if (folder && IsInside(to, st))
            return because(EINVAL, L"a folder can't be moved into itself");

        struct statfs drive{}, home{};
        const bool known = statfs(ParentOf(to).c_str(), &drive) == 0;
        Checking checking;
        checking.device = st.st_dev;
        checking.toFat = known && IsFat(drive);
        if (const int why = checking.Check(from))
            return because(why, checking.error);
        // Taking it out of its folder changes that folder.
        if (access(ParentOf(from).c_str(), W_OK | X_OK) != 0)
            return because(errno);
        if (known)
        {
            // Two Btrfs subvolumes are one filesystem, where a copy shares the space.
            const bool shared = statfs(ParentOf(from).c_str(), &home) == 0 && std::memcmp(&home.f_fsid, &drive.f_fsid, sizeof(home.f_fsid)) == 0 && home.f_type == drive.f_type;
            if (!shared && drive.f_blocks > 0 && drive.f_bsize > 0 && checking.space / static_cast<uint64_t>(drive.f_bsize) >= drive.f_bavail)
                return because(ENOSPC);
            if (drive.f_type == MSDOS_SUPER_MAGIC && checking.largest > UINT32_MAX)
                return because(EFBIG);   // FAT32 has no files over 4 GB
        }

        std::wstring staging;
        if (const HRESULT hr = MakeStaging(to, folder, staging); FAILED(hr))
            return { hr, false, {} };
        Pending moved{ fromW, toW, {} };
        Result result;
        if (const int why = Copy(from, Narrow(staging), true, moved.originals))
            // A name taken in there is another of its own, "makefile" beside "Makefile", on a drive that
            // ignores case. Not one to try another name for the whole of it.
            result = because(why, why == EEXIST ? L"two names in it are the same one on that drive" : L"");
        else if (!RenameWithoutReplacing(staging, toW))
            result = { LastErrorCode(), errno == EEXIST, {} };
        if (FAILED(result.hr))
        {
            RemoveOurs(Narrow(staging));
            return result;
        }
        m_pending.push_back(std::move(moved));
        return result;
    }

    ItemMover::Result ItemMover::Move(const std::wstring& from, const std::wstring& to)
    {
        // The same item again, or one in it or around it, finds it as it is once moved: gone.
        for (const auto& p : m_pending)
            if (IsWithin(from, p.from, true) || IsWithin(p.from, from))
            {
                auto stayed = Finish();
                m_stayed = std::move(stayed);
                break;
            }
        if (from != to && SameItem(from, to))
        {
            // Only the case changes, on a drive that ignores it: renaming it straight away does nothing there.
            std::wstring between = Widen(ParentOf(Narrow(to))) + L"/" + StagingName(L"move");
            if (!RenameWithoutReplacing(from, between))
                return { LastErrorCode(), false, {} };
            if (RenameWithoutReplacing(between, to))
                return {};
            const Result failed{ LastErrorCode(), errno == EEXIST, {} };
            RenameWithoutReplacing(between, from);
            return failed;
        }
        if (RenameWithoutReplacing(from, to))
            return {};
        const int why = errno;
        if (why == EXDEV)
            return MoveAcross(from, to);
        return { HResultOfErrno(why), why == EEXIST, {} };
    }

    std::vector<ItemMover::Stayed> ItemMover::Finish()
    {
        // Out to the disk first: an original only goes once pulling out the USB stick its copy is on can't
        // lose it. Once for each filesystem, however many items went to it.
        std::map<dev_t, int> written;
        for (const auto& p : m_pending)
        {
            const auto folder = ParentOf(Narrow(p.to));
            struct stat st{};
            int why = stat(folder.c_str(), &st) == 0 ? 0 : errno;
            if (!why)
            {
                const auto [it, first] = written.try_emplace(st.st_dev, 0);
                if (first)
                    it->second = WriteOut(folder) ? 0 : errno;
                why = it->second;
            }
            std::wstring error = why ? HResultMessage(HResultOfErrno(why)) : std::wstring();
            for (const auto& item : p.originals)
            {
                if (why)
                    break;
                // A file changed or put there since it was copied stays, and the folders it is in with it.
                struct stat now{};
                int failed = 0;
                if (S_ISDIR(item.was.st_mode))
                    failed = rmdir(item.path.c_str()) == 0 ? 0 : errno;
                else if (lstat(item.path.c_str(), &now) != 0)
                    failed = errno == ENOENT ? 0 : errno;   // gone by itself
                else if (!Unchanged(item.was, now))
                    failed = -1;
                else
                    failed = unlink(item.path.c_str()) == 0 ? 0 : errno;
                if (failed && error.empty())
                    error = failed == -1 || failed == ENOTEMPTY ? std::format(L"\u201C{}\u201D changed while it was moved", FileName(Widen(item.path)))
                                                               : HResultMessage(HResultOfErrno(failed));
            }
            if (!error.empty())
                m_stayed.push_back({ p.from, p.to, std::move(error) });
        }
        m_pending.clear();
        return std::exchange(m_stayed, {});
    }

    void MoveItems(std::vector<Moving>& items, const std::wstring& folder)
    {
        ItemMover mover;
        for (auto& item : items)
            MoveInto(mover, item, folder, FileName(ItemPath(item.from)));
        FinishItems(mover, items);
    }

    void RenameItems(std::vector<Moving>& items)
    {
        ItemMover mover;
        for (auto& item : items)
            MoveInto(mover, item, std::filesystem::path(ItemPath(item.from)).parent_path().wstring(), item.name);
        FinishItems(mover, items);
    }

    std::wstring WithoutEndSlash(const std::wstring& path)
    {
        const auto end = path.find_last_not_of(L'/');
        return end == std::wstring::npos ? path.substr(0, 1) : path.substr(0, end + 1);
    }

    // With the links on the way to it followed, but not the item itself: a link is moved, not what it
    // points to.
    std::wstring ItemPath(const std::wstring& path)
    {
        const auto given = Narrow(WithoutEndSlash(path));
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
