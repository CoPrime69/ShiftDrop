#pragma once
#include "inspect/Metadata.h"

#include <string>
#include <string_view>
#include <vector>

// What the inspector window shows and copies, the same on every system: Windows' InspectorWindow.cpp
// and Linux's GTK window (platform/linux/app/InspectorWindow.cpp) both take their words from here.
namespace sd::inspect
{
    inline constexpr wchar_t kSearchHint[] = L"Search fields and values (Ctrl+F)";
    inline constexpr wchar_t kSearchName[] = L"Search fields and values";
    inline constexpr wchar_t kReadOnlyNote[] = L"Read-only. To remove fields, use File actions › Remove metadata.";
    inline constexpr wchar_t kReading[] = L"Reading…";
    inline constexpr wchar_t kCopyValue[] = L"Copy value";
    inline constexpr wchar_t kCopyField[] = L"Copy field and value";
    inline constexpr wchar_t kCopyAll[] = L"Copy all shown fields";

    // "Inspect: photo.jpg", or "Inspect: 3 files".
    std::wstring WindowTitle(const std::vector<std::wstring>& paths);
    // A value on one line, its line breaks shown as " ↵ ".
    std::wstring OneLine(const std::wstring& value);
    // Under the list: "12 fields", or "3 of 12 fields match", and how to copy.
    std::wstring ListStatus(size_t shown, size_t total, bool searching);

    enum class CopyKind
    {
        Value,           // one value as it is; several, a line each
        FieldAndValue,   // "Name: value" lines
        All,             // every row shown, under its group's name
    };
    // The text a copy puts on the clipboard, its lines ended with `newline`.
    std::wstring CopyText(const std::vector<const Field*>& rows, CopyKind kind, std::wstring_view newline);
    // What the window says after a copy: "Copied Camera model", "Copied 3 fields".
    std::wstring CopiedText(const std::vector<const Field*>& rows);
}
