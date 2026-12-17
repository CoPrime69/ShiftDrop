#pragma once
#include <string>
#include <vector>

// How files and folders are moved and renamed (FileMove.cpp: the Move and Rename slices). Windows'
// shell does it there (IFileOperation), the Linux side does it itself. Nothing is ever replaced: where
// the name is taken the item gets another, "name (2)", and says which.
namespace sd::platform
{
    struct Moving
    {
        std::wstring from;    // full path, as the app was given it
        std::wstring name;    // RenameItems: its new file name
        // What came of it: where it is now (empty: it did not move), and why it is still where it was.
        std::wstring to = {};
        std::wstring error = {};
    };

    // Moves each item into `folder`, which exists, from other drives too.
    void MoveItems(std::vector<Moving>& items, const std::wstring& folder);
    // Gives each item its new name, in its own folder.
    void RenameItems(std::vector<Moving>& items);

    // The one form of an existing item's path that others are compared with (Windows: no 8.3 short
    // names), and of an existing folder's.
    std::wstring ItemPath(const std::wstring& path);
    std::wstring FolderPath(const std::wstring& path);
    // Are these the same path, to the file system? (NTFS ignores case, and Windows takes either slash.)
    bool SamePath(const std::wstring& a, const std::wstring& b);
}
