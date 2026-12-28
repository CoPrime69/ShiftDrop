// The Linux side of platform/FileNames.h: any name but "." and ".." up to 255 bytes, with no slash in it.
// A drive with rules of its own (FAT: no ":" or "?") refuses a name when it gets it.
#include "Strings.h"
#include "Utf.h"
#include "platform/FileNames.h"

#include <glib.h>
#include <sys/stat.h>

namespace sd::platform
{
    std::wstring NameProblem(std::wstring_view name)
    {
        if (name.empty() || name == L"." || name == L"..")
            return L"the name is empty";
        if (name.find(L'/') != std::wstring_view::npos)
            return L"a name can't contain \u201C/\u201D";
        if (name.find(L'\0') != std::wstring_view::npos)
            return L"a name can't contain control characters";
        if (Narrow(name).size() > 255)
            return L"the name is too long";
        return {};
    }

    std::wstring NameKey(std::wstring_view path)
    {
        return std::wstring(path);   // "a.txt" and "A.txt" are two files
    }

    bool SameItem(const std::wstring& from, const std::wstring& to)
    {
        if (from == to)
            return true;
        // On a FAT or exFAT drive they are one, in two cases. (Two hard links are one file too, but two names.)
        struct stat a{}, b{};
        return EqualsNoCase(from, to) && lstat(Narrow(from).c_str(), &a) == 0 && lstat(Narrow(to).c_str(), &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino &&
               (S_ISDIR(a.st_mode) || a.st_nlink == 1);
    }

    bool PathFromFileUrl(const std::wstring& url, std::wstring& path)
    {
        // Local files only: file:///home/... or file://localhost/home/... (Windows' file://server/share is a
        // network share, which a Linux path can't name).
        gchar* host = nullptr;
        gchar* name = g_filename_from_uri(Narrow(url).c_str(), &host, nullptr);
        const bool local = name && (!host || !*host || g_ascii_strcasecmp(host, "localhost") == 0);
        if (local)
            path = Widen(name);
        g_free(host);
        g_free(name);
        return local;
    }
}
