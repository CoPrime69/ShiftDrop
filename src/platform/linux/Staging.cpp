// The Linux side of platform/Staging.h. Each call leaves errno saying why it failed, which
// platform::LastErrorCode reads in Windows' terms (Errno.h).
#include "Utf.h"
#include "platform/Staging.h"
#include "platform/linux/Errno.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sd::platform
{
    HRESULT CreateNewFile(const std::wstring& path)
    {
        // O_EXCL: only ever creates a new file, even in a race with another program.
        const int fd = open(Narrow(path).c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0)
            // A taken name reads as Windows' CREATE_NEW reports it, the code CreateStagingFile retries on.
            return errno == EEXIST ? HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) : HResultOfErrno(errno);
        close(fd);   // a writer opens it again by its path
        return S_OK;
    }

    bool CreateNewFolder(const std::wstring& path)
    {
        return mkdir(Narrow(path).c_str(), 0777) == 0;   // the umask decides, as for any new folder
    }

    bool RenameWithoutReplacing(const std::wstring& from, const std::wstring& to)
    {
        const auto source = Narrow(from), target = Narrow(to);
        if (renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) == 0)
            return true;
        if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
            return false;   // the name is taken (EEXIST), or another real failure: errno says which
        // This filesystem can't rename without replacing (NFS, some FUSE ones).
        struct stat st{};
        if (lstat(source.c_str(), &st) != 0)
            return false;
        if (S_ISDIR(st.st_mode))
        {
            // A folder: take the name with a new empty folder (mkdir fails when the name is taken), then
            // rename over it. rename only replaces a folder that is still empty, so if anything was put
            // in it meanwhile, that fails (ENOTEMPTY) and nothing is lost.
            if (mkdir(target.c_str(), 0700) != 0)
                return false;
            if (rename(source.c_str(), target.c_str()) != 0)
            {
                const int why = errno;
                rmdir(target.c_str());
                errno = why;
                return false;
            }
            return true;
        }
        // A file: a hard link also fails when the name is taken; then the old name goes. Without hard
        // links either (FAT, exFAT), give up rather than rename in a way that could replace a file.
        if (link(source.c_str(), target.c_str()) != 0)
        {
            if (errno == EPERM || errno == EOPNOTSUPP || errno == EMLINK)
                errno = ENOTSUP;
            return false;
        }
        if (unlink(source.c_str()) != 0)
        {
            const int why = errno;
            unlink(target.c_str());   // keep the output under one name only: the staging one
            errno = why;
            return false;
        }
        return true;
    }

    bool RemoveFile(const std::wstring& path)
    {
        return unlink(Narrow(path).c_str()) == 0;
    }

    void RemoveFolderIfEmpty(const std::wstring& path)
    {
        rmdir(Narrow(path).c_str());   // fails, and leaves it, when anything is inside
    }
}
