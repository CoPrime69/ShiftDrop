#include "TrayMenu.h"
#include "Brand.h"
#include "resource.h"

namespace sd
{
    namespace
    {
        TrayMenuItem Command(UINT id, std::wstring text, bool checked = false)
        {
            TrayMenuItem item;
            item.id = id;
            item.text = std::move(text);
            item.checked = checked;
            return item;
        }

        TrayMenuItem Separator()
        {
            TrayMenuItem item;
            item.kind = TrayMenuItem::Kind::Separator;
            return item;
        }

        // A submenu of `labels`, item i sending `baseId` + i, with a radio check on `checked`.
        TrayMenuItem Choice(std::wstring text, UINT baseId, const std::vector<std::wstring>& labels, int checked)
        {
            TrayMenuItem sub;
            sub.kind = TrayMenuItem::Kind::Submenu;
            sub.text = std::move(text);
            for (size_t i = 0; i < labels.size(); ++i)
            {
                auto item = Command(baseId + static_cast<UINT>(i), labels[i], static_cast<int>(i) == checked);
                item.radio = true;
                sub.children.push_back(std::move(item));
            }
            return sub;
        }
    }

    std::vector<TrayMenuItem> BuildTrayMenu(bool startWithWindows, const Appearance& appearance, const TrayExtras& extras)
    {
        std::vector<TrayMenuItem> menu;
        auto hint = Command(0, L"" SD_NAME L": drag a file, press Shift, scroll for sections");
        hint.enabled = false;
        menu.push_back(std::move(hint));
        menu.push_back(Separator());
        if (!extras.update.empty())
        {
            // An update to offer: first, in bold (the menu's default item).
            auto update = Command(IDM_UPDATE, extras.update);
            update.isDefault = true;
            menu.push_back(std::move(update));
            menu.push_back(Separator());
        }
        // Size and Style submenus, each with a radio-style check on the current choice.
        menu.push_back(Choice(L"Size", IDM_SIZE_BASE, { L"Auto (fits the screen)", L"Small", L"Medium", L"Large" }, static_cast<int>(appearance.size)));
        menu.push_back(Choice(L"Style", IDM_STYLE_BASE, { L"Solid", L"Glass" }, static_cast<int>(appearance.style)));
        for (const auto& c : extras.choices)
            if (!c.items.empty())
                menu.push_back(Choice(c.text, c.baseId, c.items, c.checked));
        // Then the windows and the shelf, as the brand kit groups the menu.
        menu.push_back(Separator());
        if (extras.shelf)
            menu.push_back(Command(IDM_SHOW_SHELF, L"Show Float shelf", extras.shelfOn));
        menu.push_back(Command(IDM_HISTORY, L"History\x2026"));
        menu.push_back(Command(IDM_SETTINGS, L"Settings\x2026"));
        menu.push_back(Command(IDM_OPEN_RECIPES, L"Open recipes folder"));
        menu.push_back(Command(IDM_OPEN_LOGS, L"Open logs folder"));
        menu.push_back(Separator());
        for (const auto& t : extras.toggles)
            menu.push_back(Command(t.id, t.text, t.checked));
        menu.push_back(Command(IDM_START_WITH_WINDOWS, L"Start with Windows", startWithWindows));
        menu.push_back(Command(IDM_QUIT, L"Quit"));
        return menu;
    }
}
