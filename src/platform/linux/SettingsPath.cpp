// Where settings.ini lives on Linux: ~/.config/ShiftDrop (Xdg.h). log::Init creates the folder.
#include "Settings.h"
#include "platform/linux/Xdg.h"

namespace sd
{
    std::wstring SettingsPath()
    {
        return platform::XdgFolder(platform::XdgKind::Config) + L"/settings.ini";
    }
}
