// platform/linux/Pdfium.h while the build has no PDFium: pages can't be
// drawn, and the slices that need them say so.
#include "platform/linux/Pdfium.h"
#include "pdf/PageRenderer.h"

namespace sd::pdf
{
    bool InstallPdfium()
    {
        Renderer().name = L"PDFium, which draws PDF pages,";
        return false;
    }
}
