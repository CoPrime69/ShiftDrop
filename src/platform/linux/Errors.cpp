// The Linux side of ErrorText.h and platform/Errors.h, and errno in Windows' terms (Errno.h).
#include "ErrorText.h"
#include "Utf.h"
#include "platform/Errors.h"
#include "platform/linux/Errno.h"

#include <cerrno>
#include <system_error>

namespace sd
{
    namespace
    {
        // errno and the Win32 code that means the same, both ways. The first row for a Win32 code is
        // the errno its text comes from.
        struct Pair
        {
            int errnoValue;
            unsigned long win32;
        };
        constexpr Pair kPairs[] = {
            { ENOENT, 2 },         // ERROR_FILE_NOT_FOUND
            { ENOTDIR, 3 },        // ERROR_PATH_NOT_FOUND
            { ENOTDIR, 267 },      // ERROR_DIRECTORY: only its text, "Not a directory"
            { EMFILE, 4 },         // ERROR_TOO_MANY_OPEN_FILES
            { ENFILE, 4 },
            { EACCES, 5 },         // ERROR_ACCESS_DENIED
            { EPERM, 5 },
            { EISDIR, 5 },         // as CreateFile on a folder
            { ENOMEM, 8 },         // ERROR_NOT_ENOUGH_MEMORY
            { EXDEV, 17 },         // ERROR_NOT_SAME_DEVICE
            { EROFS, 19 },         // ERROR_WRITE_PROTECT
            { EBUSY, 32 },         // ERROR_SHARING_VIOLATION
            { ETXTBSY, 32 },
            { ENOTSUP, 50 },       // ERROR_NOT_SUPPORTED
            { EINVAL, 87 },        // ERROR_INVALID_PARAMETER
            { ENOSPC, 112 },       // ERROR_DISK_FULL
            { ENOTEMPTY, 145 },    // ERROR_DIR_NOT_EMPTY
            { EEXIST, 183 },       // ERROR_ALREADY_EXISTS
            { EEXIST, 80 },        // ERROR_FILE_EXISTS: only its text, "File exists"
            { ENAMETOOLONG, 206 }, // ERROR_FILENAME_EXCED_RANGE
            { EFBIG, 223 },        // ERROR_FILE_TOO_LARGE
            { EIO, 1117 },         // ERROR_IO_DEVICE
            { ECANCELED, 1223 },   // ERROR_CANCELLED
            { ELOOP, 1921 },       // ERROR_CANT_RESOLVE_FILENAME
        };

        // HRESULTs for errno values Windows has no code for: customer bit set, facility 0xEE.
        constexpr unsigned kErrnoBase = 0xA0EE0000u;

        int ErrnoOf(HRESULT hr)
        {
            const auto u = static_cast<unsigned>(hr);
            if ((u & 0xFFFF0000u) == kErrnoBase)
                return static_cast<int>(u & 0xFFFFu);
            if ((u & 0xFFFF0000u) == 0x80070000u)   // FACILITY_WIN32
                for (const auto& p : kPairs)
                    if (p.win32 == (u & 0xFFFFu))
                        return p.errnoValue;
            return 0;
        }
    }

    std::wstring SystemMessage(HRESULT hr)
    {
        const int e = ErrnoOf(hr);
        return e ? TrimMessage(Widen(std::generic_category().message(e))) : std::wstring();
    }

    namespace platform
    {
        unsigned long Win32CodeOfErrno(int e)
        {
            for (const auto& p : kPairs)
                if (p.errnoValue == e)
                    return p.win32;
            return 0;
        }

        HRESULT HResultOfErrno(int e)
        {
            if (e == 0)
                return S_OK;
            if (const auto code = Win32CodeOfErrno(e))
                return HRESULT_FROM_WIN32(code);
            return static_cast<HRESULT>(kErrnoBase | (static_cast<unsigned>(e) & 0xFFFFu));
        }

        bool IsCancelledCode(HRESULT hr)
        {
            return hr == HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        HRESULT LastErrorCode()
        {
            return HResultOfErrno(errno);
        }
    }
}
