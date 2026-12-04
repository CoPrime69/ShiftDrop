// The Linux side of accent::WindowsRgb (Accent.h): the desktop's accent colour. Until the Linux app
// reads it from the desktop (the Settings portal's accent-color, PR 2d of #96), this is GNOME's default
// blue, as Windows' default blue is the fallback there.
#include "Accent.h"

namespace sd::accent
{
    uint32_t WindowsRgb()
    {
        return 0x3584E4;
    }
}
