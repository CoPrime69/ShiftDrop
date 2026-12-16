#pragma once
#include <string>
#include <string_view>

// What the system's file names may be, and when two are the same.
namespace sd::platform
{
    // Why `name` can't be a file's name, or empty when it can.
    std::wstring NameProblem(std::wstring_view name);
    // Two paths in one folder with the same key are the same name to the file system.
    std::wstring NameKey(std::wstring_view path);
    // Renaming `from` to `to` would find `from` itself there: the same name, or only another case of it
    // where the drive ignores case.
    bool SameItem(const std::wstring& from, const std::wstring& to);
}
