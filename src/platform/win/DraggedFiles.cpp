#include "platform/DraggedFiles.h"
#include "VirtualDrop.h"

namespace sd::platform
{
    bool OnlyANameYet(const std::wstring& path)
    {
        const auto dragged = VirtualDrop::Find(path);
        return dragged && !dragged->Saved();
    }

    std::wstring OutputFolderOf(const VirtualDrop& dragged)
    {
        return dragged.OutputFolder();
    }

    std::vector<std::wstring> KeepDraggedFiles(const std::vector<std::wstring>& files, const std::wstring& folder, std::wstring& error)
    {
        return KeepVirtualFiles(files, folder, error);
    }
}
