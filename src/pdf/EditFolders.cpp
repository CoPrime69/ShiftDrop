#include "pdf/EditFolders.h"
#include "Brand.h"
#include "Log.h"
#include "TempPath.h"
#include "platform/Clock.h"
#include "platform/Process.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>

namespace sd::pdf
{
    namespace
    {
        std::filesystem::path Root()
        {
            const auto temp = TempDirectory();
            return temp.empty() ? std::filesystem::path() : std::filesystem::path(temp) / (SD_NAME L" pages");
        }
    }

    std::wstring NewEditFolder()
    {
        const auto root = Root();
        if (root.empty())
            return {};
        static std::atomic<unsigned> serial{ 0 };
        std::error_code ec;
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const auto folder = root / std::format(L"{}-{}-{}", platform::CurrentProcessId(), platform::MonotonicMilliseconds(), ++serial);
            std::filesystem::create_directories(root, ec);
            if (std::filesystem::create_directory(folder, ec))
                return folder.wstring();
        }
        log::Warn(L"pages: no folder for edited pages under {}", root.wstring());
        return {};
    }

    void RemoveEditFolder(const std::wstring& folder)
    {
        if (folder.empty())
            return;
        // Only ever a folder this file made.
        const auto root = Root();
        if (root.empty() || std::filesystem::path(folder).parent_path() != root)
            return;
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }

    void RemoveOldEditFolders()
    {
        const auto root = Root();
        std::error_code ec;
        if (root.empty() || !std::filesystem::is_directory(root, ec))
            return;
        const auto now = std::filesystem::file_time_type::clock::now();
        for (const auto& entry : std::filesystem::directory_iterator(root, ec))
        {
            std::error_code e;
            const auto when = entry.last_write_time(e);
            if (!e && entry.is_directory(e) && now - when > std::chrono::hours(24))
                std::filesystem::remove_all(entry.path(), e);
        }
    }

    std::wstring EditFileStem(const std::wstring& folder, bool result, unsigned serial, size_t n)
    {
        return (std::filesystem::path(folder) / std::format(L"{} {}-{}", result ? L"edit" : L"page", serial, n)).wstring();
    }

    unsigned FreeEditSerial(const std::wstring& folder, unsigned after)
    {
        unsigned used = after;
        std::error_code ec;
        if (!folder.empty())
            for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
            {
                const std::wstring name = entry.path().filename().wstring();
                if (!name.starts_with(L"page ") && !name.starts_with(L"edit "))
                    continue;
                unsigned serial = 0;
                size_t i = 5;
                for (; i < name.size() && i < 14 && name[i] >= L'0' && name[i] <= L'9'; ++i)
                    serial = serial * 10 + static_cast<unsigned>(name[i] - L'0');
                if (i > 5 && i < name.size() && name[i] == L'-')
                    used = std::max(used, serial);
            }
        return used + 1;
    }
}
