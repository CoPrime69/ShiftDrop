// Running a program with all it starts (platform/ProgramRun.h), and LibreOffice with it, when this PC has it.
#include "Log.h"
#include "PathUtil.h"
#include "TestUtil.h"
#include "Utf.h"
#include "officebridge/OfficeBridge.h"
#include "platform/ProgramRun.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <sys/stat.h>
#include <thread>

using namespace sd;
using namespace sd::office;
using namespace sd::test;

namespace
{
    std::wstring Script(const TempDir& dir, const wchar_t* name, const std::string& text)
    {
        const auto path = dir / name;
        WriteText(path, "#!/bin/sh\n" + text);
        EXPECT_EQ(chmod(Narrow(path).c_str(), 0755), 0);
        return path;
    }

    Job JobFor(const std::wstring& source, const std::wstring& output)
    {
        WriteText(output, "");
        Job job;
        job.source = source;
        job.target = "pdf";
        job.output = output;
        return job;
    }
}

TEST(LinuxOffice, AProgramRunsUntilTheLastOfWhatItStarted)
{
    TempDir dir;
    const auto marks = dir / L"marks.txt";
    const auto script = Script(dir, L"two.sh", "(sleep 0.4; echo child >> \"$1\") &\necho \"$2\" >> \"$1\"\nexit 7\n");
    platform::ProgramRun run;
    std::wstring error;
    ASSERT_TRUE(run.Start(script, { marks, L"two words, \u00fc" }, error)) << Narrow(error);
    const auto began = std::chrono::steady_clock::now();
    while (run.Running() && std::chrono::steady_clock::now() - began < std::chrono::seconds(10))
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_FALSE(run.Running());
    EXPECT_EQ(run.ExitCode(), 7u);
    EXPECT_EQ(ReadAll(marks), "two words, \xc3\xbc\nchild\n");

    platform::ProgramRun none;
    EXPECT_FALSE(none.Start(dir / L"no such program", {}, error));
    EXPECT_NE(error.find(L"cannot start no such program"), std::wstring::npos) << Narrow(error);
    EXPECT_FALSE(none.Running());
}

TEST(LinuxOffice, EndingAProgramEndsWhatItStarted)
{
    TempDir dir;
    const auto pid = dir / L"pid.txt";
    const auto script = Script(dir, L"long.sh", "sleep 60 &\necho $! > \"$1.new\"; mv \"$1.new\" \"$1\"\nwait\n");
    const auto began = std::chrono::steady_clock::now();
    pid_t child = 0;
    {
        platform::ProgramRun run;
        std::wstring error;
        ASSERT_TRUE(run.Start(script, { pid }, error)) << Narrow(error);
        while (!PathExists(pid) && std::chrono::steady_clock::now() - began < std::chrono::seconds(10))
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        child = std::stoi(ReadAll(pid));
        EXPECT_EQ(kill(child, 0), 0);
    }
    // Gone, or dead and not yet taken in by process 1 (which in a container may never do it).
    std::ifstream file("/proc/" + std::to_string(child) + "/stat");
    std::string stat;
    std::getline(file, stat);
    EXPECT_TRUE(stat.empty() || stat.find(") Z") != std::string::npos) << "what it started is still running: " << stat;
    EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(15));
}

TEST(LinuxOffice, ConversionsThatFailOrStopLeaveNothing)
{
    log::Init();   // the app's folders, where LibreOffice's profile goes
    TempDir dir;
    const auto source = dir / L"talk.pptx";
    WriteText(source, "a deck");
    // One that says nothing and makes nothing.
    const auto output = dir / L"out.pdf";
    const auto nothing = ConvertWithLibreOffice(Script(dir, L"nothing.sh", "exit 3\n"), JobFor(source, output));
    EXPECT_FALSE(nothing.ok);
    EXPECT_EQ(nothing.error, L"LibreOffice could not convert the file (exit code 3)");
    // One that takes too long, and one that is cancelled.
    const auto slow = Script(dir, L"slow.sh", "sleep 60\n");
    auto job = JobFor(source, output);
    job.timeoutMs = 300;
    const auto late = ConvertWithLibreOffice(slow, job);
    EXPECT_FALSE(late.ok);
    EXPECT_NE(late.error.find(L"took longer"), std::wstring::npos) << Narrow(late.error);
    std::stop_source stop;
    job = JobFor(source, output);
    job.stop = stop.get_token();
    job.progress = [&](double) { stop.request_stop(); };
    const auto cancelled = ConvertWithLibreOffice(slow, job);
    EXPECT_TRUE(cancelled.cancelled);
    EXPECT_EQ(ReadAll(output), "");
}

TEST(LinuxOffice, LibreOfficeMakesThePdf)
{
    const auto apps = DetectApps();
    if (apps.soffice.empty())
        GTEST_SKIP() << "LibreOffice isn't installed";
    EXPECT_FALSE(apps.word || apps.excel || apps.powerpoint);
    log::Init();
    TempDir dir;
    const auto source = dir / L"\u00dcn\u00ef letter.rtf";
    WriteText(source, "{\\rtf1\\ansi Exactly as it prints.\\par}");
    const auto output = dir / L"staging.sdpart";
    double last = 0;
    auto job = JobFor(source, output);
    job.progress = [&](double p) { last = p; };
    const auto r = ConvertWithLibreOffice(apps.soffice, job);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    EXPECT_EQ(last, 1.0);
    EXPECT_TRUE(ReadAll(output).starts_with("%PDF-"));
    EXPECT_EQ(ReadAll(source), "{\\rtf1\\ansi Exactly as it prints.\\par}") << "the original is untouched";
}
