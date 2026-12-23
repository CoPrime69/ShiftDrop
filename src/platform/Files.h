#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Open files, the ends of a pipe, and folders, for what works on them directly: the archives (src/archive).
// A path may be longer than Windows' old limit. Times are FILETIME ticks (100 ns since 1601, UTC); 0 is
// none. When a call fails, the four functions at the end say why, read straight after it.
namespace sd::platform
{
    class File
    {
    public:
        File() = default;
        explicit File(intptr_t native) : m_native(native) {}   // a HANDLE or a descriptor; closed with this
        ~File() { Close(); }
        File(File&& other) noexcept : m_native(std::exchange(other.m_native, kNone)) {}
        File& operator=(File&& other) noexcept
        {
            if (this != &other)
            {
                Close();
                m_native = std::exchange(other.m_native, kNone);
            }
            return *this;
        }
        File(const File&) = delete;
        File& operator=(const File&) = delete;

        explicit operator bool() const { return m_native != kNone; }
        intptr_t Native() const { return m_native; }
        bool Close();   // false when the system says that what was written didn't all get there

        bool Read(void* to, size_t size, size_t& read);   // what there is, up to `size`; 0 at the end
        bool Write(const void* bytes, size_t size);       // all of it
        bool Seek(int64_t offset, int whence, int64_t& now);   // SEEK_SET, SEEK_CUR, SEEK_END
        uint64_t Size() const;
        void SetTimes(int64_t modified, int64_t accessed);

    private:
        static constexpr intptr_t kNone = -1;
        intptr_t m_native = kNone;
    };

    // `forWorker`: the archive worker gets it as well (sandbox/ArchiveWorker.h), and on Windows nobody writes
    // to it meanwhile.
    File OpenToRead(const std::wstring& path, bool forWorker = false);
    // A new file; fails when the name is taken (NameTaken). `runnable`: a program or a script, where files
    // say so themselves (Linux).
    File MakeFile(const std::wstring& path, bool runnable = false);
    // A staging file of ours, from the start.
    File Rewrite(const std::wstring& path);
    // A nameless or hidden file in `folder` to write and read back, gone as soon as it is closed, and after a crash.
    File TemporaryIn(const std::wstring& folder);

    struct Item
    {
        std::wstring name;       // List only
        bool folder = false;
        bool other = false;      // a link, which can point anywhere, even at a parent; or no file at all (a device, a pipe)
        bool runnable = false;   // always false on Windows
        bool lostName = false;   // Linux: its name isn't UTF-8, so `name` doesn't name it any more
        uint64_t size = 0;
        int64_t modified = 0, accessed = 0;
    };
    std::optional<Item> Look(const std::wstring& path);      // nothing when there is nothing to read there
    std::vector<Item> List(const std::wstring& folder);      // without "." and ".."

    enum class Folder
    {
        Made,         // now, or it was there already
        NotAFolder,   // a file or a link has its name
        Failed,
    };
    Folder MakeFolder(const std::wstring& path);
    bool RemoveFolder(const std::wstring& path);                           // an empty one
    bool Rename(const std::wstring& from, const std::wstring& to);         // never replaces
    bool CopyNew(const std::wstring& from, const std::wstring& to);        // never replaces
    void SetItemTimes(const std::wstring& path, int64_t modified, int64_t accessed);   // a file's or a folder's

    // Of the last of these calls that failed on this thread.
    bool NameTaken();
    bool DiskFull();
    int ErrorNumber();
    std::wstring WhyFailed();   // Windows: the number; Linux: the system's words
}
