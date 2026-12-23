// The Win32 side of sandbox/Worker.h: the worker's command line, and what it sets up before its job.
#include "sandbox/Worker.h"

#include <windows.h>

#include <algorithm>
#include <string_view>

namespace sd::sandbox
{
    std::vector<std::wstring> WorkerArgs()
    {
        // Our own split instead of CommandLineToArgvW, which would load shell32 (and its dozens of
        // dependencies) into the worker. The parent writes the program name quoted and every other
        // argument as a plain token.
        const std::wstring_view line = GetCommandLineW();
        size_t i = 0;
        if (!line.empty() && line[0] == L'"')
        {
            const size_t close = line.find(L'"', 1);
            i = close == std::wstring_view::npos ? line.size() : close + 1;
        }
        else
            i = std::min(line.find(L' '), line.size());
        std::vector<std::wstring> tokens;
        while (i < line.size())
        {
            while (i < line.size() && line[i] == L' ')
                ++i;
            const size_t end = std::min(line.find(L' ', i), line.size());
            if (end > i)
                tokens.emplace_back(line.substr(i, end - i));
            i = end;
        }
        if (tokens.empty() || tokens[0] != L"--sd-worker")
            return {};
        return std::vector<std::wstring>(tokens.begin() + 1, tokens.end());
    }

    // The AppContainer is around the worker from its first moment.
    bool PrepareWorker(const std::vector<std::wstring>&)
    {
        // A crash in a parser must end quietly (the parent reports it), never with a dialog.
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        return true;
    }
}
