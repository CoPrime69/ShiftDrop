// The Windows side of platform/FileNames.h: Windows' own rules, which a name has to keep to on any drive.
#include "Strings.h"
#include "platform/FileNames.h"

#include <windows.h>
#include <shlwapi.h>

#include <cwctype>
#include <format>

namespace sd::platform
{
    std::wstring NameProblem(std::wstring_view name)
    {
        if (name.empty() || name == L"." || name == L"..")
            return L"the name is empty";
        if (name.size() > 255)
            return L"the name is too long";
        for (const wchar_t c : name)
            if (c < 32 || std::wstring_view(L"<>:\"/\\|?*").find(c) != std::wstring_view::npos)
                return std::format(L"a name can't contain {}", c < 32 ? std::wstring(L"control characters") : std::format(L"“{}”", c));
        if (name.back() == L'.' || name.back() == L' ')
            return L"a name can't end with a dot or a space";
        // Device names are reserved with any extension ("con.txt" too).
        std::wstring base(name.substr(0, name.find(L'.')));
        while (!base.empty() && base.back() == L' ')
            base.pop_back();
        static constexpr const wchar_t* kReserved[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6",
                                                        L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6",
                                                        L"LPT7", L"LPT8", L"LPT9" };
        for (const wchar_t* reserved : kReserved)
            if (EqualsNoCase(base, reserved))
                return std::format(L"{} is a name Windows keeps for itself", reserved);
        return {};
    }

    // NTFS compares names without case (by its upcase table; towupper is close enough here).
    std::wstring NameKey(std::wstring_view path)
    {
        std::wstring key(path);
        for (auto& c : key)
            c = static_cast<wchar_t>(std::towupper(c));
        return key;
    }

    bool SameItem(const std::wstring& from, const std::wstring& to)
    {
        return NameKey(from) == NameKey(to);
    }

    bool PathFromFileUrl(const std::wstring& url, std::wstring& path)
    {
        wchar_t buffer[2048]{};
        DWORD n = ARRAYSIZE(buffer);
        if (FAILED(PathCreateFromUrlW(url.c_str(), buffer, &n, 0)))
            return false;
        path = buffer;
        return true;
    }
}
