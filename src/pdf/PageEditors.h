#pragma once
#include "pdf/MergeView.h"
#include "pdf/PageView.h"

// The PDF editors as the engine opens them (PdfEditors.h).
namespace sd::pdf
{
    // The platform's windows with the views in them (PageWindows.cpp on Windows); false, and nothing called,
    // when one could not be made.
    bool OpenPageView(PageViewRequest request);
    bool OpenMergeList(MergeRequest request);

    // Puts them into pdf::Editors(), as the app does when it starts.
    void InstallEditors();
}
