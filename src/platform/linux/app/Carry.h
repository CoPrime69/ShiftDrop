#pragma once
#include <gdk/gdk.h>

#include <string>
#include <vector>

// Handing finished files on to another app, the Linux side of shelf/Carry.h.
namespace sd::linuxapp
{
    // `files` for a drag or the clipboard: as a file list, which apps take, and as file managers copy
    // them (a new reference).
    GdkContentProvider* FilesToCarry(const std::vector<std::wstring>& files);
    // The files of a drop's GdkFileList that have a path here.
    std::vector<std::wstring> FilesIn(const GValue* dropped);
    // Puts them on the clipboard.
    bool CopyFiles(GdkDisplay* display, const std::vector<std::wstring>& files);
}
