#include "Brand.h"
#include "Utf.h"
#include "platform/linux/Xdg.h"

#include <cstdlib>
#include <string_view>
#include <sys/stat.h>

namespace sd::platform
{
    std::wstring XdgFolder(XdgKind kind)
    {
        const char* variable = nullptr;
        const char* fallback = nullptr;   // under $HOME, as the spec says
        switch (kind)
        {
        case XdgKind::Config: variable = "XDG_CONFIG_HOME"; fallback = "/.config"; break;
        case XdgKind::Data: variable = "XDG_DATA_HOME"; fallback = "/.local/share"; break;
        case XdgKind::State: variable = "XDG_STATE_HOME"; fallback = "/.local/state"; break;
        case XdgKind::Cache: variable = "XDG_CACHE_HOME"; fallback = "/.cache"; break;
        }
        std::string base;
        // The spec ignores a relative path in the variable.
        if (const char* value = std::getenv(variable); value && value[0] == '/')
            base = value;
        else if (const char* home = std::getenv("HOME"); home && home[0] == '/')
            base = std::string(home) + fallback;
        else
            return {};
        while (base.size() > 1 && base.back() == '/')
            base.pop_back();
        return Widen(base) + L"/" SD_APPDATA_FOLDER;
    }

    bool MakeFolders(const std::wstring& path)
    {
        const auto bytes = Narrow(path);
        struct stat st{};
        if (stat(bytes.c_str(), &st) == 0)
            return S_ISDIR(st.st_mode);
        if (const auto slash = bytes.rfind('/'); slash != std::string::npos && slash > 0)
            MakeFolders(Widen(std::string_view(bytes).substr(0, slash)));
        mkdir(bytes.c_str(), 0700);   // may fail because another thread made it first: check what is there
        return stat(bytes.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    }
}
