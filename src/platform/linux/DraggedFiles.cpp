#include "platform/DraggedFiles.h"

namespace sd::platform
{
    // A drop here gives files that are on disk, so there is never a VirtualDrop.
    bool OnlyANameYet(const std::wstring&)
    {
        return false;
    }

    std::wstring OutputFolderOf(const VirtualDrop&)
    {
        return {};
    }

    std::vector<std::wstring> KeepDraggedFiles(const std::vector<std::wstring>&, const std::wstring&, std::wstring& error)
    {
        error = L"not on Linux";
        return {};
    }
}
