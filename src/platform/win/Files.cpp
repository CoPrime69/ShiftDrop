// The Win32 side of platform/Files.h.
#include "platform/Files.h"
#include "PathUtil.h"

#include <windows.h>
#include <wil/resource.h>

#include <algorithm>
#include <utility>
#include <cstdio>
#include <format>
#include <random>

namespace sd::platform
{
    namespace
    {
        HANDLE H(intptr_t native) { return reinterpret_cast<HANDLE>(native); }
        File Take(HANDLE h) { return File(reinterpret_cast<intptr_t>(h)); }   // INVALID_HANDLE_VALUE is File's "none"

        // "\\?\C:\long\path" or "\\?\UNC\server\share\..." so extraction is not limited to MAX_PATH.
        // Only for paths built from SafeParts: the prefix turns off Windows' own path clean-up.
        std::wstring LongPath(const std::wstring& path)
        {
            if (path.starts_with(L"\\\\?\\"))
                return path;
            if (path.starts_with(L"\\\\"))
                return L"\\\\?\\UNC\\" + path.substr(2);
            return L"\\\\?\\" + path;
        }

        FILETIME ToFileTime(int64_t ticks)
        {
            FILETIME ft{};
            ft.dwLowDateTime = static_cast<DWORD>(static_cast<uint64_t>(ticks) & 0xFFFFFFFFu);
            ft.dwHighDateTime = static_cast<DWORD>(static_cast<uint64_t>(ticks) >> 32);
            return ft;
        }

        int64_t Ticks(const FILETIME& ft)
        {
            return static_cast<int64_t>((static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
        }

        // Of a WIN32_FIND_DATAW or a WIN32_FILE_ATTRIBUTE_DATA.
        template <class Data>
        Item ItemOf(const Data& data)
        {
            Item item;
            item.folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            item.other = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;   // symlinks and junctions
            item.size = item.folder ? 0 : FileSizeOf(data);
            item.modified = Ticks(data.ftLastWriteTime);
            item.accessed = Ticks(data.ftLastAccessTime);
            return item;
        }
    }

    bool File::Close()
    {
        if (m_native == kNone)
            return true;
        return CloseHandle(H(std::exchange(m_native, kNone))) != FALSE;
    }

    bool File::Read(void* to, size_t size, size_t& read)
    {
        DWORD got = 0;
        read = 0;
        if (!ReadFile(H(m_native), to, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &got, nullptr))
            return false;
        read = got;
        return true;
    }

    bool File::Write(const void* bytes, size_t size)
    {
        const auto* p = static_cast<const char*>(bytes);
        while (size > 0)
        {
            DWORD written = 0;
            if (!WriteFile(H(m_native), p, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &written, nullptr) || written == 0)
                return false;
            p += written;
            size -= written;
        }
        return true;
    }

    bool File::Seek(int64_t offset, int whence, int64_t& now)
    {
        LARGE_INTEGER to{}, at{};
        to.QuadPart = offset;
        const DWORD method = whence == SEEK_SET ? FILE_BEGIN : whence == SEEK_CUR ? FILE_CURRENT : FILE_END;
        if (!SetFilePointerEx(H(m_native), to, &at, method))
            return false;
        now = at.QuadPart;
        return true;
    }

    uint64_t File::Size() const
    {
        LARGE_INTEGER size{};
        GetFileSizeEx(H(m_native), &size);
        return static_cast<uint64_t>(size.QuadPart);
    }

    void File::SetTimes(int64_t modified, int64_t accessed)
    {
        if (!modified && !accessed)
            return;
        const FILETIME m = ToFileTime(modified), a = ToFileTime(accessed ? accessed : modified);
        SetFileTime(H(m_native), nullptr, &a, modified ? &m : nullptr);
    }

    File OpenToRead(const std::wstring& path, bool forWorker)
    {
        // Inheritable from the start for the worker (it gets exactly its handles through the handle list,
        // so no other thread's child can pick them up). Read-only: the worker cannot change the archive.
        SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
        return Take(CreateFileW(LongPath(path).c_str(), GENERIC_READ, forWorker ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                forWorker ? &inherit : nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    }

    File MakeFile(const std::wstring& path, bool)
    {
        return Take(CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    }

    File Rewrite(const std::wstring& path)
    {
        return Take(CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    }

    File TemporaryIn(const std::wstring& folder)
    {
        // Delete-on-close, so even a crash leaves nothing behind.
        thread_local std::mt19937 rng{ std::random_device{}() };
        const auto path = folder + std::format(L"\\~spool.{:08x}.sdpart", static_cast<unsigned>(rng()));
        return Take(CreateFileW(LongPath(path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                                nullptr));
    }

    std::optional<Item> Look(const std::wstring& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (!GetFileAttributesExW(LongPath(path).c_str(), GetFileExInfoStandard, &info))
            return std::nullopt;
        return ItemOf(info);
    }

    std::vector<Item> List(const std::wstring& folder)
    {
        std::vector<Item> items;
        WIN32_FIND_DATAW data{};
        wil::unique_hfind find(FindFirstFileExW(LongPath(folder + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
        if (!find)
            return items;
        do
        {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..")
                continue;
            items.push_back(ItemOf(data));
            items.back().name = name;
        } while (FindNextFileW(find.get(), &data));
        return items;
    }

    Folder MakeFolder(const std::wstring& path)
    {
        const auto longPath = LongPath(path);
        if (CreateDirectoryW(longPath.c_str(), nullptr))
            return Folder::Made;
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            return Folder::Failed;
        const DWORD attributes = GetFileAttributesW(longPath.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return Folder::NotAFolder;
        return Folder::Made;
    }

    bool RemoveFolder(const std::wstring& path) { return RemoveDirectoryW(LongPath(path).c_str()) != FALSE; }
    bool Rename(const std::wstring& from, const std::wstring& to) { return MoveFileExW(LongPath(from).c_str(), LongPath(to).c_str(), 0) != FALSE; }
    bool CopyNew(const std::wstring& from, const std::wstring& to) { return CopyFileW(LongPath(from).c_str(), LongPath(to).c_str(), TRUE) != FALSE; }

    void SetItemTimes(const std::wstring& path, int64_t modified, int64_t accessed)
    {
        // FILE_FLAG_BACKUP_SEMANTICS is what lets CreateFile open a folder.
        if (File item = Take(CreateFileW(LongPath(path).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_BACKUP_SEMANTICS, nullptr)))
            item.SetTimes(modified, accessed);
    }

    bool NameTaken() { return GetLastError() == ERROR_FILE_EXISTS; }
    bool DiskFull()
    {
        const DWORD err = GetLastError();
        return err == ERROR_DISK_FULL || err == ERROR_HANDLE_DISK_FULL;
    }
    int ErrorNumber() { return static_cast<int>(GetLastError()); }
    std::wstring WhyFailed() { return std::to_wstring(GetLastError()); }
}
