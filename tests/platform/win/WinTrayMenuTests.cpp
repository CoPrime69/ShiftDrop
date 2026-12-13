// The tray's popup menu made from the shared model (TrayPopupMenu, TrayMenu.h) is the very menu
// Tray::ShowMenu built before the model, item for item: type, state, id, text, default entry and
// submenus. OldMenu is that code, kept here as the reference.
#include "Brand.h"
#include "Tray.h"
#include "resource.h"

#include <gtest/gtest.h>

#include <string>

using namespace sd;

namespace
{
    // Tray::ShowMenu's menu before TrayMenu.h, unchanged but for not showing it.
    wil::unique_hmenu OldMenu(bool startWithWindows, const Appearance& appearance, const TrayExtras& extras)
    {
        wil::unique_hmenu menu(CreatePopupMenu());
        if (!menu)
            return menu;
        AppendMenuW(menu.get(), MF_STRING | MF_GRAYED, 0, L"" SD_NAME L": drag a file, press Shift, scroll for sections");
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        if (!extras.update.empty())
        {
            // An update to offer: first, in bold (the menu's default item).
            AppendMenuW(menu.get(), MF_STRING, IDM_UPDATE, extras.update.c_str());
            SetMenuDefaultItem(menu.get(), IDM_UPDATE, FALSE);
            AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        }
        // Size and Style submenus, each with a radio-style check on the current choice.
        wil::unique_hmenu size(CreatePopupMenu()), style(CreatePopupMenu());
        const wchar_t* sizes[] = { L"Auto (fits the screen)", L"Small", L"Medium", L"Large" };
        for (int i = 0; i < 4; ++i)
            AppendMenuW(size.get(), MF_STRING, IDM_SIZE_BASE + i, sizes[i]);
        CheckMenuRadioItem(size.get(), IDM_SIZE_BASE, IDM_SIZE_BASE + 3, IDM_SIZE_BASE + static_cast<UINT>(appearance.size), MF_BYCOMMAND);
        AppendMenuW(style.get(), MF_STRING, IDM_STYLE_BASE + 0, L"Solid");
        AppendMenuW(style.get(), MF_STRING, IDM_STYLE_BASE + 1, L"Glass");
        CheckMenuRadioItem(style.get(), IDM_STYLE_BASE, IDM_STYLE_BASE + 1, IDM_STYLE_BASE + static_cast<UINT>(appearance.style), MF_BYCOMMAND);
        // The menu takes ownership of submenus appended with MF_POPUP and destroys them with itself.
        AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(size.release()), L"Size");
        AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(style.release()), L"Style");
        for (const auto& c : extras.choices)
        {
            wil::unique_hmenu sub(CreatePopupMenu());
            if (!sub || c.items.empty())
                continue;
            for (size_t i = 0; i < c.items.size(); ++i)
                AppendMenuW(sub.get(), MF_STRING, c.baseId + static_cast<UINT>(i), c.items[i].c_str());
            CheckMenuRadioItem(sub.get(), c.baseId, c.baseId + static_cast<UINT>(c.items.size()) - 1, c.baseId + static_cast<UINT>(c.checked), MF_BYCOMMAND);
            AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(sub.release()), c.text.c_str());
        }
        // Then the windows and the shelf, as the brand kit groups the menu.
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        if (extras.shelf)
            AppendMenuW(menu.get(), MF_STRING | (extras.shelfOn ? MF_CHECKED : MF_UNCHECKED), IDM_SHOW_SHELF, L"Show Float shelf");
        AppendMenuW(menu.get(), MF_STRING, IDM_HISTORY, L"History\x2026");
        AppendMenuW(menu.get(), MF_STRING, IDM_SETTINGS, L"Settings\x2026");
        AppendMenuW(menu.get(), MF_STRING, IDM_OPEN_RECIPES, L"Open recipes folder");
        AppendMenuW(menu.get(), MF_STRING, IDM_OPEN_LOGS, L"Open logs folder");
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        for (const auto& t : extras.toggles)
            AppendMenuW(menu.get(), MF_STRING | (t.checked ? MF_CHECKED : MF_UNCHECKED), t.id, t.text.c_str());
        AppendMenuW(menu.get(), MF_STRING | (startWithWindows ? MF_CHECKED : MF_UNCHECKED), IDM_START_WITH_WINDOWS, L"Start with Windows");
        AppendMenuW(menu.get(), MF_STRING, IDM_QUIT, L"Quit");
        return menu;
    }

    // The two menus hold the same entries, with the same type, state, id and text, and the same
    // default; submenus likewise. `where` names the place for the failure message.
    void ExpectSame(HMENU expected, HMENU actual, const std::string& where)
    {
        const int count = GetMenuItemCount(expected);
        ASSERT_EQ(GetMenuItemCount(actual), count) << where;
        EXPECT_EQ(GetMenuDefaultItem(actual, FALSE, 0), GetMenuDefaultItem(expected, FALSE, 0)) << where;
        for (int i = 0; i < count; ++i)
        {
            const auto info = [](HMENU m, int at, wchar_t* text, UINT size) {
                MENUITEMINFOW mii{ sizeof(mii) };
                mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING | MIIM_SUBMENU;
                mii.dwTypeData = text;
                mii.cch = size;
                GetMenuItemInfoW(m, static_cast<UINT>(at), TRUE, &mii);
                return mii;
            };
            wchar_t a[256] = {}, b[256] = {};
            const auto e = info(expected, i, a, 256);
            const auto g = info(actual, i, b, 256);
            const auto here = where + " item " + std::to_string(i);
            EXPECT_EQ(g.fType, e.fType) << here;
            EXPECT_EQ(g.fState, e.fState) << here;
            if (!e.hSubMenu)   // a submenu entry's id is its HMENU, which differs between the two menus
                EXPECT_EQ(g.wID, e.wID) << here;
            EXPECT_EQ(std::wstring(b), std::wstring(a)) << here;
            ASSERT_EQ(g.hSubMenu != nullptr, e.hSubMenu != nullptr) << here;
            if (e.hSubMenu)
                ExpectSame(e.hSubMenu, g.hSubMenu, here);
        }
    }

    void Compare(bool startWithWindows, const Appearance& appearance, const TrayExtras& extras, const std::string& name)
    {
        const auto before = OldMenu(startWithWindows, appearance, extras);
        const auto after = TrayPopupMenu(BuildTrayMenu(startWithWindows, appearance, extras));
        ASSERT_TRUE(before && after);
        ExpectSame(before.get(), after.get(), name);
    }
}

TEST(WinTrayMenu, TheSameMenuAsBefore)
{
    Compare(false, Appearance{}, TrayExtras{}, "plain");

    Appearance look;
    look.size = WheelSize::Medium;
    look.style = Style::Glass;
    Compare(true, look, TrayExtras{}, "checked");

    TrayExtras extras;
    extras.update = L"Update to 0.8.0\x2026";
    extras.shelf = true;
    extras.shelfOn = true;
    extras.choices.push_back(TrayChoice{ L"Text recognition language", IDM_OCR_BASE, { L"Automatic", L"English", L"Deutsch" }, 2 });
    extras.choices.push_back(TrayChoice{ L"Save browser drops to", IDM_VIRTUAL_BASE, { L"Downloads", L"Desktop" }, 0 });
    extras.choices.push_back(TrayChoice{ L"Empty", 41000, {}, 0 });
    extras.toggles.push_back(TrayToggle{ IDM_EXPLORER_HOTKEY, L"Explorer hotkey", true });
    extras.toggles.push_back(TrayToggle{ IDM_SHELL_MENU, L"Explorer menu", false });
    Compare(false, look, extras, "everything");

    extras.shelfOn = false;
    extras.update.clear();
    extras.choices[0].checked = 7;   // out of range: nothing ticked, in both
    extras.choices[1].checked = -1;
    Compare(true, Appearance{}, extras, "out of range");
}
