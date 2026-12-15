#pragma once
#include "platform/WinTypes.h"

#include <string>

namespace sd::platform
{
    // Moves the file, link or folder `from` to the full path `to`, without ever replacing what is there:
    // a taken name fails as EEXIST does (Errno.h), with nothing done. On one filesystem it is a rename. To
    // another it is copied to a staging name of ours beside `to`, written out to the disk and renamed into
    // place, and only then do the originals go: those that are still as they were copied. If anything fails
    // before that, the staging copy goes and the original stays. `bothExist`: it failed after that, so `to`
    // is there in full, and some or all of the original as well.
    HRESULT MoveWithoutReplacing(const std::wstring& from, const std::wstring& to, bool* bothExist = nullptr);
}
