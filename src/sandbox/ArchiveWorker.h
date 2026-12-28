#pragma once
#include "platform/Files.h"
#include "sandbox/SandboxSettings.h"

#include <memory>
#include <string>
#include <string_view>

// The worker (Worker.h), started on one archive. It gets the open archive and one end of a pipe and, sealed,
// can open nothing else and reach no network. It ends with this object at the latest.
namespace sd::sandbox
{
    class ArchiveWorker
    {
    public:
        ArchiveWorker();
        ~ArchiveWorker();
        ArchiveWorker(const ArchiveWorker&) = delete;
        ArchiveWorker& operator=(const ArchiveWorker&) = delete;

        enum class Started
        {
            Yes,
            NoPipe,   // Error() is why there is none
            No,
        };
        // Starts `exe` on the job "archive-read --in <input> --out <pipe> <rest>". `input`: OpenToRead(path, true).
        // `sealed`: in the sandbox; where the system has none, a plain child, and the log says so. A plain child on
        // Windows has the job's limits still; on Linux, its memory, processor time and no core dump.
        Started Start(const std::wstring& exe, platform::File& input, std::wstring_view rest, const Limits& limits, bool sealed,
                      std::wstring_view job = L"archive-read");
        const std::wstring& Error() const { return m_error; }

        platform::File& Pipe() { return m_pipe; }   // ours, both ways: entries come back on it, and a password goes out on it
        bool Sandboxed() const;
        void Kill();   // from any thread
        void Wait();   // until it has ended, for a few seconds

    private:
        struct State;
        std::unique_ptr<State> m;
        platform::File m_pipe;
        std::wstring m_error;
    };
}
