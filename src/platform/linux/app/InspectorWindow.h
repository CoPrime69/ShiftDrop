#pragma once
#include "Ffmpeg.h"

#include <memory>
#include <string>
#include <vector>

// The "Inspect" slice's window in GTK: the same window as Windows' (inspect/InspectorWindow.cpp), with
// the same parts, order and words (inspect/InspectorView.h). A tab per file when there are several,
// the search, the note that it is read-only, every field under its group, and Ctrl+C or the menu to
// copy. The files are read on a worker thread; each window lives until it is closed.
namespace sd::linuxapp
{
    // inspect::OpenWindow, which the app installs with inspect::SetWindowOpener.
    void OpenInspector(const std::vector<std::wstring>& files, std::shared_ptr<const FfmpegEngine> ffmpeg);
}
