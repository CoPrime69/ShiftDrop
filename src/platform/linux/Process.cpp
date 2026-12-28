// The Linux side of platform/Process.h.
#include "platform/Process.h"

#include <sys/random.h>
#include <unistd.h>

#include <array>
#include <format>
#include <random>

namespace sd::platform
{
    const std::wstring_view kProgramExtension = L"";

    uint32_t CurrentProcessId()
    {
        return static_cast<uint32_t>(getpid());
    }

    std::string NewGuidText()
    {
        // A version 4 UUID (random), as CoCreateGuid makes.
        std::array<uint8_t, 16> b{};
        if (getrandom(b.data(), b.size(), 0) != static_cast<ssize_t>(b.size()))
        {
            std::random_device device;
            for (auto& byte : b)
                byte = static_cast<uint8_t>(device());
        }
        b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
        b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
        return std::format("{:02x}{:02x}{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}", b[0], b[1], b[2], b[3], b[4],
                           b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    }
}
