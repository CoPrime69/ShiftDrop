#include "sandbox/Worker.h"
#include "archive/ArchiveSource.h"

namespace sd::sandbox
{
    int WorkerMain(const std::vector<std::wstring>& args)
    {
        if (!PrepareWorker(args))
            return 4;
        if (args.empty())
            return 2;
        const std::vector<std::wstring> rest(args.begin() + 1, args.end());
        if (args[0] == L"archive-read")
            return archive::RunReadJob(rest);
        return 2;
    }
}
