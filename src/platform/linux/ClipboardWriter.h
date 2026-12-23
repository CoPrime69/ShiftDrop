#pragma once
#include <functional>
#include <string>

namespace sd::linuxapp
{
    // Puts text (UTF-8) on the clipboard; called on any thread but the app's own, and back when it is there.
    using ClipboardWriter = std::function<bool(const std::string& text)>;
    void InstallClipboard(ClipboardWriter writer);
}
