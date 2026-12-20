#pragma once
#include "pdf/PageMarks.h"
#include "photo/Annotations.h"
#include "photo/Drawing.h"

#include <map>
#include <string>

namespace sd::photo
{
    // The marks as PDF content over the page they were drawn on (pdf/PageMarks.h): shapes as paths,
    // text as the glyphs that are drawn (MarkText.h), pictures as images. A mark that can't be written that
    // way (a magnifier, text in a font that may not be embedded) is drawn as pixels, sharper than the
    // page picture; `pictures` counts those.
    HRESULT MarksToPdf(const Picture& page, Annotations& marks, const std::map<std::wstring, Picture>& images, pdf::PageOverlay& out, size_t* pictures,
                       std::wstring& error);
}
