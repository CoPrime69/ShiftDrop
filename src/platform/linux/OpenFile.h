#pragma once
#include <string>

// Opening files on Linux for the platform bodies, so that only a regular file is ever read or written
// by its path. Windows has nothing else at a file name in practice; Linux also has folders (which
// open() takes for reading), named pipes (which block open() until another program opens the other
// end) and devices. So the file is opened without waiting, looked at, and refused unless it is a
// regular file, before anything is read or written.
namespace sd::platform
{
    // open(2) with `flags` (O_CLOEXEC is always added) for a regular file only. Returns the descriptor,
    // in blocking mode, or -1 with errno set: EISDIR for a folder, as Windows refuses to open one, and
    // EINVAL for anything else that isn't a regular file.
    int OpenRegularFile(const std::string& path, int flags, unsigned mode = 0666);
}
