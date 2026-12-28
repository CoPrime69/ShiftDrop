#include "archive/ArchiveSource.h"
#include "archive/EntryPipe.h"
#include "Log.h"
#include "platform/Files.h"
#include "sandbox/ArchiveWorker.h"

#include <algorithm>
#include <cwchar>
#include <format>
#include <mutex>

namespace sd::archive
{
    namespace
    {
        // The worker's job limits. Archive formats need little memory (7z/LZMA2 at most a few hundred
        // MB for its dictionary); anything far beyond that is a decompression bomb or a bug.
        constexpr uint64_t kWorkerMemory = 2ull << 30;
        constexpr uint64_t kWorkerCpuSeconds = 2 * 60 * 60;

        Result InProcess(platform::File& file, const ReadOptions& options, IEntrySink& sink, std::stop_token stop, const std::function<void(double)>& progress,
                         const PasswordFn& password)
        {
            return ReadArchive(file, options, sink, [&](uint64_t consumed) {
                if (progress && options.inputSize > 0)
                    progress(std::min(1.0, static_cast<double>(consumed) / static_cast<double>(options.inputSize)));
                return !stop.stop_requested();
            }, password);
        }
    }

    Result ReadEntries(const std::wstring& path, Kind kind, const Limits& limits, IEntrySink& sink, std::stop_token stop,
                       const std::function<void(double)>& progress, ReadMode* mode, const PasswordFn& password)
    {
        auto file = platform::OpenToRead(path, true);
        if (!file)
            return Fail(Status::Io, std::format(L"cannot open the archive ({})", platform::WhyFailed()));
        const ReadOptions options{ kind, limits, file.Size() };

        const auto worker = sandbox::WorkerPath();
        if (worker.empty())
        {
            static std::once_flag once;
            std::call_once(once, [] { log::Warn(L"archive: no worker exe; reading archives inside the app process (not sandboxed)"); });
            if (mode)
                *mode = ReadMode::InProcess;
            return InProcess(file, options, sink, stop, progress, password);
        }

        sandbox::ArchiveWorker child;
        const auto rest = std::format(L"--kind {} --size {} --max-bytes {} --max-entries {}", static_cast<int>(kind), options.inputSize, limits.maxTotalBytes,
                                      limits.maxEntries);
        switch (child.Start(worker, file, rest, sandbox::Limits{ kWorkerMemory, kWorkerCpuSeconds, true, true }, sandbox::ArchiveSandboxEnabled()))
        {
        case sandbox::ArchiveWorker::Started::NoPipe: return Fail(Status::Io, std::format(L"cannot create a pipe for the archive worker ({})", child.Error()));
        case sandbox::ArchiveWorker::Started::No: return Fail(Status::Worker, child.Error());
        case sandbox::ArchiveWorker::Started::Yes: break;
        }
        if (mode)
            *mode = child.Sandboxed() ? ReadMode::Sandboxed : ReadMode::Worker;

        // Cancel ends the worker; the pipe then breaks and PumpPipe returns.
        std::stop_callback onStop(stop, [&] { child.Kill(); });
        Result result = PumpPipe(child.Pipe(), sink, [&](uint64_t consumed) {
            if (progress && options.inputSize > 0)
                progress(std::min(1.0, static_cast<double>(consumed) / static_cast<double>(options.inputSize)));
        }, password);
        if (!result.ok())
            child.Kill();   // whatever it is doing, it is no longer wanted
        child.Wait();
        if (stop.stop_requested())
            return Fail(Status::Cancelled, L"cancelled");
        return result;
    }

    int RunReadJob(const std::vector<std::wstring>& args)
    {
        platform::File in, out;
        ReadOptions options;
        for (size_t i = 0; i + 1 < args.size(); i += 2)
        {
            const auto& key = args[i];
            const uint64_t value = std::wcstoull(args[i + 1].c_str(), nullptr, 10);
            if (key == L"--in") in = platform::File(static_cast<intptr_t>(value));
            else if (key == L"--out") out = platform::File(static_cast<intptr_t>(value));
            else if (key == L"--kind") options.kind = static_cast<Kind>(value);
            else if (key == L"--size") options.inputSize = value;
            else if (key == L"--max-bytes") options.limits.maxTotalBytes = value;
            else if (key == L"--max-entries") options.limits.maxEntries = value;
        }
        if (!in || !out)
            return 2;
        PipeWriter writer(out);
        uint64_t lastSent = 0;
        const Result r = ReadArchive(
            in, options, writer,
            [&](uint64_t consumed) {
                // A progress frame per 256 KiB of archive is plenty; the parent kills us to cancel.
                if (consumed - lastSent >= (256u << 10))
                {
                    lastSent = consumed;
                    return writer.Progress(consumed);
                }
                return true;
            },
            [&](bool wrong, Secret& password) { return writer.AskPassword(wrong, password); });
        return writer.Finish(r) ? 0 : 3;
    }
}
