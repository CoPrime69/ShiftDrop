// The Linux version of src/Ffmpeg.cpp. ffmpeg runs as a child process the way it does on Windows: no
// input, its progress and log read from pipes, at a lower priority, and never left running. Cancelling
// kills its process group; if ShiftDrop exits or crashes, the kernel kills it (PR_SET_PDEATHSIG), as
// the kill-on-close job does on Windows. It inherits no open file but its three standard ones, and none
// of ShiftDrop's signal handlers.
#include "Ffmpeg.h"
#include "Brand.h"
#include "Log.h"
#include "PathUtil.h"
#include "Utf.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <optional>
#include <fcntl.h>
#include <format>
#include <linux/close_range.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace sd
{
    namespace
    {
        struct Fd
        {
            int fd = -1;
            ~Fd() { Reset(); }
            void Reset()
            {
                if (fd >= 0)
                    close(fd);
                fd = -1;
            }
        };

        // Reads a pipe to EOF, calling `line` for each complete line (without the line break).
        void ReadLines(int fd, const std::function<void(std::string_view)>& line)
        {
            std::string pending;
            char buffer[4096];
            for (;;)
            {
                const ssize_t n = read(fd, buffer, sizeof(buffer));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                pending.append(buffer, static_cast<size_t>(n));
                size_t start = 0, end;
                // ffmpeg ends log lines with \n, and rewrites status lines with \r.
                while ((end = pending.find_first_of("\r\n", start)) != std::string::npos)
                {
                    if (end > start)
                        line(std::string_view(pending).substr(start, end - start));
                    start = end + 1;
                }
                pending.erase(0, start);
            }
            if (!pending.empty())
                line(pending);
        }

        // `fd` moved above the three standard ones when it is one of them (ShiftDrop was started with one
        // of those closed), so the child's dup2 always moves it to its place. Close-on-exec either way.
        int AboveStandard(int fd)
        {
            if (fd < 0 || fd > 2)
                return fd;
            const int moved = fcntl(fd, F_DUPFD_CLOEXEC, 3);
            const int why = errno;
            close(fd);
            errno = why;
            return moved;
        }

        // Starts `exe` with `argv`: stdin from /dev/null, stdout and stderr into `out` and `err` (none of
        // them a standard one), in a process group of its own, at nice 10 (Windows: below-normal
        // priority), with every signal at its default, as posix_spawn leaves them. Returns its pid, or -1
        // with `error`. Between fork and exec the child makes only async-signal-safe calls, as a child of
        // a program with threads must; everything it needs is made before.
        pid_t Spawn(const std::string& exe, const std::vector<char*>& argv, int out, int err, std::wstring& error)
        {
            Fd input{ AboveStandard(open("/dev/null", O_RDONLY | O_CLOEXEC)) };
            int report[2];   // the child writes errno here if it can't start; exec closes it otherwise
            if (input.fd < 0 || pipe2(report, O_CLOEXEC) != 0)
            {
                error = std::format(L"cannot start ffmpeg: {}", Widen(std::strerror(errno)));
                return -1;
            }
            // For marking every inherited file close-on-exec where close_range can't (Linux before 5.11,
            // or a sandbox that refuses it): the highest number a file can have.
            struct rlimit files{};
            const int maxFd = getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur != RLIM_INFINITY
                                  ? static_cast<int>(std::min<rlim_t>(files.rlim_cur, 1u << 20))
                                  : 65536;
            const pid_t parent = getpid();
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
                if (dup2(input.fd, 0) < 0 || dup2(out, 1) < 0 || dup2(err, 2) < 0)
                    fail(errno);
                // Every other open file closes at exec, whoever opened it and however.
                if (syscall(SYS_close_range, 3u, ~0u, CLOSE_RANGE_CLOEXEC) != 0)
                    for (int fd = 3; fd < maxFd; ++fd)
                        fcntl(fd, F_SETFD, FD_CLOEXEC);
                setpriority(PRIO_PROCESS, 0, 10);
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
                error = std::format(L"cannot start ffmpeg: {}", Widen(std::strerror(forkError)));
                return -1;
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
                error = std::format(L"cannot start ffmpeg: {}", Widen(std::strerror(why)));
                return -1;
            }
            return pid;
        }
    }

    FfmpegEngine::FfmpegEngine(std::wstring exe) : m_exe(std::move(exe)) {}

    std::wstring FfmpegEngine::Locate()
    {
        return EngineExe(L"SHIFTDROP_FFMPEG", L"ffmpeg");
    }

    H264Encoder FfmpegEngine::H264() const
    {
        std::call_once(m_probeOnce, [this] {
            // As on Windows: each GPU encoder ffmpeg was built with is tried on a few black frames, at
            // the same time, and the best that worked wins; OpenH264 otherwise. The Linux build has
            // NVENC only: Media Foundation is Windows', and QSV and AMF would need VA-API's library
            // (scripts/build-ffmpeg-linux.sh, linux_skip).
            constexpr H264Encoder candidates[] = { H264Encoder::Nvenc };
            std::atomic<bool> works[std::size(candidates)]{};
            {
                std::vector<std::jthread> tries;
                for (size_t i = 0; i < std::size(candidates); ++i)
                    tries.emplace_back([&, i] {
                        const auto candidate = candidates[i];
                        const std::vector<std::wstring> args{ L"-hide_banner", L"-nostdin", L"-f", L"lavfi", L"-i", L"color=c=black:s=320x240:r=30:d=0.3",
                                                              L"-c:v", EncoderName(candidate), L"-pix_fmt", candidate == H264Encoder::Nvenc ? L"yuv420p" : L"nv12",
                                                              L"-f", L"null", L"-" };
                        std::stop_source never;
                        works[i] = Run(args, nullptr, never.get_token()).ok;
                    });
            }   // joins every try
            for (size_t i = 0; i < std::size(candidates); ++i)
                if (works[i])
                {
                    m_h264 = candidates[i];
                    break;
                }
            log::Info(L"ffmpeg: H.264 encoder {}", EncoderName(m_h264));
        });
        return m_h264;
    }

    MediaInfo FfmpegEngine::Probe(const std::wstring& input) const
    {
        std::vector<std::string> log;
        std::stop_source never;
        Run(ProbeArgs(input), nullptr, never.get_token(), &log);   // exits with 1 by design: no output was named
        return ParseMediaInfo(log);
    }

    FfmpegEngine::Result FfmpegEngine::Run(const std::vector<std::wstring>& args, const std::function<void(double)>& progress,
                                           std::stop_token stop, std::vector<std::string>* log, int64_t outputUs) const
    {
        Result result;
        if (m_exe.empty())
        {
            result.error = L"the media engine (ffmpeg) is missing; reinstall " SD_NAME;
            return result;
        }
        // The arguments as the child gets them, made before fork: the child may not allocate.
        const std::string exe = Narrow(m_exe);
        std::vector<std::string> narrow;
        narrow.reserve(args.size() + 1);
        narrow.push_back(exe);
        for (const auto& a : args)
            narrow.push_back(Narrow(a));
        std::vector<char*> argv;
        for (auto& a : narrow)
            argv.push_back(a.data());
        argv.push_back(nullptr);

        // Pipes for the child's stdout (progress) and stderr (log), close-on-exec on our side.
        int outPipe[2], errPipe[2];
        if (pipe2(outPipe, O_CLOEXEC) != 0)
        {
            result.error = L"cannot create pipes for ffmpeg";
            return result;
        }
        Fd outRead{ AboveStandard(outPipe[0]) }, outWrite{ AboveStandard(outPipe[1]) };
        if (pipe2(errPipe, O_CLOEXEC) != 0)
        {
            result.error = L"cannot create pipes for ffmpeg";
            return result;
        }
        Fd errRead{ AboveStandard(errPipe[0]) }, errWrite{ AboveStandard(errPipe[1]) };
        if (outRead.fd < 0 || outWrite.fd < 0 || errRead.fd < 0 || errWrite.fd < 0)
        {
            result.error = L"cannot create pipes for ffmpeg";
            return result;
        }

        const pid_t pid = Spawn(exe, argv, outWrite.fd, errWrite.fd, result.error);
        if (pid < 0)
            return result;
        // Our copies of the child's ends: closed now, so the reads below end when ffmpeg exits.
        outWrite.Reset();
        errWrite.Reset();

        std::atomic<int64_t> durationUs{ outputUs > 0 ? outputUs : -1 };   // else the input's, from the log
        std::deque<std::string> tail;   // ffmpeg's last log lines, for the error message
        // Should a reader thread fail to start, ffmpeg is stopped and reaped before the error goes on:
        // nothing else would end it.
        std::optional<std::jthread> errReader, outReader;
        try
        {
            errReader.emplace([&] {
                ReadLines(errRead.fd, [&](std::string_view line) {
                    if (durationUs.load() < 0)
                        if (const int64_t d = ParseDurationLine(line); d > 0)
                            durationUs = d;
                    tail.emplace_back(line);
                    if (tail.size() > 12)
                        tail.pop_front();
                    if (log && log->size() < 400)
                        log->emplace_back(line);
                });
            });
            outReader.emplace([&] {
                ReadLines(outRead.fd, [&](std::string_view line) {
                    const int64_t at = ParseProgressLine(line);
                    const int64_t total = durationUs.load();
                    if (progress && at >= 0 && total > 0)
                        progress(std::min(1.0, static_cast<double>(at) / static_cast<double>(total)));
                });
            });
        }
        catch (...)
        {
            kill(-pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            throw;
        }

        // A pidfd becomes readable the moment ffmpeg exits, so the wait ends then, as on Windows;
        // without one (Linux before 5.3) the loop looks every 100 ms. The wait doesn't reap it yet
        // (WNOWAIT): until it is reaped, its pid, which is also its group's, can't be given to another
        // process, so the group can still be killed safely below.
        Fd exitFd{ static_cast<int>(syscall(SYS_pidfd_open, pid, 0)) };
        bool exitedNow = false;
        for (;;)
        {
            siginfo_t info{};
            if (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0)
            {
                if (info.si_pid == pid)
                {
                    exitedNow = true;
                    break;
                }
            }
            else if (errno != EINTR)
                break;   // ECHILD: something else reaped it (SIGCHLD set to be ignored); see below
            if (stop.stop_requested() && !result.cancelled)
            {
                kill(-pid, SIGKILL);   // its whole process group
                result.cancelled = true;
                continue;   // SIGKILL can't be ignored: the next wait reaps it
            }
            if (exitFd.fd >= 0)
            {
                pollfd exited{ exitFd.fd, POLLIN, 0 };
                poll(&exited, 1, 100);
            }
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(result.cancelled ? 10 : 100));
        }
        // Anything ffmpeg itself started goes with its group, so nothing keeps the pipes open and
        // the readers end. Only while it is unreaped is the group certainly still its.
        int status = 0;
        bool reaped = false;
        if (exitedNow)
        {
            kill(-pid, SIGKILL);
            pid_t done;
            do
                done = waitpid(pid, &status, 0);
            while (done < 0 && errno == EINTR);
            reaped = done == pid;
        }
        errReader->join();
        outReader->join();

        // This needs SIGCHLD at its default: the app never sets it to be ignored, which would have the
        // kernel reap ffmpeg before its exit status could be read.
        if (!reaped && !result.cancelled)
        {
            result.error = L"ffmpeg's exit status was lost";
            return result;
        }
        const bool exited = WIFEXITED(status);
        const int exitCode = exited ? WEXITSTATUS(status) : 1;
        result.ok = !result.cancelled && exited && exitCode == 0;
        if (result.cancelled)
            result.error = L"cancelled";
        else if (!result.ok)
        {
            // The useful part is usually just above "Conversion failed!": keep the last few lines.
            std::string text;
            for (auto it = tail.size() > 3 ? tail.end() - 3 : tail.begin(); it != tail.end(); ++it)
                text += (text.empty() ? "" : " | ") + *it;
            if (text.empty())
                text = exited ? std::format("ffmpeg exited with code {}", exitCode) : std::format("ffmpeg was stopped by signal {}", WTERMSIG(status));
            result.error = Widen(text);
        }
        return result;
    }
}
