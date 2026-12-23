// The Linux side of platform/Clock.h.
#include "platform/Clock.h"
#include "Utf.h"

#include <chrono>
#include <ctime>
#include <locale.h>

namespace sd::platform
{
    uint64_t MonotonicMilliseconds()
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    LocalDateTime LocalTimeNow()
    {
        std::timespec now{};
        std::timespec_get(&now, TIME_UTC);
        std::tm t{};
        localtime_r(&now.tv_sec, &t);
        return { static_cast<uint16_t>(t.tm_year + 1900), static_cast<uint16_t>(t.tm_mon + 1), static_cast<uint16_t>(t.tm_mday),
                 static_cast<uint16_t>(t.tm_hour), static_cast<uint16_t>(t.tm_min), static_cast<uint16_t>(t.tm_sec),
                 static_cast<uint16_t>(now.tv_nsec / 1'000'000) };
    }

    std::wstring ShortDateToday()
    {
        const std::time_t now = std::time(nullptr);
        std::tm t{};
        localtime_r(&now, &t);
        // As the user's language writes it (LC_TIME), which the program may not have taken on itself.
        const locale_t users = newlocale(LC_TIME_MASK | LC_CTYPE_MASK, "", static_cast<locale_t>(nullptr));
        char text[80] = "";
        const size_t length = users ? strftime_l(text, sizeof(text), "%x", &t, users) : strftime(text, sizeof(text), "%F", &t);
        if (users)
            freelocale(users);
        return Widen(std::string_view(text, length));
    }

    LocalDateTime UtcTimeNow()
    {
        const std::time_t now = std::time(nullptr);
        std::tm t{};
        gmtime_r(&now, &t);
        return { static_cast<uint16_t>(t.tm_year + 1900), static_cast<uint16_t>(t.tm_mon + 1), static_cast<uint16_t>(t.tm_mday),
                 static_cast<uint16_t>(t.tm_hour), static_cast<uint16_t>(t.tm_min), static_cast<uint16_t>(t.tm_sec) };
    }
}
