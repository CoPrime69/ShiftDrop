#pragma once
#include "platform/WinTypes.h"

// errno in Windows' terms, for the Linux bodies of the platform seams. Shared code compares results
// with Win32 error codes (ERROR_ALREADY_EXISTS...), so a failure on Linux is reported with the code
// that means the same thing there.
namespace sd::platform
{
    // The Win32 error code that means what errno `e` means, or 0 when Windows has none. EEXIST is
    // ERROR_ALREADY_EXISTS, as CreateDirectory and MoveFileEx report it.
    unsigned long Win32CodeOfErrno(int e);
    // errno `e` as an HRESULT: HRESULT_FROM_WIN32 of its Win32 code, or, when it has none, an HRESULT of
    // our own that SystemMessage turns back into the system's text for `e`.
    HRESULT HResultOfErrno(int e);
}
