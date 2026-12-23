// The Win32 side of platform/OwnFiles.h.
#include "platform/OwnFiles.h"

#include <windows.h>

namespace sd::platform
{
    bool ReplaceOwnFile(const std::wstring& temp, const std::wstring& path)
    {
        return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    }
}
