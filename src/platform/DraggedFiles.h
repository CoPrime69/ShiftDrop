#pragma once
#include <string>

// Files dragged out of an app rather than a folder (a picture in a browser, an attachment in a mail
// app). On Windows such a drag gives names, and contents only when it is dropped (VirtualDrop.h).
namespace sd::platform
{
    // Is `path` such a file, not saved to disk yet? Until it is, its name is all there is to go by.
    bool OnlyANameYet(const std::wstring& path);
}
