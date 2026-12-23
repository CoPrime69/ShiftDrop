#include "Theme.h"

#include <algorithm>
#include <cmath>

// What the editors and the windows of standard controls take from the colour tokens (Theme.h). Pure: no
// Windows calls, so the unit tests build them for both themes and any accent. The values are the brand kit's: the
// Brand Guidelines' colour page for the neutrals and status colours, the App UI page for the wheel,
// the top panel, the result card and the shelf, the App Windows and App Editors pages for the rest.
namespace sd::theme
{
    using namespace brand;

    DialogColors MakeDialog(bool dark, const accent::Variants& tones, int lightBackground)
    {
        const auto t = TokensFor(dark);
        DialogColors c;
        c.dark = dark;
        const auto background = !dark && lightBackground == COLOR_WINDOW ? t.card : t.window;
        const auto opaque = [&](const D2D1_COLOR_F& colour, const D2D1_COLOR_F& on) { return ToColorRef(Over(colour, on)); };
        c.background = ToColorRef(background);
        c.text = ToColorRef(t.text);
        c.field = ToColorRef(t.field);
        c.card = ToColorRef(t.card);
        c.cardLine = opaque(t.cardLine, t.card);
        c.divider = opaque(t.divider, t.card);
        c.navSelected = opaque(t.navSelected, t.window);
        c.subtleText = ToColorRef(t.subtleText);
        c.muted = ToColorRef(t.faintText);
        c.problem = ToColorRef(t.error);
        c.ok = ToColorRef(t.ok);
        c.warn = ToColorRef(t.warn);
        c.info = ToColorRef(t.info);
        c.accentText = ToColorRef(Rgb(dark ? tones.dark : tones.light));
        return c;
    }

    COLORREF ToColorRef(const D2D1_COLOR_F& c)
    {
        const uint32_t rgb = RgbOf(c);
        return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    }

}
