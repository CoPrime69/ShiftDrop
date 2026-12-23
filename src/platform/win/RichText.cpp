// The Win32 side of platform/RichText.h.
#include "platform/RichText.h"

namespace sd::platform
{
    bool CanReadRichText(std::wstring*)
    {
        return true;   // RichEdit comes with Windows
    }
}
