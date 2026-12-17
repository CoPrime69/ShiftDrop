// The Linux side of platform/OwnFiles.h.
#include "Utf.h"
#include "platform/OwnFiles.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

namespace sd::platform
{
    bool ReplaceOwnFile(const std::wstring& temp, const std::wstring& path)
    {
        const auto from = Narrow(temp);
        const int fd = open(from.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return false;
        const bool ok = fsync(fd) == 0;   // its contents, before the name points at them
        const int error = errno;
        close(fd);
        if (!ok)
        {
            errno = error;
            return false;
        }
        return std::rename(from.c_str(), Narrow(path).c_str()) == 0;
    }
}
