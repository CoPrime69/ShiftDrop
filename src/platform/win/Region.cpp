// The Win32 side of platform/Region.h.
#include "platform/Region.h"

#include <windows.h>

namespace sd::platform
{
    std::wstring UserLanguageTag()
    {
        wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
        if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0)
            return name;
        return {};
    }

    bool UsesLetterPaper()
    {
        DWORD size = 0;
        // LOCALE_RETURN_NUMBER writes a DWORD: 1 = Letter, 5 = Legal, 8 = A3, 9 = A4.
        return GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IPAPERSIZE | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&size),
                               sizeof(size) / sizeof(wchar_t)) &&
               (size == 1 || size == 5);
    }
}
