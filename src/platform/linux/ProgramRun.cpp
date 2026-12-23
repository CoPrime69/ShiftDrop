// The Linux side of platform/ProgramRun.h: a child in a process group of its own (Spawn.h), which what it
// starts joins.
#include "platform/ProgramRun.h"
#include "Utf.h"
#include "platform/linux/Spawn.h"

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sd::platform
{
    namespace
    {
        // Whether any process of `group` is still alive. What the program started and left behind is taken in
        // by process 1; in a container that one may never do it, and the dead then stay in the group for good.
        bool AnyAlive(pid_t group)
        {
            if (kill(-group, 0) != 0 && errno == ESRCH)
                return false;
            std::error_code ec;
            std::filesystem::directory_iterator processes("/proc", ec);
            if (ec)
                return true;   // can't tell the dead from the living
            for (; processes != std::filesystem::directory_iterator(); processes.increment(ec))
            {
                const auto name = processes->path().filename().string();
                if (name.find_first_not_of("0123456789") != std::string::npos)
                    continue;
                std::ifstream file(processes->path() / "stat");
                std::string stat;
                std::getline(file, stat, '\0');
                // "pid (name) state parent group ...", and the name can have anything in it, ')' too.
                const size_t end = stat.rfind(')');
                char state = 0;
                long parent = 0, of = 0;
                if (end != std::string::npos && std::sscanf(stat.c_str() + end + 1, " %c %ld %ld", &state, &parent, &of) == 3 && of == group &&
                    state != 'Z' && state != 'X')
                    return true;
            }
            return static_cast<bool>(ec);
        }
    }

    struct ProgramRun::State
    {
        pid_t group = -1;      // the child's pid too; -1 once nothing of the group is alive, and the number may be another's
        bool childEnded = false;
        int status = 0;

        // Takes in the child's end, if it has ended. Its number stays the group's while anyone is in it.
        void Look()
        {
            if (group > 0 && !childEnded && waitpid(group, &status, WNOHANG) == group)
                childEnded = true;
            if (group > 0 && childEnded && !AnyAlive(group))
                group = -1;
        }
    };

    ProgramRun::ProgramRun() : m(std::make_unique<State>()) {}
    ProgramRun::~ProgramRun() { End(); }

    bool ProgramRun::Start(const std::wstring& exe, const std::vector<std::wstring>& args, std::wstring& error)
    {
        const int nothing = open("/dev/null", O_RDWR | O_CLOEXEC);
        const int files[] = { nothing, nothing, nothing };
        std::vector<std::string> words{ Narrow(exe) };
        for (const auto& arg : args)
            words.push_back(Narrow(arg));
        std::vector<char*> argv;
        for (auto& word : words)
            argv.push_back(word.data());
        argv.push_back(nullptr);
        m->group = Spawn(words[0], argv, files, exe.substr(exe.rfind(L'/') + 1), error);
        if (nothing >= 0)
            close(nothing);
        return m->group > 0;
    }

    bool ProgramRun::Running()
    {
        m->Look();
        return m->group > 0;
    }

    void ProgramRun::End()
    {
        // Every one of them, and then until the last is gone (a few milliseconds).
        for (int waited = 0; Running() && waited < 5000; waited += 5)
        {
            kill(-m->group, SIGKILL);
            poll(nullptr, 0, 5);
        }
    }

    unsigned ProgramRun::ExitCode()
    {
        m->Look();
        return WIFEXITED(m->status) ? static_cast<unsigned>(WEXITSTATUS(m->status)) : 128u + static_cast<unsigned>(WTERMSIG(m->status));
    }
}
