// The tray menu's contents (TrayMenu.h), the same on every platform: what is in it, in what order,
// and what is ticked.
#include "TrayMenu.h"
#include "Utf.h"
#include "resource.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace sd;
using Kind = TrayMenuItem::Kind;

namespace
{
    // Each entry's text, "-" for a separator and "[name]" for a submenu.
    std::vector<std::wstring> Texts(const std::vector<TrayMenuItem>& menu)
    {
        std::vector<std::wstring> out;
        for (const auto& item : menu)
            out.push_back(item.kind == Kind::Separator ? L"-" : item.kind == Kind::Submenu ? L"[" + item.text + L"]" : item.text);
        return out;
    }

    const TrayMenuItem& Find(const std::vector<TrayMenuItem>& menu, const std::wstring& text)
    {
        for (const auto& item : menu)
            if (item.text == text)
                return item;
        ADD_FAILURE() << "no entry " << Narrow(text);
        static const TrayMenuItem none;
        return none;
    }

    // The index of the checked entry of a radio submenu, -1 for none.
    int Checked(const TrayMenuItem& sub)
    {
        for (size_t i = 0; i < sub.children.size(); ++i)
        {
            EXPECT_TRUE(sub.children[i].radio);
            if (sub.children[i].checked)
                return static_cast<int>(i);
        }
        return -1;
    }
}

TEST(TrayMenu, TheBasicMenu)
{
    const auto menu = BuildTrayMenu(false, Appearance{}, TrayExtras{});
    EXPECT_EQ(Texts(menu), (std::vector<std::wstring>{ L"ShiftDrop: drag a file, press Shift, scroll for sections", L"-", L"[Size]", L"[Style]", L"-",
                                                       L"History\x2026", L"Settings\x2026", L"Open recipes folder", L"Open logs folder", L"-",
                                                       L"Start with Windows", L"Quit" }));
    EXPECT_FALSE(menu[0].enabled);   // the hint is only read
    EXPECT_EQ(menu[0].id, 0u);
    EXPECT_EQ(Find(menu, L"Quit").id, static_cast<UINT>(IDM_QUIT));
    EXPECT_EQ(Find(menu, L"History\x2026").id, static_cast<UINT>(IDM_HISTORY));
    EXPECT_FALSE(Find(menu, L"Start with Windows").checked);
    for (const auto& item : menu)
        EXPECT_FALSE(item.isDefault);

    const auto& size = Find(menu, L"Size");
    ASSERT_EQ(size.children.size(), 4u);
    EXPECT_EQ(size.children[0].text, L"Auto (fits the screen)");
    EXPECT_EQ(size.children[3].id, static_cast<UINT>(IDM_SIZE_BASE + 3));
    EXPECT_EQ(Checked(size), 0);   // Auto, the default
    const auto& style = Find(menu, L"Style");
    EXPECT_EQ(Texts(style.children), (std::vector<std::wstring>{ L"Solid", L"Glass" }));
    EXPECT_EQ(Checked(style), 0);
}

TEST(TrayMenu, ChecksFollowTheSettings)
{
    Appearance look;
    look.size = WheelSize::Large;
    look.style = Style::Glass;
    const auto menu = BuildTrayMenu(true, look, TrayExtras{});
    EXPECT_EQ(Checked(Find(menu, L"Size")), 3);
    EXPECT_EQ(Checked(Find(menu, L"Style")), 1);
    EXPECT_TRUE(Find(menu, L"Start with Windows").checked);
}

TEST(TrayMenu, WhatFeaturesAdd)
{
    TrayExtras extras;
    extras.update = L"Update to 0.8.0\x2026";
    extras.shelf = true;
    extras.shelfOn = true;
    extras.choices.push_back(TrayChoice{ L"Text recognition language", IDM_OCR_BASE, { L"Automatic", L"English" }, 1 });
    extras.choices.push_back(TrayChoice{ L"Nothing to pick", 41000, {}, 0 });   // empty: left out
    extras.toggles.push_back(TrayToggle{ IDM_EXPLORER_HOTKEY, L"Explorer hotkey", true });
    const auto menu = BuildTrayMenu(false, Appearance{}, extras);
    EXPECT_EQ(Texts(menu),
              (std::vector<std::wstring>{ L"ShiftDrop: drag a file, press Shift, scroll for sections", L"-", L"Update to 0.8.0\x2026", L"-", L"[Size]",
                                          L"[Style]", L"[Text recognition language]", L"-", L"Show Float shelf", L"History\x2026", L"Settings\x2026",
                                          L"Open recipes folder", L"Open logs folder", L"-", L"Explorer hotkey", L"Start with Windows", L"Quit" }));
    const auto& update = Find(menu, L"Update to 0.8.0\x2026");
    EXPECT_TRUE(update.isDefault);   // first, in bold
    EXPECT_EQ(update.id, static_cast<UINT>(IDM_UPDATE));
    EXPECT_TRUE(Find(menu, L"Show Float shelf").checked);
    EXPECT_FALSE(Find(menu, L"Show Float shelf").radio);
    const auto& ocr = Find(menu, L"Text recognition language");
    EXPECT_EQ(Checked(ocr), 1);
    EXPECT_EQ(ocr.children[1].id, static_cast<UINT>(IDM_OCR_BASE + 1));
    EXPECT_TRUE(Find(menu, L"Explorer hotkey").checked);

    // A choice whose pick is out of range ticks nothing.
    extras.choices[0].checked = 5;
    EXPECT_EQ(Checked(Find(BuildTrayMenu(false, Appearance{}, extras), L"Text recognition language")), -1);
    extras.choices[0].checked = -1;
    EXPECT_EQ(Checked(Find(BuildTrayMenu(false, Appearance{}, extras), L"Text recognition language")), -1);
}

// Another platform says it its own way: the hint and the start-up entry, nothing else.
TEST(TrayMenu, ThePlatformsOwnWords)
{
    TrayWords words;
    words.hint = L"ShiftDrop: open files with it";
    words.startup = L"Start at sign-in";
    const auto menu = BuildTrayMenu(true, Appearance{}, TrayExtras{}, words);
    EXPECT_EQ(menu.front().text, L"ShiftDrop: open files with it");
    EXPECT_FALSE(menu.front().enabled);
    const auto& startup = Find(menu, L"Start at sign-in");
    EXPECT_EQ(startup.id, static_cast<UINT>(IDM_START_WITH_WINDOWS));
    EXPECT_TRUE(startup.checked);
    EXPECT_EQ(Texts(menu).size(), Texts(BuildTrayMenu(true, Appearance{}, TrayExtras{})).size());
}
