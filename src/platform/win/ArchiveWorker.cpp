// The Win32 side of sandbox/ArchiveWorker.h: an AppContainer process in a kill-on-close job (Sandbox.h).
#include "sandbox/ArchiveWorker.h"
#include "Brand.h"
#include "Media.h"
#include "sandbox/Sandbox.h"

#include <windows.h>
#include <wil/resource.h>

#include <atomic>
#include <format>
#include <random>

namespace sd::sandbox
{
    namespace
    {
        std::wstring HandleArg(HANDLE h)
        {
            return std::to_wstring(reinterpret_cast<uintptr_t>(h));
        }

        // The worker's pipe, both ways: entries come back on it, and a password goes out on it when
        // the worker asks for one. Anonymous pipes only go one way, so this is a named pipe with a
        // fresh random name, created as its first and only instance (no one else can serve it),
        // local only, and connected to right here before the worker starts (no one else can be
        // its client). The worker gets the client end as an inherited handle.
        bool CreateWorkerPipe(wil::unique_handle& ours, wil::unique_handle& theirs, SECURITY_ATTRIBUTES* inherit)
        {
            static std::atomic<unsigned> serial{ 0 };
            thread_local std::mt19937 rng{ std::random_device{}() };
            const auto name = std::format(L"\\\\.\\pipe\\" SD_NAME L".worker.{}.{}.{:08x}", GetCurrentProcessId(), ++serial, static_cast<unsigned>(rng()));
            ours.reset(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr));
            if (!ours)
                return false;
            theirs.reset(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, inherit, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS,
                                     nullptr));
            if (!theirs || (!ConnectNamedPipe(ours.get(), nullptr) && GetLastError() != ERROR_PIPE_CONNECTED))
                return false;
            return true;
        }
    }

    struct ArchiveWorker::State
    {
        Process child;
    };

    ArchiveWorker::ArchiveWorker() : m(std::make_unique<State>()) {}
    ArchiveWorker::~ArchiveWorker() = default;   // the job ends it

    ArchiveWorker::Started ArchiveWorker::Start(const std::wstring& exe, platform::File& input, std::wstring_view rest, const Limits& limits, bool sealed,
                                                std::wstring_view job)
    {
        SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
        wil::unique_handle pipe, workerEnd;
        if (!CreateWorkerPipe(pipe, workerEnd, &inherit))
        {
            m_error = std::to_wstring(GetLastError());
            return Started::NoPipe;
        }
        const HANDLE file = reinterpret_cast<HANDLE>(input.Native());
        LaunchSpec spec;
        spec.exe = exe;
        spec.commandLine = std::format(L"{} --sd-worker {} --in {} --out {} {}", QuoteArg(exe), job, HandleArg(file), HandleArg(workerEnd.get()), rest);
        spec.inherit = { file, workerEnd.get() };
        spec.limits = limits;
        spec.appContainer = sealed;
        spec.mitigations = true;
        m->child = Launch(spec);
        if (!m->child)
        {
            m_error = m->child.error;
            return Started::No;
        }
        m_pipe = platform::File(reinterpret_cast<intptr_t>(pipe.release()));
        return Started::Yes;   // the worker has its own copy of its end: the pipe ends when it exits
    }

    bool ArchiveWorker::Sandboxed() const { return m->child.sandboxed; }
    void ArchiveWorker::Kill() { TerminateJobObject(m->child.job.get(), 1); }
    void ArchiveWorker::Wait() { WaitForSingleObject(m->child.process.get(), 5000); }
}
