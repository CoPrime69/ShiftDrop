#pragma once
#include "platform/linux/CairoPainter.h"
#include "platform/linux/IconNames.h"

typedef struct _GtkIconTheme GtkIconTheme;

namespace sd::linuxapp
{
    // Draws Windows' symbols (IconNames.h) from GTK's icon theme, with a plain gear for one it has no match for.
    CairoPainter::DrawIcon ThemeIcons(GtkIconTheme* theme);
}
