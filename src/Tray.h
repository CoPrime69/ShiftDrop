#pragma once
#include "Settings.h"
#include "TrayMenu.h"

#include <windows.h>
#include <shellapi.h>
#include <wil/resource.h>

#include <string>
#include <string_view>
#include <vector>

namespace sd
{
    // The popup menu for `items` (TrayMenu.h), with its submenus, ticks, radio checks and default entry.
    wil::unique_hmenu TrayPopupMenu(const std::vector<TrayMenuItem>& items);

    // The notification-area icon, its context menu and balloon notifications.
    // On Windows 10/11 a balloon (NIF_INFO) is shown as a toast attributed to this app.
    class Tray
    {
    public:
        bool Add(HWND owner, std::wstring_view tip);
        bool Readd();   // after Explorer restarts (the "TaskbarCreated" broadcast)
        // The glyph follows the taskbar's light or dark theme and its DPI: call when Windows says
        // either changed (WM_SETTINGCHANGE "ImmersiveColorSet", WM_DPICHANGED, WM_DISPLAYCHANGE).
        void Refresh();
        void Remove();
        void SetTip(std::wstring_view tip);
        void Balloon(std::wstring_view title, std::wstring_view text, DWORD infoFlags = NIIF_INFO);
        // WM_COMMAND with IDM_* goes to the owner window.
        void ShowMenu(POINT anchor, bool startWithWindows, const Appearance& appearance, const TrayExtras& extras = {});

    private:
        NOTIFYICONDATAW Base(UINT flags) const;
        bool LoadGlyph();   // true when the picked glyph changed
        HWND m_owner = nullptr;
        wil::unique_hicon m_icon;
        int m_resource = 0, m_size = 0;   // the glyph m_icon holds
        std::wstring m_tip;
        bool m_added = false;
    };
}
