#include "Tray.h"
#include "Log.h"
#include "Messages.h"
#include "TrayIcon.h"
#include "resource.h"

#include <shellscalingapi.h>
#include <wil/resource.h>

#include <algorithm>

namespace sd
{
    namespace
    {
        // Identify the icon by (hwnd, uID) rather than by GUID: a GUID-registered icon is bound to the
        // exe's path, and running a second build from another folder would then fail to add it.
        constexpr UINT kIconId = 1;

        template <size_t N>
        void Copy(wchar_t (&dst)[N], std::wstring_view src)
        {
            const size_t n = std::min(src.size(), N - 1);
            std::copy_n(src.data(), n, dst);
            dst[n] = L'\0';
        }

        // The taskbar's theme, which can differ from the apps' (Windows' "Choose your default Windows
        // mode"). No value (Windows 10 before 1903): the taskbar is dark.
        bool LightTaskbar()
        {
            DWORD value = 0, size = sizeof(value);
            return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
                   value != 0;
        }

        // The notification area is on the primary taskbar; its icons are sized for that monitor's DPI.
        UINT TaskbarDpi()
        {
            const HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
            const HMONITOR monitor = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY)
                                             : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            UINT dpiX = 96, dpiY = 96;
            if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)))
                return 96;
            return dpiX;
        }
    }

    NOTIFYICONDATAW Tray::Base(UINT flags) const
    {
        NOTIFYICONDATAW nid{ sizeof(nid) };
        nid.hWnd = m_owner;
        nid.uID = kIconId;
        nid.uFlags = flags;
        return nid;
    }

    bool Tray::Add(HWND owner, std::wstring_view tip)
    {
        m_owner = owner;
        m_tip = tip;
        return Readd();
    }

    bool Tray::LoadGlyph()
    {
        const auto pick = trayicon::For(LightTaskbar(), TaskbarDpi());
        if (m_icon && pick.resource == m_resource && pick.size == m_size)
            return false;
        // The exact image from the resource, so nothing is rescaled on our side.
        wil::unique_hicon icon(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(pick.resource), IMAGE_ICON,
                                                             pick.size, pick.size, LR_DEFAULTCOLOR)));
        if (!icon)
        {
            log::Warn(L"tray: could not load icon {} at {} px", pick.resource, pick.size);
            return false;
        }
        m_icon = std::move(icon);
        m_resource = pick.resource;
        m_size = pick.size;
        return true;
    }

    void Tray::Refresh()
    {
        if (!LoadGlyph() || !m_added)
            return;
        auto nid = Base(NIF_ICON);
        nid.hIcon = m_icon.get();
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    bool Tray::Readd()
    {
        LoadGlyph();   // Explorer also restarts when the display's scale changes
        auto nid = Base(NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP);
        nid.uCallbackMessage = msg::TrayCallback;
        nid.hIcon = m_icon.get();
        Copy(nid.szTip, m_tip);
        Shell_NotifyIconW(NIM_DELETE, &nid);   // harmless if not present
        m_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
        if (m_added)
        {
            // Version 4: the callback's LOWORD(lParam) is the event (WM_CONTEXTMENU, NIN_BALLOONUSERCLICK...)
            // and wParam carries the anchor point.
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
        }
        else
        {
            log::Warn(L"tray: NIM_ADD failed (Explorer not ready yet?)");
        }
        return m_added;
    }

    void Tray::Remove()
    {
        if (!m_added)
            return;
        auto nid = Base(0);
        Shell_NotifyIconW(NIM_DELETE, &nid);
        m_added = false;
    }

    void Tray::SetTip(std::wstring_view tip)
    {
        m_tip = tip;
        auto nid = Base(NIF_TIP | NIF_SHOWTIP);
        Copy(nid.szTip, m_tip);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void Tray::Balloon(std::wstring_view title, std::wstring_view text, DWORD infoFlags)
    {
        auto nid = Base(NIF_INFO);
        Copy(nid.szInfoTitle, title);   // 63 chars max
        Copy(nid.szInfo, text);         // 255 chars max
        nid.dwInfoFlags = infoFlags;
        if (!Shell_NotifyIconW(NIM_MODIFY, &nid))
            log::Warn(L"tray: balloon failed");
    }

    void Tray::ShowMenu(POINT anchor, bool startWithWindows, const Appearance& appearance, const TrayExtras& extras)
    {
        wil::unique_hmenu menu = TrayPopupMenu(BuildTrayMenu(startWithWindows, appearance, extras));
        if (!menu)
            return;

        // Known shell quirk: the owner must be foreground or the menu will not close when you click
        // elsewhere, and posting WM_NULL afterwards makes the second right-click work.
        SetForegroundWindow(m_owner);
        TrackPopupMenuEx(menu.get(), TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, anchor.x, anchor.y, m_owner, nullptr);
        PostMessageW(m_owner, WM_NULL, 0, 0);
    }
}
