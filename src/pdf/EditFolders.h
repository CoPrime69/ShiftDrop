#pragma once
#include <string>

// The folders where the page view keeps the pages it edits (as pictures), under %TEMP%.
namespace sd::pdf
{
    // A new, empty folder for one page view's edited pages, or empty when %TEMP% can't be written.
    std::wstring NewEditFolder();
    void RemoveEditFolder(const std::wstring& folder);
    // Removes folders more than a day old (left behind when the app stopped with a page view open).
    void RemoveOldEditFolders();

    // The files of one edit in `folder`, without the extension: the render the editor opens ("page
    // <serial>-<n>") or the result (`result`: "edit <serial>-<n>", a .png beside the .pdf).
    std::wstring EditFileStem(const std::wstring& folder, bool result, unsigned serial, size_t n);
    // The first serial after `after` that no file in `folder` uses yet. A page view opened again on
    // the same folder (Back, then More... again) counts afresh, and must not write over the edited
    // pages its plan still points at (or show an earlier edit's picture for a new one).
    unsigned FreeEditSerial(const std::wstring& folder, unsigned after);
}
