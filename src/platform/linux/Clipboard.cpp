// The Linux side of Clipboard.h, for shared code on a worker thread (Copy text). The clipboard belongs to the
// app's windows, on its own thread, so the app gives the way to it.
#include "platform/linux/ClipboardWriter.h"
#include "Clipboard.h"
#include "Utf.h"

#include <algorithm>
#include <mutex>

namespace sd
{
    namespace
    {
        std::mutex g_lock;
        linuxapp::ClipboardWriter g_writer;
    }

    void linuxapp::InstallClipboard(ClipboardWriter writer)
    {
        std::lock_guard guard(g_lock);
        g_writer = std::move(writer);
    }

    bool clipboard::SetText(HWND, const std::wstring& text, std::wstring* error)
    {
        linuxapp::ClipboardWriter writer;
        {
            std::lock_guard guard(g_lock);
            writer = g_writer;
        }
        auto lines = Narrow(text);
        std::erase(lines, '\r');   // Windows' line ends
        if (writer && writer(lines))
            return true;
        if (error)
            *error = L"could not open the clipboard";
        return false;
    }
}
