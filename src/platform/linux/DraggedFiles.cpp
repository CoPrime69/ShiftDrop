#include "platform/DraggedFiles.h"

namespace sd::platform
{
    bool OnlyANameYet(const std::wstring&)
    {
        return false;   // a drop gives files that are on disk
    }
}
