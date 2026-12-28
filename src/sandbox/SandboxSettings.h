#pragma once
#include <cstdint>
#include <string>

// What every platform's sandbox (Sandbox.h on Windows, ArchiveWorker.h on both) shares: its limits, where the
// archive worker is, and the [Sandbox] settings.
namespace sd::sandbox
{
    struct Limits
    {
        uint64_t memoryBytes = 0;   // committed memory per process; 0 = no limit
        uint64_t cpuSeconds = 0;    // user-mode CPU time per process; 0 = no limit
        bool noChildren = true;     // the child cannot start processes of its own
        bool noUi = true;           // no clipboard, desktop switching, global atoms or other processes' windows
    };

    // The archive worker: ShiftDropWorker in the "engines" folder next to the app, or %SHIFTDROP_WORKER% if
    // set. Tests point it at their own program with SetWorkerPath. Empty when there is none.
    std::wstring WorkerPath();
    void SetWorkerPath(std::wstring path);

    // Settings ([Sandbox] in settings.ini). Archives=1 (default): archive parsing in the sealed
    // worker. Media=0 (default): ffmpeg runs outside it. Media=1 puts it inside (Windows), which works with the
    // CPU encoders (the tests prove it), but GPU encoders (NVENC, Quick Sync, AMF) and -hwaccel need
    // driver access a container with no capabilities may not get, and CI has no GPU to check them
    // on, so it stays off by default (docs/ARCHITECTURE.md, "Sandbox").
    bool ArchiveSandboxEnabled();
    bool MediaSandboxEnabled();
    void SetMediaSandbox(bool on);      // tests, and a future settings window
    void SetArchiveSandbox(bool on);
}
