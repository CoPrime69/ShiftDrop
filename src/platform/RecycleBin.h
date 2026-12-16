#pragma once
#include "platform/WinTypes.h"

#include <string>
#include <vector>

// What Undo (Undo.cpp) does to files: sends outputs to the Recycle Bin (the Trash on Linux), never
// deleting anything for good, and puts moved or renamed items back where they were. Each call stops at
// the first item that fails; the items before it stay done (as Windows' shell leaves them).
namespace sd::platform
{
    // What the bin is called where this runs: "Recycle Bin" on Windows, "Trash" on Linux.
    const wchar_t* RecycleBinName();

    // Sends each of `paths` (files or folders) to the Recycle Bin. `owner` is the window any shell
    // dialog belongs to.
    HRESULT RecycleItems(const std::vector<std::wstring>& paths, HWND owner);

    struct PutBack
    {
        std::wstring from;   // where the item is now
        std::wstring to;     // the full path it goes back to
    };
    // Moves each item back to `to` (or, with `rename`, renames it in its own folder to `to`'s name),
    // making `to`'s folder again if it is gone. Never replaces anything already at `to` (Windows'
    // shell asks the user instead). `alsoThere`: the items that are back, but could not be taken away
    // from where they were as well, or not all of them (from another drive, on Linux).
    HRESULT PutItemsBack(const std::vector<PutBack>& items, bool rename, HWND owner, std::vector<std::wstring>& alsoThere);
}
