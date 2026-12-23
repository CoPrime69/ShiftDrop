#include "platform/linux/Spawn.h"
#include "Utf.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <linux/close_range.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sd::platform
{
    namespace
    {
        // Copies of the child's files, all numbered above the ones it will have, so its dup2 always moves one
        // to its place and never over another. Close-on-exec.
        struct Copies
        {
            std::vector<int> fds;
            ~Copies()
            {
                for (const int fd : fds)
                    close(fd);
            }
        };
    }

    // Between fork and exec the child makes only async-signal-safe calls, as a child of a program with
    // threads must; everything it needs is made before.
    pid_t Spawn(const std::string& exe, const std::vector<char*>& argv, std::span<const int> files, std::wstring_view name, std::wstring& error,
                char* const* environment)
    {
        const int count = static_cast<int>(files.size());
        const auto failed = [&](int why) {
            error = std::format(L"cannot start {}: {}", name, Widen(std::strerror(why)));
            return static_cast<pid_t>(-1);
        };
        Copies copies;
        for (const int file : files)
        {
            const int copy = fcntl(file, F_DUPFD_CLOEXEC, count + 1);
            if (copy < 0)
                return failed(errno);
            copies.fds.push_back(copy);
        }
        int report[2];   // the child writes errno here if it can't start; exec closes it otherwise
        if (pipe2(report, O_CLOEXEC) != 0)
            return failed(errno);
        // Above the child's files too, or its dup2 would put one of them where its report goes.
        if (const int moved = fcntl(report[1], F_DUPFD_CLOEXEC, count + 1); moved >= 0)
        {
            close(report[1]);
            report[1] = moved;
        }
        else
        {
            const int why = errno;
            close(report[0]);
            close(report[1]);
            return failed(why);
        }
        // For marking every inherited file close-on-exec where close_range can't (Linux before 5.11,
        // or a sandbox that refuses it): the highest number a file can have.
        struct rlimit limit{};
        const int maxFd = getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY
                              ? static_cast<int>(std::min<rlim_t>(limit.rlim_cur, 1u << 20))
                              : 65536;
        const pid_t parent = getpid();
        const int* const from = copies.fds.data();
        // Every signal blocked across fork, so none of ShiftDrop's handlers can run in the child
        // before it has put them all back to their defaults.
        sigset_t all, previous;
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &previous);
        const pid_t pid = fork();
        if (pid == 0)
        {
            const auto fail = [&](int why) {
                [[maybe_unused]] const auto written = write(report[1], &why, sizeof(why));
                _exit(127);
            };
            struct sigaction byDefault{};
            byDefault.sa_handler = SIG_DFL;
            for (int s = 1; s < NSIG; ++s)
                if (s != SIGKILL && s != SIGSTOP)
                    sigaction(s, &byDefault, nullptr);
            setpgid(0, 0);
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (getppid() != parent)   // we died before prctl took effect
                _exit(127);
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            for (int i = 0; i < count; ++i)
                if (dup2(from[i], i) < 0)
                    fail(errno);
            // Every other open file closes at exec, whoever opened it and however.
            if (syscall(SYS_close_range, static_cast<unsigned>(count), ~0u, CLOSE_RANGE_CLOEXEC) != 0)
                for (int fd = count; fd < maxFd; ++fd)
                    fcntl(fd, F_SETFD, FD_CLOEXEC);
            setpriority(PRIO_PROCESS, 0, 10);
            if (environment)
                execve(exe.c_str(), argv.data(), environment);
            else
                execv(exe.c_str(), argv.data());
            fail(errno);
        }
        const int forkError = errno;
        pthread_sigmask(SIG_SETMASK, &previous, nullptr);
        close(report[1]);
        if (pid > 0)
            setpgid(pid, pid);   // the child does it too: whichever runs first, the group exists before any kill
        if (pid < 0)
        {
            close(report[0]);
            return failed(forkError);
        }
        int why = 0;
        ssize_t n;
        do
            n = read(report[0], &why, sizeof(why));
        while (n < 0 && errno == EINTR);
        close(report[0]);
        if (n == static_cast<ssize_t>(sizeof(why)))   // it couldn't start: the child has exited
        {
            waitpid(pid, nullptr, 0);
            return failed(why);
        }
        return pid;
    }
}
