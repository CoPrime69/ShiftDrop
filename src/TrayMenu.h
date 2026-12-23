#pragma once
#include "Brand.h"
#include "Settings.h"
#include "platform/WinTypes.h"

#include <string>
#include <vector>

// The tray icon's menu as data: what is in it, in what order, ticked or not. Windows makes its popup
// menu from it (TrayPopupMenu.cpp); another platform shows the same entries its own way.
namespace sd
{
    // A checkable tray-menu entry a feature adds (shown above "Start with Windows").
    struct TrayToggle
    {
        UINT id = 0;
        std::wstring text;
        bool checked = false;
    };

    // A submenu with one radio-checked choice a feature adds (shown under Style).
    struct TrayChoice
    {
        std::wstring text;                 // the submenu's name
        UINT baseId = 0;                   // item i sends baseId + i
        std::vector<std::wstring> items;
        int checked = 0;
    };

    // What features add to the tray menu.
    struct TrayExtras
    {
        bool shelf = false;                // "Show Float shelf"
        bool shelfOn = false;              // ...ticked: the shelf is switched on
        std::vector<TrayChoice> choices;
        std::vector<TrayToggle> toggles;
        std::wstring update;               // "Update to 0.7.1…" (IDM_UPDATE) at the top, or empty
    };

    // One entry of the tray menu.
    struct TrayMenuItem
    {
        enum class Kind
        {
            Command,     // sends `id` when chosen
            Separator,
            Submenu,     // shows `children`
        };
        Kind kind = Kind::Command;
        UINT id = 0;               // the IDM_* it sends; 0 for one that sends nothing
        std::wstring text;
        bool enabled = true;
        bool checked = false;      // ticked
        bool radio = false;        // one of a group in its submenu: the checked one shows a dot
        bool isDefault = false;    // the menu's default entry, shown in bold
        std::vector<TrayMenuItem> children;
    };

    // The two entries that name the platform, in Windows' words; another platform gives its own.
    struct TrayWords
    {
        std::wstring hint = L"" SD_NAME L": drag a file, press Shift, scroll for sections";   // the first line, greyed
        std::wstring startup = L"Start with Windows";
    };

    // The tray menu, for whether ShiftDrop starts with Windows, the wheel's look and what features add.
    std::vector<TrayMenuItem> BuildTrayMenu(bool startWithWindows, const Appearance& appearance, const TrayExtras& extras,
                                            const TrayWords& words = {});
}
