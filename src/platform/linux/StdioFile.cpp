// The Linux side of platform/StdioFile.h. Paths are UTF-8 on disk; "e" (O_CLOEXEC) keeps the file
// from leaking into child processes such as ffmpeg.
#include "Utf.h"
#include "platform/StdioFile.h"

namespace sd::platform
{
    FILE* OpenFileToRead(const std::wstring& path)
    {
        return std::fopen(Narrow(path).c_str(), "rbe");
    }

    FILE* OpenFileToWrite(const std::wstring& path)
    {
        return std::fopen(Narrow(path).c_str(), "wbe");
    }
}
