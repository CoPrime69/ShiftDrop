// The Win32 side of platform/Clock.h.
#include "platform/Clock.h"

#include <windows.h>

#include <format>
#include <iterator>

namespace sd::platform
{
    uint64_t MonotonicMilliseconds()
    {
        return GetTickCount64();
    }

    LocalDateTime LocalTimeNow()
    {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        return { t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds };
    }

    std::wstring ShortDateToday()
    {
        wchar_t text[80] = L"";
        if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, text, static_cast<int>(std::size(text)), nullptr))
        {
            SYSTEMTIME t{};
            GetLocalTime(&t);
            return std::format(L"{:04}-{:02}-{:02}", t.wYear, t.wMonth, t.wDay);
        }
        return text;
    }

    LocalDateTime UtcTimeNow()
    {
        SYSTEMTIME t{};
        GetSystemTime(&t);
        return { t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond };
    }
}
