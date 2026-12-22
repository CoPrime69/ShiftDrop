// The Linux side of officebridge/OfficeBridge.h: whether LibreOffice is installed. Microsoft Office is Windows'
// alone.
#include "officebridge/OfficeBridge.h"
#include "Utf.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>

namespace sd::office
{
    namespace
    {
        bool Runs(const std::string& path)
        {
            std::error_code ec;
            return std::filesystem::is_regular_file(path, ec) && access(path.c_str(), X_OK) == 0;
        }

        std::wstring FindSoffice()
        {
            const char* path = std::getenv("PATH");
            const std::string_view folders = path ? path : "/usr/local/bin:/usr/bin";
            for (size_t at = 0; at <= folders.size();)
            {
                const size_t end = std::min(folders.find(':', at), folders.size());
                // An empty or a relative folder is the current one, which can be anyone's.
                if (const auto folder = folders.substr(at, end - at); folder.starts_with('/'))
                    for (const char* name : { "/soffice", "/libreoffice" })
                        if (const auto exe = std::string(folder) + name; Runs(exe))
                            return Widen(exe);
                at = end + 1;
            }
            // The packages from libreoffice.org don't all put themselves on the PATH: /opt/libreoffice26.8/...
            std::string newest;
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator("/opt", ec))
                if (entry.path().filename().string().starts_with("libreoffice"))
                    if (const auto exe = (entry.path() / "program" / "soffice").string(); Runs(exe) && exe > newest)
                        newest = exe;
            return Widen(newest);
        }
    }

    Apps DetectApps()
    {
        Apps apps;
        apps.soffice = FindSoffice();
        return apps;
    }

    Outcome ConvertWithOffice(Backend, const Job&)
    {
        return Outcome{ false, false, L"Microsoft Office is on Windows only" };
    }
}
