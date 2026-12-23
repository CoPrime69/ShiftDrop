#pragma once
#include <initializer_list>
#include <string>

// Old Office files (Excel 97-2003's .xls) are compound files: a small file system of streams inside
// one file, which Windows reads with COM's structured storage and Linux with libgsf.
namespace sd::platform
{
    enum class CompoundRead
    {
        Ok,
        OutOfMemory,
        Unreadable,    // a compound file that can't be read, or no way to read one on this system
        NotCompound,   // not a compound file at all
        NoStream,      // none of the streams asked for
        TooLarge,      // a stream over 2 GB
    };

    // The first of `names` (stream names at the top level) that the compound file `file` holds, whole.
    CompoundRead ReadCompoundStream(const std::string& file, std::initializer_list<const wchar_t*> names, std::string& out);

    // Whether this system reads compound files at all; why not in `why`.
    bool CanReadCompoundFiles(std::wstring* why);
}
