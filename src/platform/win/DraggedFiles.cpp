#include "platform/DraggedFiles.h"
#include "VirtualDrop.h"

namespace sd::platform
{
    bool OnlyANameYet(const std::wstring& path)
    {
        const auto dragged = VirtualDrop::Find(path);
        return dragged && !dragged->Saved();
    }
}
