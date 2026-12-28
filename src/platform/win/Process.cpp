// The Win32 side of platform/Process.h.
#include "platform/Process.h"

#include <windows.h>
#include <objbase.h>

#include <format>

namespace sd::platform
{
    const std::wstring_view kProgramExtension = L".exe";

    uint32_t CurrentProcessId()
    {
        return GetCurrentProcessId();
    }

    std::string NewGuidText()
    {
        GUID g{};
        CoCreateGuid(&g);
        return std::format("{:08x}-{:04x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}", g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1],
                           g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    }
}
