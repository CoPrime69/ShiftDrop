// One conversion by LibreOffice, the same on every system: a profile of our own, a folder for what it writes,
// a time limit, and the PDF into our staging file. How a program is run is platform/ProgramRun.h's.
#include "officebridge/OfficeBridge.h"
#include "Log.h"
#include "PathUtil.h"
#include "TempPath.h"
#include "platform/Clock.h"
#include "platform/Errors.h"
#include "platform/ProgramRun.h"
#include "platform/Staging.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <thread>

namespace sd::office
{
    Outcome ConvertWithLibreOffice(const std::wstring& soffice, const Job& job)
    {
        Outcome result;
        // Our own profile: LibreOffice hands a conversion to an instance already running on the
        // same profile, which then ignores --headless and may never write the file.
        if (log::AppDataFolder().empty())
        {
            result.error = L"cannot find the local app data folder";
            return result;
        }
        const auto profile = std::filesystem::path(log::AppDataFolder()) / L"libreoffice";
        std::error_code ec;
        std::filesystem::create_directories(profile, ec);

        const TempFolder temp;   // where soffice writes the PDF; removed with it
        if (!temp.Ok())
        {
            result.error = L"cannot create a temporary folder";
            return result;
        }
        const std::filesystem::path outDir(temp.Path());

        // LibreOffice needs its profile and the user's file, so it is no sandboxed child; it and what it
        // starts never outlive us.
        platform::ProgramRun program;
        if (!program.Start(soffice, LibreOfficeArguments(FileUrl(profile.wstring()), outDir.wstring(), job.source), result.error))
            return result;
        if (job.progress)
            job.progress(0.1);

        const uint64_t started = platform::MonotonicMilliseconds();
        bool timedOut = false;
        while (program.Running())
        {
            if (job.stop.stop_requested())
            {
                result.cancelled = true;
                break;
            }
            if (platform::MonotonicMilliseconds() - started > job.timeoutMs)
            {
                timedOut = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (result.cancelled || timedOut)
        {
            program.End();
            result.error = result.cancelled ? L"cancelled" : std::format(L"LibreOffice took longer than {} minutes", job.timeoutMs / 60000);
            return result;
        }

        const auto produced = outDir / (std::filesystem::path(job.source).stem().wstring() + L".pdf");
        if (FileSize(produced.wstring()) == 0)   // missing or empty
        {
            result.error = std::format(L"LibreOffice could not convert the file (exit code {})", program.ExitCode());
            return result;
        }
        // Into our staging file (which we created and own).
        if (!platform::CopyFileInto(produced.wstring(), job.output))
        {
            result.error = std::format(L"cannot write the PDF (error {})", platform::LastErrorCode() & 0xFFFF);
            return result;
        }
        if (job.progress)
            job.progress(1.0);
        result.ok = true;
        return result;
    }
}
