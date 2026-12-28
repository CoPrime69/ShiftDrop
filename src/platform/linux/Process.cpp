// The Linux side of platform/Process.h.
#include "platform/Process.h"

#include <unistd.h>

namespace sd::platform
{
    const std::wstring_view kProgramExtension = L"";

    uint32_t CurrentProcessId()
    {
        return static_cast<uint32_t>(getpid());
    }
}
