// The Win32 side of platform/Process.h.
#include "platform/Process.h"

#include <windows.h>

namespace sd::platform
{
    const std::wstring_view kProgramExtension = L".exe";

    uint32_t CurrentProcessId()
    {
        return GetCurrentProcessId();
    }
}
