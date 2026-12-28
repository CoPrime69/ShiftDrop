// The Linux side of sandbox/ArchiveWorker.h: a child with no files but the archive and the pipe, which seals
// itself (Worker.cpp) and says how well before it reads.
#include "sandbox/ArchiveWorker.h"
#include "Log.h"
#include "Utf.h"
#include "platform/linux/Seal.h"
#include "platform/linux/Spawn.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sd::sandbox
{
    struct ArchiveWorker::State
    {
        std::mutex lock;   // a pid is only ours until it is waited for
        pid_t pid = -1;
        bool sealed = false;

        bool Ended(int options)   // with the lock held
        {
            if (pid <= 0)
                return true;
            pid_t ended;
            do
                ended = waitpid(pid, nullptr, options);
            while (ended < 0 && errno == EINTR);
            if (ended == 0)
                return false;
            pid = -1;
            return true;
        }
    };

    ArchiveWorker::ArchiveWorker() : m(std::make_unique<State>()) {}

    ArchiveWorker::~ArchiveWorker()
    {
        Kill();
        const std::scoped_lock lock(m->lock);
        m->Ended(0);
    }

    ArchiveWorker::Started ArchiveWorker::Start(const std::wstring& exe, platform::File& input, std::wstring_view rest, const Limits& limits, bool sealed,
                                                std::wstring_view job)
    {
        int ends[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0)
        {
            m_error = Widen(std::strerror(errno));
            return Started::NoPipe;
        }
        platform::File ours(ends[0]), theirs(ends[1]);
        const platform::File nothing(open("/dev/null", O_RDWR | O_CLOEXEC));
        const int files[] = { static_cast<int>(nothing.Native()), static_cast<int>(nothing.Native()), static_cast<int>(nothing.Native()),
                              static_cast<int>(input.Native()), static_cast<int>(theirs.Native()) };

        const std::string program = Narrow(exe);
        std::vector<std::string> words{ program, "--sd-worker", Narrow(job), "--in", "3", "--out", "4", "--seal", sealed ? "1" : "0",
                                        "--memory", std::to_string(limits.memoryBytes), "--cpu", std::to_string(limits.cpuSeconds) };
        for (size_t at = 0; at < rest.size();)
        {
            const size_t end = std::min(rest.find(L' ', at), rest.size());
            if (end > at)
                words.push_back(Narrow(rest.substr(at, end - at)));
            at = end + 1;
        }
        std::vector<char*> argv;
        for (auto& word : words)
            argv.push_back(word.data());
        argv.push_back(nullptr);
        // Nothing of ours in it, and nothing that changes what it loads; but the time zone, which ZIP's times are in.
        std::string zone = "TZ=";
        if (const char* tz = std::getenv("TZ"))
            zone += tz;
        char* const environment[] = { std::getenv("TZ") ? zone.data() : nullptr, nullptr };
        m->pid = platform::Spawn(program, argv, files, L"the archive worker", m_error, environment);
        if (m->pid < 0)
            return Started::No;
        theirs.Close();   // the worker has its own: the pipe ends when it exits

        // Its first byte comes before it reads anything: one that doesn't come within seconds never will.
        pollfd first{ static_cast<int>(ours.Native()), POLLIN, 0 };
        int ready;
        do
            ready = poll(&first, 1, 10'000);
        while (ready < 0 && errno == EINTR);
        char held = 0;
        size_t read = 0;
        if (ready != 1 || !ours.Read(&held, 1, read) || read != 1 || held < '0' || held > '7')
        {
            m_error = L"the archive worker did not start";
            return Started::No;
        }
        const auto layers = static_cast<unsigned>(held - '0');
        m->sealed = (layers & platform::kSystemCalls) != 0;
        static std::once_flag once;
        if (sealed)
            std::call_once(once, [&] {
                if (m->sealed)
                    log::Info(L"sandbox: the archive worker is sealed (system calls{}{})", layers & platform::kFiles ? L", files" : L"",
                              layers & platform::kNetwork ? L", network" : L"");
                else
                    log::Warn(L"sandbox: this system can't seal the archive worker; it runs as a plain child process");
            });
        m_pipe = std::move(ours);
        return Started::Yes;
    }

    bool ArchiveWorker::Sandboxed() const { return m->sealed; }

    void ArchiveWorker::Kill()
    {
        const std::scoped_lock lock(m->lock);
        if (m->pid > 0)
            kill(m->pid, SIGKILL);
    }

    void ArchiveWorker::Wait()
    {
        for (int waited = 0, step = 1; waited < 5000; waited += step, step = std::min(step * 2, 50))
        {
            {
                const std::scoped_lock lock(m->lock);
                if (m->Ended(WNOHANG))
                    return;
            }
            poll(nullptr, 0, step);
        }
    }
}
