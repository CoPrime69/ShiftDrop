// The Linux side of sandbox/Worker.h: the worker's arguments, and how it seals itself before its job.
#include "sandbox/Worker.h"
#include "Utf.h"
#include "archive/ArchiveReader.h"
#include "platform/linux/Seal.h"

#include <cerrno>
#include <ctime>
#include <cwchar>
#include <fcntl.h>
#include <iconv.h>
#include <string>
#include <unistd.h>

namespace sd::sandbox
{
    std::vector<std::wstring> WorkerArgs()
    {
        std::string line;
        const int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
        char buffer[4096];
        for (ssize_t n; fd >= 0 && (n = read(fd, buffer, sizeof(buffer))) != 0;)
            if (n > 0)
                line.append(buffer, static_cast<size_t>(n));
            else if (errno != EINTR)
                break;
        if (fd >= 0)
            close(fd);
        std::vector<std::wstring> args;   // each ends with a zero
        for (size_t at = 0; at < line.size();)
        {
            const size_t end = std::min(line.find('\0', at), line.size());
            args.push_back(Widen(std::string_view(line).substr(at, end - at)));
            at = end + 1;
        }
        if (args.size() < 2 || args[1] != L"--sd-worker")
            return {};
        return std::vector<std::wstring>(args.begin() + 2, args.end());
    }

    bool PrepareWorker(const std::vector<std::wstring>& args)
    {
        int out = -1;
        bool seal = false;
        uint64_t memory = 0, cpu = 0;
        for (size_t i = 1; i + 1 < args.size(); i += 2)
        {
            const uint64_t value = std::wcstoull(args[i + 1].c_str(), nullptr, 10);
            if (args[i] == L"--out") out = static_cast<int>(value);
            else if (args[i] == L"--seal") seal = value != 0;
            else if (args[i] == L"--memory") memory = value;
            else if (args[i] == L"--cpu") cpu = value;
        }
        if (out < 0)
            return false;
        platform::LimitThisProcess(memory, cpu);
        // What the libraries load on first use, while files can still be opened: the time zone (ZIP times are
        // local), the list of charsets, and what archives are decrypted with.
        tzset();
        if (const iconv_t names = iconv_open("UTF-8", "UTF-16LE"); names != reinterpret_cast<iconv_t>(-1))
            iconv_close(names);
        archive::PrepareToRead();
        // One byte first, before anything untrusted is read: the layers that hold (ArchiveWorker.cpp).
        const char held = static_cast<char>('0' + (seal ? platform::SealThisProcess() : 0));
        return write(out, &held, 1) == 1;
    }
}
