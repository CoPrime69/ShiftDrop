#pragma once
#include "archive/ArchiveFormats.h"
#include "archive/Entries.h"
#include "platform/Files.h"

#include <functional>

namespace sd::archive
{
    struct ReadOptions
    {
        Kind kind = Kind::None;   // from the file name; the content decides the actual format
        Limits limits;
        uint64_t inputSize = 0;   // for progress and the zip-bomb ratio
    };

    // Reads every entry of the archive open as `input` (read access is enough; seeking is used when
    // the handle allows it, as ZIP's central directory and 7z's header need) and hands them to `sink`.
    // This is the code that parses untrusted bytes, so it normally runs in the sandboxed worker
    // (ArchiveSource.h). `tick` gets the archive bytes consumed so far and returns false to stop.
    //
    // An encrypted entry asks `password` (once per archive when every entry has the same one, again
    // after a wrong one) and stops with Status::Password when it says no. Without `password`, or for
    // an encryption libarchive can't undo here (7z, RAR, AES without a crypto library), encrypted
    // archives stop with Status::Password before that entry's data is read.
    Result ReadArchive(platform::File& input, const ReadOptions& options, IEntrySink& sink, const std::function<bool(uint64_t consumed)>& tick,
                       const PasswordFn& password = {});

    // Has libarchive and what it decrypts with load what they load on first use, for a worker that can open
    // nothing once it has sealed itself (Linux).
    void PrepareToRead();
}
