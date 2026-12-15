// How the Linux FfmpegEngine (src/platform/linux/Ffmpeg.cpp) runs its child, with shell scripts in
// ffmpeg's place: what it is given, what it gives back, and that it is never left running. The media
// tests run the real ffmpeg when SHIFTDROP_FFMPEG points at one.
#include "Ffmpeg.h"
#include "TestUtil.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <signal.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

using namespace sd;
using namespace sd::test;

namespace
{
    // While set, close_range fails as on Linux before 5.11 (or in a sandbox that refuses it).
    std::atomic<bool> g_noCloseRange{ false };

    // An executable script standing in for ffmpeg.
    std::wstring Script(const TempDir& dir, const std::wstring& name, const std::string& body)
    {
        const auto path = dir / name;
        WriteText(path, "#!/bin/sh\n" + body);
        chmod(Narrow(path).c_str(), 0755);
        return path;
    }

    // Is `pid` still running? A killed process can stay a zombie until something reaps it, and in a
    // container whose first process doesn't reap orphans it stays one: that counts as gone.
    bool Running(pid_t pid)
    {
        // read(2), not a stream: a process that goes between the open and the read makes the read
        // fail (ESRCH), which a stream throws for, and which means it isn't running.
        const int fd = open(("/proc/" + std::to_string(pid) + "/stat").c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return false;
        char buffer[1024];
        const ssize_t n = read(fd, buffer, sizeof(buffer));
        close(fd);
        if (n <= 0)
            return false;
        const std::string stat(buffer, static_cast<size_t>(n));
        const auto end = stat.rfind(')');   // the name, in parentheses, may hold spaces
        if (end == std::string::npos || end + 2 >= stat.size())
            return false;
        const char state = stat[end + 2];
        return state != 'Z' && state != 'X';
    }
}

// syscall(), taking the place of the C library's for the whole test program: close_range can be made
// to fail; everything else goes on to the real one with the same six arguments.
extern "C" long syscall(long number, ...) noexcept
{
    va_list args;
    va_start(args, number);
    long a[6];
    for (auto& x : a)
        x = va_arg(args, long);
    va_end(args);
    if (g_noCloseRange && number == SYS_close_range)
    {
        errno = ENOSYS;
        return -1;
    }
    using Fn = long (*)(long, ...);
    static const auto real = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "syscall"));
    return real(number, a[0], a[1], a[2], a[3], a[4], a[5]);
}

TEST(LinuxFfmpeg, ProgressAndLogComeFromThePipes)
{
    TempDir dir;
    // The input's duration in the log (stderr), then progress (stdout), as ffmpeg -progress pipe:1
    // writes it. Real ffmpeg reads the input before it writes anything, so the duration comes first.
    const FfmpegEngine engine(Script(dir, L"ffmpeg", R"(echo "  Duration: 00:00:10.00, start: 0.000000, bitrate: 1 kb/s" >&2
sleep 1
echo "out_time_us=2500000"
echo "out_time_us=5000000"
echo "args: $*" >&2
exit 0
)"));
    std::vector<double> seen;
    std::vector<std::string> log;
    std::stop_source never;
    const auto r = engine.Run({ L"-i", L"in put.mp4", L"caf\u00e9.mkv" }, [&](double p) { seen.push_back(p); }, never.get_token(), &log);
    EXPECT_TRUE(r.ok) << Narrow(r.error);
    EXPECT_EQ(seen, (std::vector<double>{ 0.25, 0.5 }));
    ASSERT_EQ(log.size(), 2u);
    EXPECT_EQ(log[1], "args: -i in put.mp4 caf\xC3\xA9.mkv");   // each argument whole, in UTF-8, no shell between

    // An output of known length (a trim, a join): progress against that, whatever the log says.
    seen.clear();
    EXPECT_TRUE(engine.Run({}, [&](double p) { seen.push_back(p); }, never.get_token(), nullptr, 20'000'000).ok);
    EXPECT_EQ(seen, (std::vector<double>{ 0.125, 0.25 }));
}

TEST(LinuxFfmpeg, AFailureSaysWhatFfmpegSaid)
{
    TempDir dir;
    const FfmpegEngine engine(Script(dir, L"ffmpeg", R"(for n in 1 2 3 4; do echo "line $n" >&2; done
echo "Conversion failed!" >&2
exit 1
)"));
    std::stop_source never;
    const auto r = engine.Run({}, nullptr, never.get_token());
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.cancelled);
    EXPECT_EQ(r.error, L"line 3 | line 4 | Conversion failed!");

    const FfmpegEngine silent(Script(dir, L"quiet", "exit 3\n"));
    EXPECT_EQ(silent.Run({}, nullptr, never.get_token()).error, L"ffmpeg exited with code 3");
}

TEST(LinuxFfmpeg, CancellingKillsItAndWhatItStarted)
{
    TempDir dir;
    const auto pids = Narrow(dir / L"pids");
    // ffmpeg's stand-in starts a child of its own, then both wait far longer than the test.
    const FfmpegEngine engine(Script(dir, L"ffmpeg", "sleep 60 & echo $$ $! > '" + pids + "'\nwait\n"));
    std::stop_source stop;
    // Cancelled once both are running (the stand-in has written their ids), however long a busy
    // machine takes to start them: a fixed delay could stop it before it had.
    std::jthread canceller([&] {
        for (int i = 0; i < 1000 && ReadAll(dir / L"pids").find(' ') == std::string::npos; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stop.request_stop();
    });
    const auto started = std::chrono::steady_clock::now();
    const auto r = engine.Run({}, nullptr, stop.get_token());
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(15));
    EXPECT_TRUE(r.cancelled);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, L"cancelled");
    pid_t shell = 0, sleeper = 0;
    ASSERT_EQ(std::sscanf(ReadAll(dir / L"pids").c_str(), "%d %d", &shell, &sleeper), 2);
    EXPECT_FALSE(Running(shell));
    for (int i = 0; i < 50 && Running(sleeper); ++i)   // its child is killed with the group, then reaped by init
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(Running(sleeper));
}

TEST(LinuxFfmpeg, ItGetsNoInputAndNoOpenFilesOfOurs)
{
    TempDir dir;
    // A file of ours, open while ffmpeg runs: it must not see it.
    const int ours = open(Narrow(dir / L"ours").c_str(), O_WRONLY | O_CREAT, 0600);   // no O_CLOEXEC, on purpose
    ASSERT_GE(ours, 0);
    const FfmpegEngine engine(Script(dir, L"ffmpeg", R"sh(echo "stdin: $(readlink /proc/$$/fd/0)" >&2
ls /proc/$$/fd >&2
)sh"));
    std::vector<std::string> log;
    std::stop_source never;
    const auto r = engine.Run({}, nullptr, never.get_token(), &log);
    close(ours);
    EXPECT_TRUE(r.ok) << Narrow(r.error);
    ASSERT_FALSE(log.empty());
    EXPECT_EQ(log[0], "stdin: /dev/null");
    std::vector<std::string> fds(log.begin() + 1, log.end());
    // 0, 1, 2, and the one sh opens to list the folder at most.
    EXPECT_LE(fds.size(), 4u);
    EXPECT_EQ(std::find(fds.begin(), fds.end(), std::to_string(ours)), fds.end());
}

TEST(LinuxFfmpeg, AMissingProgramIsAnError)
{
    TempDir dir;
    std::stop_source never;
    const FfmpegEngine none(L"");
    EXPECT_FALSE(none.Available());
    EXPECT_FALSE(none.Run({}, nullptr, never.get_token()).error.empty());

    const FfmpegEngine gone(dir / L"no-such-ffmpeg");
    const auto r = gone.Run({}, nullptr, never.get_token());
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, L"cannot start ffmpeg: No such file or directory");

    WriteText(dir / L"not-executable", "#!/bin/sh\n");
    const FfmpegEngine plain(dir / L"not-executable");
    EXPECT_EQ(plain.Run({}, nullptr, never.get_token()).error, L"cannot start ffmpeg: Permission denied");
}

TEST(LinuxFfmpeg, LocateFindsTheEngineByVariableOrNextToUs)
{
    TempDir dir;
    const char* set = std::getenv("SHIFTDROP_FFMPEG");
    const std::string before = set ? set : "";
    const auto fake = Script(dir, L"ffmpeg", "exit 0\n");
    setenv("SHIFTDROP_FFMPEG", Narrow(fake).c_str(), 1);
    EXPECT_EQ(FfmpegEngine::Locate(), fake);
    setenv("SHIFTDROP_FFMPEG", Narrow(dir / L"gone").c_str(), 1);
    EXPECT_EQ(FfmpegEngine::Locate(), L"");   // a path that isn't there is not used
    if (set)
        setenv("SHIFTDROP_FFMPEG", before.c_str(), 1);
    else
        unsetenv("SHIFTDROP_FFMPEG");
}

TEST(LinuxFfmpeg, TheRealFfmpegMakesProbesAndConverts)
{
    const auto engine = TestFfmpeg();
    if (!engine->Available())
        GTEST_SKIP() << "SHIFTDROP_FFMPEG is not set";
    TempDir dir;
    // The same test clip as on Windows (MediaTests.cpp): two seconds of picture and tone.
    const auto clip = dir / L"my clip.avi";
    std::stop_source never;
    const auto made = engine->Run({ L"-hide_banner", L"-nostdin", L"-f", L"lavfi", L"-i", L"testsrc=s=321x241:r=25:d=2", L"-f", L"lavfi", L"-i",
                                    L"sine=f=440:d=2", L"-c:v", L"mpeg4", L"-c:a", L"pcm_s16le", L"-shortest", L"-y", L"-f", L"avi", clip },
                                  nullptr, never.get_token());
    ASSERT_TRUE(made.ok) << Narrow(made.error);

    const auto info = engine->Probe(clip);
    EXPECT_NEAR(static_cast<double>(info.durationUs), 2e6, 1e5);
    EXPECT_EQ(info.videoCodec, "mpeg4");
    EXPECT_EQ(info.audioCodec, "pcm_s16le");
    EXPECT_EQ(info.width, 321);
    EXPECT_EQ(info.height, 241);

    // Progress comes from -progress pipe:1 as the output grows, and ends near the whole.
    double last = 0;
    const auto converted = engine->Run({ L"-hide_banner", L"-nostdin", L"-i", clip, L"-c:v", L"mpeg4", L"-c:a", L"pcm_s16le", L"-progress", L"pipe:1",
                                         L"-y", dir / L"out.avi" },
                                       [&](double p) { last = std::max(last, p); }, never.get_token());
    ASSERT_TRUE(converted.ok) << Narrow(converted.error);
    EXPECT_GT(last, 0.9);
    EXPECT_GT(FileSize(dir / L"out.avi"), 0u);
}

TEST(LinuxFfmpeg, NoOpenFilesOfOursWithoutCloseRange)
{
    // Where close_range can't mark them, every inherited file is marked close-on-exec one by one.
    TempDir dir;
    const int ours = open(Narrow(dir / L"ours").c_str(), O_WRONLY | O_CREAT, 0600);   // no O_CLOEXEC, on purpose
    ASSERT_GE(ours, 0);
    const FfmpegEngine engine(Script(dir, L"ffmpeg", "ls /proc/$$/fd >&2\n"));
    std::vector<std::string> log;
    std::stop_source never;
    g_noCloseRange = true;
    const auto r = engine.Run({}, nullptr, never.get_token(), &log);
    g_noCloseRange = false;
    close(ours);
    EXPECT_TRUE(r.ok) << Narrow(r.error);
    EXPECT_LE(log.size(), 4u);
    EXPECT_EQ(std::find(log.begin(), log.end(), std::to_string(ours)), log.end());
}

TEST(LinuxFfmpeg, ProgressArrivesWhenOurOwnStandardFilesAreClosed)
{
    // Started with stdin and stdout closed (it happens with some launchers), the pipes could get
    // numbers 0 and 1: they are moved above, so ffmpeg's stdout is still the progress pipe.
    TempDir dir;
    const FfmpegEngine engine(Script(dir, L"ffmpeg", "echo out_time_us=5000000\n"));
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            close(0);
            close(1);
            double last = -1;
            std::stop_source never;
            const auto r = engine.Run({}, [&](double p) { last = p; }, never.get_token(), nullptr, 10'000'000);
            // This runs in a process of its own, with its own TempDir, whose destructor std::exit skips.
            std::error_code ec;
            std::filesystem::remove_all(dir.path(), ec);
            std::exit(r.ok && last == 0.5 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}
