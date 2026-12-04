// The Linux side of platform/Clock.h.
#include "platform/Clock.h"

#include <chrono>
#include <ctime>

namespace sd::platform
{
    uint64_t MonotonicMilliseconds()
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    LocalDateTime LocalTimeNow()
    {
        const std::time_t now = std::time(nullptr);
        std::tm t{};
        localtime_r(&now, &t);
        return { static_cast<uint16_t>(t.tm_year + 1900), static_cast<uint16_t>(t.tm_mon + 1), static_cast<uint16_t>(t.tm_mday),
                 static_cast<uint16_t>(t.tm_hour), static_cast<uint16_t>(t.tm_min), static_cast<uint16_t>(t.tm_sec) };
    }
}
