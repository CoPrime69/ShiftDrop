// The Linux side of platform/Files.h.
#include "platform/Files.h"
#include "Utf.h"

#include <algorithm>
#include <utility>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sd::platform
{
    namespace
    {
        constexpr int64_t kUnixEpochTicks = 116444736000000000LL;   // 1970-01-01 in FILETIME ticks

        int64_t Ticks(const timespec& t) { return kUnixEpochTicks + t.tv_sec * 10'000'000 + t.tv_nsec / 100; }

        timespec TimeOf(int64_t ticks)
        {
            const int64_t since = ticks - kUnixEpochTicks;
            timespec t{};
            t.tv_sec = since / 10'000'000;
            int64_t rest = since % 10'000'000;
            if (rest < 0)
            {
                rest += 10'000'000;
                --t.tv_sec;
            }
            t.tv_nsec = rest * 100;
            return t;
        }

        // False when there is no time to set.
        bool TimesOf(int64_t modified, int64_t accessed, timespec (&times)[2])
        {
            if (!modified && !accessed)
                return false;
            times[0] = TimeOf(accessed ? accessed : modified);
            times[1] = modified ? TimeOf(modified) : timespec{ 0, UTIME_OMIT };
            return true;
        }

        Item ItemOf(const struct stat& st)
        {
            Item item;
            item.folder = S_ISDIR(st.st_mode);
            item.other = !S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode);
            item.runnable = S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR) != 0;
            item.size = S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
            item.modified = Ticks(st.st_mtim);
            item.accessed = Ticks(st.st_atim);
            return item;
        }

        File Open(const std::wstring& path, int flags, mode_t mode = 0)
        {
            int fd;
            do
                fd = open(Narrow(path).c_str(), flags | O_CLOEXEC, mode);
            while (fd < 0 && errno == EINTR);
            return File(fd);
        }
    }

    bool File::Close()
    {
        if (m_native == kNone)
            return true;
        // A network drive's full disk often shows only here. Otherwise the error of a call before this one may
        // still be asked about.
        const int why = errno;
        const bool closed = close(static_cast<int>(std::exchange(m_native, kNone))) == 0 || errno == EINTR;
        if (closed)
            errno = why;
        return closed;
    }

    bool File::Read(void* to, size_t size, size_t& read)
    {
        ssize_t n;
        do
            n = ::read(static_cast<int>(m_native), to, std::min<size_t>(size, 1u << 20));
        while (n < 0 && errno == EINTR);
        read = n > 0 ? static_cast<size_t>(n) : 0;
        return n >= 0;
    }

    bool File::Write(const void* bytes, size_t size)
    {
        const int fd = static_cast<int>(m_native);
        const auto* p = static_cast<const char*>(bytes);
        while (size > 0)
        {
            // To a worker that has just ended, as an error and not as a signal (SIGPIPE) that would end us. Only
            // a socket takes it so, and the sealed worker may not send at all: those just write.
            ssize_t n = send(fd, p, std::min<size_t>(size, 1u << 20), MSG_NOSIGNAL);
            if (n < 0 && (errno == ENOTSOCK || errno == EPERM))
                n = write(fd, p, std::min<size_t>(size, 1u << 20));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return false;
            p += n;
            size -= static_cast<size_t>(n);
        }
        return true;
    }

    bool File::Seek(int64_t offset, int whence, int64_t& now)
    {
        const off_t at = lseek(static_cast<int>(m_native), offset, whence);
        if (at < 0)
            return false;
        now = at;
        return true;
    }

    uint64_t File::Size() const
    {
        struct stat st{};
        return fstat(static_cast<int>(m_native), &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
    }

    void File::SetTimes(int64_t modified, int64_t accessed)
    {
        if (timespec times[2]{}; TimesOf(modified, accessed, times))
            futimens(static_cast<int>(m_native), times);
    }

    // Not blocking, in case the file became a pipe since it was looked at: such a one reads as empty.
    File OpenToRead(const std::wstring& path, bool) { return Open(path, O_RDONLY | O_NONBLOCK); }
    File MakeFile(const std::wstring& path, bool runnable) { return Open(path, O_WRONLY | O_CREAT | O_EXCL, runnable ? 0777 : 0666); }
    File Rewrite(const std::wstring& path) { return Open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666); }

    File TemporaryIn(const std::wstring& folder)
    {
        if (File nameless = Open(folder, O_TMPFILE | O_RDWR, 0600))
            return nameless;
        // A file system without nameless files: one whose name goes at once.
        std::string path = Narrow(folder) + "/.spool-XXXXXX";
        const int fd = mkostemp(path.data(), O_CLOEXEC);
        if (fd < 0)
            return {};
        unlink(path.c_str());
        return File(fd);
    }

    std::optional<Item> Look(const std::wstring& path)
    {
        struct stat st{};
        if (stat(Narrow(path).c_str(), &st) != 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)))
            return std::nullopt;
        return ItemOf(st);
    }

    std::vector<Item> List(const std::wstring& folder)
    {
        std::vector<Item> items;
        DIR* dir = opendir(Narrow(folder).c_str());
        if (!dir)
            return items;
        while (const dirent* entry = readdir(dir))
        {
            const std::string_view name = entry->d_name;
            struct stat st{};
            if (name == "." || name == ".." || fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
                continue;
            items.push_back(ItemOf(st));
            items.back().name = Widen(name);
            items.back().lostName = Narrow(items.back().name) != name;
        }
        closedir(dir);
        // Windows lists a folder by name; here the order would be the disk's.
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.name < b.name; });
        return items;
    }

    Folder MakeFolder(const std::wstring& path)
    {
        const auto name = Narrow(path);
        if (mkdir(name.c_str(), 0777) == 0)
            return Folder::Made;
        if (errno != EEXIST)
            return Folder::Failed;
        struct stat st{};
        return lstat(name.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? Folder::Made : Folder::NotAFolder;
    }

    bool RemoveFolder(const std::wstring& path) { return rmdir(Narrow(path).c_str()) == 0; }

    bool Rename(const std::wstring& from, const std::wstring& to)
    {
        const auto a = Narrow(from), b = Narrow(to);
        if (renameat2(AT_FDCWD, a.c_str(), AT_FDCWD, b.c_str(), RENAME_NOREPLACE) == 0)
            return true;
        if (errno != EINVAL && errno != ENOSYS)
            return false;
        // A file system that can't refuse to replace (NFS): looked for first, in a folder only we write to.
        struct stat st{};
        if (lstat(b.c_str(), &st) == 0)
        {
            errno = EEXIST;
            return false;
        }
        return rename(a.c_str(), b.c_str()) == 0;
    }

    bool CopyNew(const std::wstring& from, const std::wstring& to)
    {
        File source = OpenToRead(from);
        struct stat st{};
        if (!source || fstat(static_cast<int>(source.Native()), &st) != 0)
            return false;
        File copy = Open(to, O_WRONLY | O_CREAT | O_EXCL, st.st_mode & 0777);
        if (!copy)
            return false;
        std::vector<char> buffer(1 << 18);
        size_t read = 0;
        bool ok = true;
        while ((ok = source.Read(buffer.data(), buffer.size(), read)) && read > 0)
            if (!(ok = copy.Write(buffer.data(), read)))
                break;
        if (!ok)
        {
            const int why = errno;
            unlink(Narrow(to).c_str());
            errno = why;
            return false;
        }
        copy.SetTimes(Ticks(st.st_mtim), Ticks(st.st_atim));
        return true;
    }

    void SetItemTimes(const std::wstring& path, int64_t modified, int64_t accessed)
    {
        if (timespec times[2]{}; TimesOf(modified, accessed, times))
            utimensat(AT_FDCWD, Narrow(path).c_str(), times, AT_SYMLINK_NOFOLLOW);
    }

    bool NameTaken() { return errno == EEXIST; }
    bool DiskFull() { return errno == ENOSPC || errno == EDQUOT; }
    int ErrorNumber() { return errno; }
    std::wstring WhyFailed() { return Widen(std::strerror(errno)); }
}
