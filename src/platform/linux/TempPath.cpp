// The Linux version of src/TempPath.cpp. Scratch files go in ~/.cache/ShiftDrop/tmp (Xdg.h), on disk:
// Fedora's /tmp is in memory, and a video's or a PDF's scratch files can be large. Every folder made
// here is this user's alone (0700).
#include "Brand.h"
#include "TempPath.h"
#include "Utf.h"
#include "platform/linux/Xdg.h"

#include <atomic>
#include <filesystem>
#include <format>
#include <random>
#include <sys/stat.h>
#include <unistd.h>

namespace sd
{
    std::wstring TempDirectory()
    {
        const auto cache = platform::XdgFolder(platform::XdgKind::Cache);
        if (cache.empty())
            return {};
        const auto folder = cache + L"/tmp";
        return platform::MakeFolders(folder) ? folder + L"/" : std::wstring();
    }

    std::wstring TempFilePath(std::wstring_view tag, std::wstring_view extension)
    {
        thread_local std::mt19937_64 rng{ std::random_device{}() };
        const auto r = rng();
        return std::format(L"{}" SD_NAME L"-{}-{:08x}{:04x}{}", TempDirectory(), tag, static_cast<uint32_t>(r), static_cast<uint16_t>(r >> 32),
                           extension);
    }

    TempFolder::TempFolder()
    {
        const auto temp = TempDirectory();
        if (temp.empty())
            return;
        static std::atomic<unsigned> counter{ 0 };
        thread_local std::mt19937 rng{ std::random_device{}() };
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const auto candidate = std::format(L"{}" SD_NAME L"-{}-{}-{:06x}", temp, getpid(), counter++, rng() & 0xFFFFFF);
            if (mkdir(Narrow(candidate).c_str(), 0700) == 0)
            {
                m_path = candidate;
                return;
            }
        }
    }

    std::wstring TempFolder::File(const std::wstring& name) const
    {
        return m_path + L"/" + name;
    }

    TempFolder::~TempFolder()
    {
        if (m_path.empty())
            return;
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(Narrow(m_path)), ec);
    }
}
