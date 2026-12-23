#include "platform/linux/app/Keys.h"

#include <gdk/gdk.h>

namespace sd::linuxapp
{
    UINT WindowsKey(guint keyval)
    {
        switch (keyval)
        {
        case GDK_KEY_BackSpace: return VK_BACK;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: case GDK_KEY_KP_Tab: return VK_TAB;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: return VK_RETURN;
        case GDK_KEY_space: case GDK_KEY_KP_Space: return VK_SPACE;
        case GDK_KEY_Escape: return VK_ESCAPE;
        case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: return VK_PRIOR;
        case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: return VK_NEXT;
        case GDK_KEY_Up: case GDK_KEY_KP_Up: return VK_UP;
        case GDK_KEY_Down: case GDK_KEY_KP_Down: return VK_DOWN;
        case GDK_KEY_Left: case GDK_KEY_KP_Left: return VK_LEFT;
        case GDK_KEY_Right: case GDK_KEY_KP_Right: return VK_RIGHT;
        case GDK_KEY_Home: case GDK_KEY_KP_Home: return VK_HOME;
        case GDK_KEY_End: case GDK_KEY_KP_End: return VK_END;
        case GDK_KEY_Delete: case GDK_KEY_KP_Delete: return VK_DELETE;
        case GDK_KEY_KP_0: return VK_NUMPAD0;
        case GDK_KEY_KP_1: return VK_NUMPAD1;
        case GDK_KEY_KP_Add: return VK_ADD;
        case GDK_KEY_KP_Subtract: return VK_SUBTRACT;
        case GDK_KEY_plus: case GDK_KEY_equal: return VK_OEM_PLUS;
        case GDK_KEY_minus: case GDK_KEY_underscore: return VK_OEM_MINUS;
        case GDK_KEY_comma: case GDK_KEY_less: return VK_OEM_COMMA;
        case GDK_KEY_period: case GDK_KEY_greater: return VK_OEM_PERIOD;
        case GDK_KEY_bracketleft: case GDK_KEY_braceleft: return VK_OEM_4;
        case GDK_KEY_bracketright: case GDK_KEY_braceright: return VK_OEM_6;
        case GDK_KEY_F2: return VK_F2;
        case GDK_KEY_F10: return VK_F10;
        case GDK_KEY_Menu: return VK_APPS;
        default: break;
        }
        const guint upper = gdk_keyval_to_upper(keyval);
        return (upper >= 'A' && upper <= 'Z') || (upper >= '0' && upper <= '9') ? upper : 0;
    }
}
