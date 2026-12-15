// The Linux version of src/Log.cpp. The log is ~/.local/state/ShiftDrop/shiftdrop-YYYYMMDD.log;
// AppDataFolder() is ~/.local/share/ShiftDrop, where the history and recipes go. Init also makes
// ~/.config/ShiftDrop for settings.ini (Xdg.h).
#include "Log.h"
#include "Utf.h"
#include "platform/linux/Xdg.h"

#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/time.h>
#include <unistd.h>

namespace sd::log
{
    namespace
    {
        std::mutex g_mutex;
        std::wstring g_appData;
        std::wstring g_folder;
        int g_file = -1;
        int g_fileDay = 0;   // day of the month the open file belongs to; 0 = none open

        void OpenForToday(const std::tm& now)
        {
            if (g_file >= 0)
                close(g_file);
            const auto name = std::format(L"{}/shiftdrop-{:04}{:02}{:02}.log", g_folder, now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
            // O_APPEND makes every write an atomic append; tail -f can follow it while we run.
            g_file = open(Narrow(name).c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
            g_fileDay = g_file >= 0 ? now.tm_mday : 0;
        }
    }

    void Init()
    {
        std::scoped_lock lock(g_mutex);
        // Called again (the tests do), the next line opens a file in the folders read now.
        if (g_file >= 0)
            close(g_file);
        g_file = -1;
        g_fileDay = 0;
        g_appData = platform::XdgFolder(platform::XdgKind::Data);
        g_folder = platform::XdgFolder(platform::XdgKind::State);
        platform::MakeFolders(g_appData);
        platform::MakeFolders(g_folder);
        platform::MakeFolders(platform::XdgFolder(platform::XdgKind::Config));
    }

    const std::wstring& AppDataFolder() { return g_appData; }
    const std::wstring& Folder() { return g_folder; }

    void Write(std::wstring_view level, std::wstring_view text)
    {
        timeval tv{};
        gettimeofday(&tv, nullptr);
        std::tm now{};
        localtime_r(&tv.tv_sec, &now);
        const auto line = std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03} [{:5}] [t{}] {}\n", now.tm_year + 1900, now.tm_mon + 1,
                                      now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec, tv.tv_usec / 1000, level, gettid(), text);
        const auto utf8 = Narrow(line);

        std::scoped_lock lock(g_mutex);
        if (g_folder.empty())
            return;
        if (g_fileDay != now.tm_mday)
            OpenForToday(now);
        if (g_file >= 0)
            (void)!write(g_file, utf8.data(), utf8.size());
    }
}
