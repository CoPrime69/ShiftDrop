// The Linux side of platform/StdioFile.h. Paths are UTF-8 on disk; the file is opened close-on-exec, so
// it never leaks into child processes such as ffmpeg, and only if it is a regular file (OpenFile.h).
#include "Utf.h"
#include "platform/StdioFile.h"
#include "platform/linux/OpenFile.h"

#include <fcntl.h>
#include <unistd.h>

namespace sd::platform
{
    namespace
    {
        FILE* Open(const std::wstring& path, int flags, const char* mode)
        {
            const int fd = OpenRegularFile(Narrow(path), flags);
            if (fd < 0)
                return nullptr;
            FILE* file = fdopen(fd, mode);
            if (!file)
                close(fd);
            return file;
        }
    }

    FILE* OpenFileToRead(const std::wstring& path)
    {
        return Open(path, O_RDONLY, "rb");
    }

    FILE* OpenFileToWrite(const std::wstring& path)
    {
        return Open(path, O_WRONLY | O_CREAT | O_TRUNC, "wb");   // as fopen's "w"
    }
}
