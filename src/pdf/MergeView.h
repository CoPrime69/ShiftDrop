#pragma once
#include "pdf/PageView.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Merge PDFs' list of files, on every platform, and what Edit PDF with several files goes back to. Its
// window is the platform's (PageWindows.cpp on Windows).
namespace sd::pdf
{
    struct MergeRequest
    {
        std::vector<std::wstring> files;
        std::vector<std::wstring> names;   // what each is called (EditorHooks::merge)
        bool edit = false;                 // Edit PDF: starts with the pages, so its window is not shown at first
        std::function<void(std::vector<std::wstring>, PagePlan)> done;
    };
    std::unique_ptr<canvas::HostedView> MakeMergeView(MergeRequest request, PageHost& host);
}
