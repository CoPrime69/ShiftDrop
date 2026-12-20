#pragma once
#include "photo/MarkText.h"

#include <dwrite.h>

// The DirectWrite under photo/MarkText.h, for what is Windows' own (photo/Compose.cpp writes the glyphs
// it lays out into PDFs).
namespace sd::photo
{
    IDWriteFactory* WriteFactory();
    // A text LayOutText made.
    IDWriteTextLayout* LayoutOf(const LaidOutText& text);
}
