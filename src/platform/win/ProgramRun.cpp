// The Win32 side of platform/ProgramRun.h: a plain child in a kill-on-close job (sandbox/Sandbox.h).
#include "platform/ProgramRun.h"
#include "Media.h"
#include "sandbox/Sandbox.h"

#include <windows.h>

#include <filesystem>

namespace sd::platform
{
    struct ProgramRun::State
    {
        sandbox::Process launched;
    };

    ProgramRun::ProgramRun() : m(std::make_unique<State>()) {}
    ProgramRun::~ProgramRun() = default;   // the job ends it

    bool ProgramRun::Start(const std::wstring& exe, const std::vector<std::wstring>& args, std::wstring& error)
    {
        // soffice.exe starts soffice.bin, and it needs its program folder as the current folder and its
        // windows hidden.
        sandbox::LaunchSpec spec;
        spec.exe = exe;
        spec.commandLine = QuoteArg(exe);
        for (const auto& arg : args)
            spec.commandLine += L" " + QuoteArg(arg);
        spec.appContainer = false;
        spec.limits.noChildren = false;
        spec.limits.noUi = false;
        spec.workingDir = std::filesystem::path(exe).parent_path().wstring();
        spec.hideWindow = true;
        m->launched = sandbox::Launch(spec);
        if (!m->launched)
            error = m->launched.error;
        return static_cast<bool>(m->launched);
    }

    bool ProgramRun::Running()
    {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
        return QueryInformationJobObject(m->launched.job.get(), JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr)
                   ? info.ActiveProcesses > 0
                   : WaitForSingleObject(m->launched.process.get(), 0) == WAIT_TIMEOUT;
    }

    void ProgramRun::End()
    {
        TerminateJobObject(m->launched.job.get(), 1);
        WaitForSingleObject(m->launched.process.get(), 5000);
    }

    unsigned ProgramRun::ExitCode()
    {
        DWORD code = 0;
        GetExitCodeProcess(m->launched.process.get(), &code);
        return code;
    }
}
