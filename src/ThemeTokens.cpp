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

    EditorPalette MakeEditorColors(bool dark, const accent::Variants& tones)
    {
        const auto t = TokensFor(dark);
        EditorPalette c{};
        c.dark = dark;
        // Buttons, switches and accent text: the dark tone with dark text on it in dark mode, the light
        // tone with white text in light mode; hover a little lighter while its text still reads.
        const uint32_t accentRgb = dark ? tones.dark : tones.light, onAccent = dark ? accent::kTextOnDark : accent::kTextOnLight;
        c.accent = Rgb(accentRgb);
        c.accentHover = Rgb(accent::Lighter(accentRgb, onAccent, dark ? 0.34 : 0.12));
        c.onAccent = Rgb(onAccent);
        c.accentSoft = WithAlpha(c.accent, dark ? 0.22f : 0.16f);
        c.window = t.window;
        c.panel = t.card;
        c.stage = t.stage;
        c.track = t.track;
        c.line = t.divider;
        c.text = t.text;
        c.textDim = t.subtleText;
        c.textFaint = t.faintText;
        c.control = t.control;
        c.controlHover = t.controlHover;
        c.controlDown = t.controlDown;
        c.controlLine = t.controlLine;
        c.field = t.field;
        c.thumb = dark ? t.control : t.card;
        c.selected = t.navSelected;
        c.border = t.border;
        c.danger = t.error;
        c.dangerSoft = WithAlpha(c.danger, 0.24f);
        c.onDanger = Rgb(accent::TextOn(dark ? kErrorOnDark : kError));
        c.focus = t.text;
        c.shadow = t.shadow;
        c.ok = t.ok;
        c.warn = t.warn;
        c.info = t.info;
        c.paper = t.paper;
        c.paperText = t.paperText;
        c.paperFaint = t.paperFaint;
        c.paperLine = t.paperLine;
        c.chipLine = dark ? Rgb(0x353A44) : Rgb(kN200);
        c.outline = t.strongBorder;
        c.fieldLine = dark ? Rgb(kDarkText3) : Rgb(kN500);
        return c;
    }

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

    D2D1_RECT_F SnapToPixels(const D2D1_RECT_F& r, float dx, float dy, float scaleX, float scaleY)
    {
        if (scaleX <= 0 || scaleY <= 0)
            return r;
        const auto x = [&](float v) { return std::round((v + dx) * scaleX) / scaleX - dx; };
        const auto y = [&](float v) { return std::round((v + dy) * scaleY) / scaleY - dy; };
        auto out = D2D1::RectF(x(r.left), y(r.top), x(r.right), y(r.bottom));
        if (r.right > r.left && out.right <= out.left)
            out.right = out.left + 1.f / scaleX;
        if (r.bottom > r.top && out.bottom <= out.top)
            out.bottom = out.top + 1.f / scaleY;
        return out;
    }

    float PixelLine(float widthDip, float scale)
    {
        // Rounded down unless nearly the next pixel: a 1 DIP border stays one pixel up to 175%, as Windows' own.
        return scale > 0 ? std::max(1.f, std::floor(widthDip * scale + 0.25f)) / scale : widthDip;
    }

    D2D1_RECT_F FocusRingRect(const D2D1_RECT_F& control, const D2D1_RECT_F& bounds)
    {
        constexpr float kOut = 2.f;
        return D2D1::RectF(std::max(control.left - kOut, bounds.left), std::max(control.top - kOut, bounds.top), std::min(control.right + kOut, bounds.right),
                           std::min(control.bottom + kOut, bounds.bottom));
    }
}
