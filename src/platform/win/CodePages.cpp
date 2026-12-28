// The Win32 side of platform/CodePages.h.
#include "platform/CodePages.h"

#include <windows.h>

namespace sd::platform
{
    std::wstring FromAnsiCodePage(std::string_view b)
    {
        const int n = MultiByteToWideChar(CP_ACP, 0, b.data(), static_cast<int>(b.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_ACP, 0, b.data(), static_cast<int>(b.size()), w.data(), n);
        return w;
    }

    bool CodePageChar(unsigned codePage, char byte, wchar_t& out)
    {
        wchar_t w = 0;
        if (MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, &byte, 1, &w, 1) != 1)
            return false;
        out = w;
        return true;
    }
}
