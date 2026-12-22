// How LibreOffice's arguments get to it on Windows: one command line (platform/win/ProgramRun.cpp).
#include "Engine.h"
#include "JobQueue.h"
#include "Media.h"
#include "TestUtil.h"
#include "officebridge/OfficeBridge.h"

#include <windows.h>
#include <shellapi.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

using namespace sd;
using namespace sd::office;

namespace
{
    std::wstring CommandLine(const std::wstring& soffice, const std::vector<std::wstring>& args)
    {
        std::wstring line = QuoteArg(soffice);
        for (const auto& arg : args)
            line += L" " + QuoteArg(arg);
        return line;
    }
}

TEST(WinOffice, TheShellLaneIsAnApartmentForTheShellsObjects)
{
    JobLanes lanes(2);
    std::mutex m;
    std::condition_variable cv;
    bool done = false, sta = false;
    lanes.For(JobLane::Shell).Submit([&](std::stop_token) {
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        sta = SUCCEEDED(CoGetApartmentType(&type, &qualifier)) && type == APTTYPE_STA;
        std::scoped_lock lock(m);
        done = true;
        cv.notify_all();
    });
    std::unique_lock lock(m);
    ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(10), [&] { return done; }));
    EXPECT_TRUE(sta);
}

TEST(WinOffice, LibreOfficeCommandLine)
{
    // Quoted the way every child process's arguments are (Media.h: QuoteArg): only where needed.
    EXPECT_EQ(CommandLine(L"C:\\Program Files\\LO\\soffice.exe", LibreOfficeArguments(L"file:///C:/p", L"C:\\Temp\\out", L"C:\\Docs\\a b.pptx")),
              L"\"C:\\Program Files\\LO\\soffice.exe\" --headless --invisible --norestore --nologo --nodefault --nolockcheck --nofirststartwizard "
              L"-env:UserInstallation=file:///C:/p --convert-to pdf --outdir C:\\Temp\\out \"C:\\Docs\\a b.pptx\"");
    // soffice gets exactly these arguments back, and a trailing backslash does not escape a closing quote.
    const auto line = CommandLine(L"C:\\LO\\soffice.exe", LibreOfficeArguments(L"file:///C:/My%20p", L"C:\\Temp\\a b\\", L"C:\\Docs\\a \"b\".pptx"));
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(line.c_str(), &argc);
    ASSERT_NE(argv, nullptr);
    const std::vector<std::wstring> args(argv, argv + argc);
    LocalFree(argv);
    ASSERT_EQ(args.size(), 14u);
    EXPECT_EQ(args[0], L"C:\\LO\\soffice.exe");
    EXPECT_EQ(args[8], L"-env:UserInstallation=file:///C:/My%20p");
    EXPECT_EQ(args[12], L"C:\\Temp\\a b\\");
    EXPECT_EQ(args[13], L"C:\\Docs\\a \"b\".pptx");
}
