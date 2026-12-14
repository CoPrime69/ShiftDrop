// The tray menu (TrayMenu.h) as a Win32 popup menu, for Tray::ShowMenu (Tray.h).
#include "Tray.h"

namespace sd
{
    wil::unique_hmenu TrayPopupMenu(const std::vector<TrayMenuItem>& items)
    {
        wil::unique_hmenu menu(CreatePopupMenu());
        if (!menu)
            return menu;
        // The radio entries of one menu are one group, from the first one's id to the last one's: every
        // submenu BuildTrayMenu makes holds a single group with consecutive ids.
        UINT firstRadio = 0, lastRadio = 0, checkedRadio = 0;
        bool radios = false, radioChecked = false;
        for (const auto& item : items)
        {
            if (item.kind == TrayMenuItem::Kind::Separator)
            {
                AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
                continue;
            }
            if (item.kind == TrayMenuItem::Kind::Submenu)
            {
                wil::unique_hmenu sub = TrayPopupMenu(item.children);
                if (!sub)
                    continue;
                // The menu takes ownership of submenus appended with MF_POPUP and destroys them with itself.
                AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(sub.release()), item.text.c_str());
                continue;
            }
            // A radio entry gets its check below, as one of its group; a tick is set here.
            AppendMenuW(menu.get(), MF_STRING | (item.enabled ? 0 : MF_GRAYED) | (item.checked && !item.radio ? MF_CHECKED : MF_UNCHECKED), item.id,
                        item.text.c_str());
            if (item.isDefault)
                SetMenuDefaultItem(menu.get(), item.id, FALSE);   // shown in bold
            if (item.radio)
            {
                firstRadio = radios ? firstRadio : item.id;
                lastRadio = item.id;
                radios = true;
                if (item.checked)
                {
                    checkedRadio = item.id;
                    radioChecked = true;
                }
            }
        }
        if (radioChecked)
            CheckMenuRadioItem(menu.get(), firstRadio, lastRadio, checkedRadio, MF_BYCOMMAND);
        return menu;
    }
}
