// The Linux stand-in for formats/Formats.cpp's HookCanEncode (Action.h). The image format hooks
// (ImageHooks.h, src/formats) are built on WIC and not part of the Linux build yet, so no hook writes
// any format here. The Linux image pipeline (PR 2a of #96) replaces this.
#include "Action.h"

namespace sd
{
    bool HookCanEncode(std::string_view formatId)
    {
        (void)formatId;
        return false;
    }
}
