#pragma once
#include <string>

// The app's own state files (the shelf's list), which are written whole each time. What ShiftDrop makes
// for the user never replaces anything: that is Staging.h.
namespace sd::platform
{
    // Puts `temp`, which the app just wrote next to `path`, in its place, and has it on the disk before it
    // returns, so a crash leaves the old file or the new one. When it returns false, platform::LastErrorCode
    // (platform/Errors.h) says why, and `temp` is still there.
    bool ReplaceOwnFile(const std::wstring& temp, const std::wstring& path);
}
