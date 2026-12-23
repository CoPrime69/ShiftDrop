#include "sandbox/SandboxSettings.h"
#include "Brand.h"
#include "PathUtil.h"
#include "Settings.h"
#include "platform/Ini.h"
#include "platform/Process.h"

#include <atomic>
#include <mutex>

namespace sd::sandbox
{
    namespace
    {
        std::mutex g_mutex;
        std::wstring g_workerPath;          // SetWorkerPath override
        std::atomic<int> g_archives{ -1 };  // -1 = not read from settings.ini yet
        std::atomic<int> g_media{ -1 };

        bool ReadSetting(std::atomic<int>& cache, const wchar_t* key, int fallback)
        {
            int v = cache.load();
            if (v < 0)
            {
                v = platform::ReadIniNumber(SettingsPath(), L"Sandbox", key, fallback) != 0 ? 1 : 0;
                cache = v;
            }
            return v != 0;
        }
    }

    std::wstring WorkerPath()
    {
        {
            std::scoped_lock lock(g_mutex);
            if (!g_workerPath.empty())
                return g_workerPath;
        }
        return EngineExe(L"SHIFTDROP_WORKER", SD_NAME L"Worker" + std::wstring(platform::kProgramExtension));
    }

    void SetWorkerPath(std::wstring path)
    {
        std::scoped_lock lock(g_mutex);
        g_workerPath = std::move(path);
    }

    bool ArchiveSandboxEnabled() { return ReadSetting(g_archives, L"Archives", 1); }
    bool MediaSandboxEnabled() { return ReadSetting(g_media, L"Media", 0); }
    void SetMediaSandbox(bool on) { g_media = on ? 1 : 0; }
    void SetArchiveSandbox(bool on) { g_archives = on ? 1 : 0; }
}
