#pragma once
#include <memory>
#include <string>
#include <vector>

// One run of a program that isn't ours (LibreOffice), with everything it starts. Nothing of it is seen, it
// runs at a lower priority, and all of it ends with this object at the latest.
namespace sd::platform
{
    class ProgramRun
    {
    public:
        ProgramRun();
        ~ProgramRun();
        ProgramRun(const ProgramRun&) = delete;
        ProgramRun& operator=(const ProgramRun&) = delete;

        // Starts `exe` with `args`, in its own folder on Windows. False, with `error`, when it can't.
        bool Start(const std::wstring& exe, const std::vector<std::wstring>& args, std::wstring& error);
        bool Running();       // it, or anything it started
        void End();           // all of it, now
        unsigned ExitCode();  // the program's own, once it has ended

    private:
        struct State;
        std::unique_ptr<State> m;
    };
}
