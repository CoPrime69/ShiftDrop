#pragma once
#include "canvas/EditorView.h"
#include "pdf/PagePlan.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// The page view, on every platform: every page of one or more PDFs as a thumbnail grid, rendered
// (PageRenderer.h) on a worker with the pages on screen first. Drag to reorder (across files too),
// rotate, duplicate, leave out, undo. Organize PDF Pages opens it for one PDF. Merge PDFs (More...)
// and Edit PDF open it with every file, a large preview of the selected page and per-page Edit
// (PageEdits.h); their Add files... brings more PDFs in, their pages after the others. Its window is
// the platform's (PageWindows.cpp on Windows).
namespace sd::pdf
{
    enum class PageViewKind
    {
        Organize,   // one PDF; Save writes "name (organized).pdf"
        Merge,      // Merge PDFs > More...: "Merge and export"
        Edit,       // Edit PDF: "Save" for one PDF, "Merge and export" for several
    };

    // What Save (Merge and export) and Back hand on.
    struct PageViewResult
    {
        PagePlan plan;                     // file indices into `files`
        std::wstring editFolder;
        std::vector<std::wstring> files;   // the request's files, then those added with Add files...
        std::vector<uint32_t> order;       // the files shown, in list order: the request's, then the added ones
    };

    struct PageViewRequest
    {
        PageViewKind kind = PageViewKind::Organize;
        std::vector<std::wstring> files;   // the plan's file indices point here
        // What each file is called in the window: the document a laid-out PDF was made from (Edit on a
        // Word file). Missing or empty: the file's own name.
        std::vector<std::wstring> names;
        std::vector<uint32_t> order;       // the files shown, in list order; empty: all of them
        PagePlan plan;                     // empty: every page of the files shown
        bool changed = false;              // the plan already holds the user's changes (Cancel asks)
        std::wstring editFolder;           // where edited pages are kept (PageEdits.h); made when needed
        std::wstring notice;               // a line shown over the pages until the next change
        // Save / Merge and export.
        std::function<void(PageViewResult result)> save;
        // Back to Merge's file list, keeping the page edits; empty: no Back button.
        std::function<void(PageViewResult result)> back;
        // Closed without saving or going back (the edited pages are already removed).
        std::function<void()> cancelled;
    };

    // One line of a menu, or one between two groups of them when it has no text.
    struct MenuItem
    {
        int id = 0;
        std::wstring text;             // its key after a tab
        bool enabled = true;
        std::vector<MenuItem> items;   // a menu of its own
    };

    // What a window does for the page view or Merge's list in it, besides what every window does.
    class PageHost : public canvas::ViewHost
    {
    public:
        // Shows a menu at `at` and waits: the id of what was chosen, or 0.
        virtual int Menu(const std::vector<MenuItem>& items, D2D1_POINT_2F at) = 0;
        virtual bool PickPdfs(std::vector<std::wstring>& files) = 0;
        // "Close without saving?" for a window (called `title`) whose page changes would be lost; true to close.
        virtual bool ConfirmDiscard(const std::wstring& title) = 0;
        virtual void Beep() = 0;                         // what was asked for can't be done now
        virtual D2D1_SIZE_F DragDistance() const = 0;    // how far the mouse goes before a press is a drag
        virtual void Enable(bool on) = 0;                // off: it takes no input; on again, it is in front
        virtual void Show(bool inFront) = 0;
        virtual void Hide() = 0;
        virtual bool OpenPages(PageViewRequest request) = 0;   // in a window of their own; false: it could not be made
    };

    std::unique_ptr<canvas::HostedView> MakePageView(PageViewRequest request, PageHost& host);

    // The name a page view shows for file `file` of `request`.
    std::wstring ShownName(const PageViewRequest& request, uint32_t file);

    // The colour and letter (A, B, ... AA) each file's pages carry in the page view and its row in
    // Merge's list, by the file's index in the drop.
    D2D1_COLOR_F FileTagColor(uint32_t file);
    std::wstring FileTagLetter(uint32_t file);
}
