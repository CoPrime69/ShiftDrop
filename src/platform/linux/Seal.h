#pragma once
#include <cstdint>

// The archive worker's sandbox (Worker.cpp): what a process can give up for good before it reads anything
// untrusted. Each layer stands on its own.
namespace sd::platform
{
    enum Sealed : unsigned
    {
        kSystemCalls = 1,   // seccomp: no system call but the few that reading and writing open files takes
        kFiles = 2,         // Landlock: nothing can be opened by name, no TCP
        kNetwork = 4,       // a network namespace of its own, with nothing in it
    };
    // Returns the layers that hold. Without kSystemCalls the process is not sealed.
    unsigned SealThisProcess();
    // Its limits: memory in bytes, processor time in seconds (0: none), and no core dump.
    void LimitThisProcess(uint64_t memoryBytes, uint64_t cpuSeconds);
}
