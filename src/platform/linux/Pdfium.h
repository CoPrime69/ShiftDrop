#pragma once

// Linux's PDF page renderer in pdf/PageRenderer.h's hooks, where Windows puts Windows.Data.Pdf
// (WinPdfRenderer.cpp). It will be PDFium; until the build has it, the slices that need pages as pictures are
// dimmed with the reason.
namespace sd::pdf
{
    // Called once at startup by the app (and the tests); false when this build has no PDFium.
    bool InstallPdfium();
}
