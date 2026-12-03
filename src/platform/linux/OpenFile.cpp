#include "platform/linux/OpenFile.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sd::platform
{
    int OpenRegularFile(const std::string& path, int flags, unsigned mode)
    {
        // O_NONBLOCK: a named pipe opens at once instead of waiting for a writer; O_NOCTTY: a terminal
        // never becomes ours. Neither changes how a regular file opens.
        int fd;
        do
            fd = open(path.c_str(), flags | O_CLOEXEC | O_NONBLOCK | O_NOCTTY, static_cast<mode_t>(mode));
        while (fd < 0 && errno == EINTR);
        if (fd < 0)
            return -1;
        struct stat st{};
        int why = 0;
        if (fstat(fd, &st) != 0)
            why = errno;
        else if (S_ISDIR(st.st_mode))
            why = EISDIR;
        else if (!S_ISREG(st.st_mode))
            why = EINVAL;
        else if (const int fl = fcntl(fd, F_GETFL); fl < 0 || fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) != 0)
            why = errno;
        if (why)
        {
            close(fd);
            errno = why;
            return -1;
        }
        return fd;
    }
}
