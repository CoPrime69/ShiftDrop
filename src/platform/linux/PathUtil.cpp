// The Linux version of src/PathUtil.cpp. Paths here are POSIX paths: '/' is the only separator, a
// backslash is part of a name, and names compare case-sensitively, as Linux filesystems do.
#include "PathUtil.h"
#include "Utf.h"

#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace sd
{
    namespace
    {
        bool Stat(const std::wstring& path, struct stat& st)
        {
            return stat(Narrow(path).c_str(), &st) == 0;
        }
    }

    std::wstring FileName(std::wstring_view path)
    {
        const auto slash = path.rfind(L'/');
        return std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
    }

    bool PathExists(const std::wstring& path)
    {
        // lstat: a symbolic link takes its name even when what it points to is gone, as on Windows.
        struct stat st{};
        return lstat(Narrow(path).c_str(), &st) == 0;
    }

    bool IsFolder(const std::wstring& path)
    {
        struct stat st{};
        return Stat(path, st) && S_ISDIR(st.st_mode);
    }

    // A regular file (or a link to one): not a named pipe, a device or a socket, which can't be read as
    // a file and which Windows has no counterpart of.
    bool IsFile(const std::wstring& path)
    {
        struct stat st{};
        return Stat(path, st) && S_ISREG(st.st_mode);
    }

    uint64_t FileSize(const std::wstring& path)
    {
        struct stat st{};
        return Stat(path, st) && S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
    }

    bool IsWithin(std::wstring_view path, std::wstring_view folder, bool allowSame)
    {
        if (folder.empty() || path.size() < folder.size() || path.substr(0, folder.size()) != folder)
            return false;
        if (path.size() == folder.size())
            return allowSame;
        return folder.back() == L'/' || path[folder.size()] == L'/';   // "/a" holds "/a/x" but not "/ab"
    }

    std::wstring ThisExe()
    {
        std::string path(256, '\0');
        for (;;)
        {
            const ssize_t n = readlink("/proc/self/exe", path.data(), path.size());
            if (n <= 0)
                return {};
            if (static_cast<size_t>(n) < path.size())
            {
                path.resize(static_cast<size_t>(n));
                return Widen(path);
            }
            path.resize(path.size() * 2);   // cut short: a long path
        }
    }

    std::wstring EngineExe(const wchar_t* envVar, std::wstring_view name)
    {
        if (const char* value = std::getenv(Narrow(envVar).c_str()); value && *value)
        {
            const auto env = Widen(value);
            return PathExists(env) ? env : std::wstring();
        }
        const auto self = ThisExe();
        if (self.empty())
            return {};
        const auto exe = self.substr(0, self.rfind(L'/')) + L"/engines/" + std::wstring(name);
        return PathExists(exe) ? exe : std::wstring();
    }
}
