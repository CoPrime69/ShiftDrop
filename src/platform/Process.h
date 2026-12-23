#pragma once
#include <cstdint>
#include <string_view>

namespace sd::platform
{
    // This process's id, for names that must not clash with another running copy's.
    uint32_t CurrentProcessId();
    // ".exe" on Windows, nothing on Linux: what the names of our own programs end in.
    extern const std::wstring_view kProgramExtension;
}
