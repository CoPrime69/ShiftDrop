#pragma once
#include <string>
#include <vector>

// Files dragged out of an app rather than a folder (a picture in a browser, an attachment in a mail
// app). On Windows such a drag gives names, and contents only when it is dropped (VirtualDrop.h).
namespace sd
{
    class VirtualDrop;
}

namespace sd::platform
{
    // Is `path` such a file, not saved to disk yet? Until it is, its name is all there is to go by.
    bool OnlyANameYet(const std::wstring& path);
    // Where the outputs of a saved drag go.
    std::wstring OutputFolderOf(const VirtualDrop& dragged);
    // Copies of saved ones kept in `folder`, under a free name each; `error` says why the first that
    // could not be kept was not (VirtualDrop.h's KeepVirtualFiles).
    std::vector<std::wstring> KeepDraggedFiles(const std::vector<std::wstring>& files, const std::wstring& folder, std::wstring& error);
}
