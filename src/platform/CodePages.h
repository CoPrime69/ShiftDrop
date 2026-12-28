#pragma once
#include <string>
#include <string_view>

// Text in Windows' 8-bit code pages, which old files and old PDF fonts are written in.
namespace sd::platform
{
    // Bytes of text in the PC's ANSI code page (Windows-1252 in the West). Linux has no ANSI code page;
    // there it is Windows-1252, as text that isn't UTF-8 nearly always comes from Windows.
    std::wstring FromAnsiCodePage(std::string_view bytes);

    // One byte in Windows code page `codePage` (1252 is Windows-1252, 10000 Mac Roman); false when the
    // code page has no character there. Linux knows those two and 437.
    bool CodePageChar(unsigned codePage, char byte, wchar_t& out);
}
