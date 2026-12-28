#pragma once
#include <string>

// RTF documents are read through Windows' RichEdit control (docs/Rtf.cpp).
namespace sd::platform
{
    // Whether this system reads RTF; why not in `why`.
    bool CanReadRichText(std::wstring* why);
}
