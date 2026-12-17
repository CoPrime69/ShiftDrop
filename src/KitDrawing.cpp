#include "KitDrawing.h"

#include <algorithm>

namespace sd::kit
{
    namespace
    {
        constexpr Painter::Font IconFont(float dip)
        {
            return { .face = Painter::Font::Face::Icon, .dip = dip, .inUnits = true };
        }
    }

    D2D1_RECT_F Snap(const Painter& painter, const D2D1_RECT_F& r)
    {
        const auto grid = painter.Grid();
        return grid ? theme::SnapToPixels(r, grid->x, grid->y, grid->scaleX, grid->scaleY) : r;   // what it has been moved by included
    }

    float PixelWidth(const Painter& painter, float widthDip)
    {
        const auto grid = painter.Grid();
        return grid ? theme::PixelLine(widthDip, grid->scaleX) : widthDip;
    }

    void FillRound(Painter& painter, const D2D1_RECT_F& in, const D2D1_COLOR_F& color, float radius)
    {
        // On whole pixels, so a fill's edge and the line drawn around it (StrokeRound) are crisp and meet.
        const auto r = Snap(painter, in);
        if (r.right <= r.left || r.bottom <= r.top)
            return;
        if (radius > 0)
            painter.FillRounded(r, radius, color, 1.f);
        else
            painter.FillBox(r, color);
    }

    void StrokeRound(Painter& painter, const D2D1_RECT_F& in, const D2D1_COLOR_F& color, float width, float radius)
    {
        // A line of whole pixels just inside the snapped edge, its curve following FillRound's of the same
        // radius: the border goes all the way round and no corner of it is cut.
        const auto r = Snap(painter, in);
        width = PixelWidth(painter, width);
        const float half = width / 2;
        if (r.right - r.left <= width || r.bottom - r.top <= width)
            return;
        painter.OutlineRounded({ r.left + half, r.top + half, r.right - half, r.bottom - half }, std::max(0.f, radius - half), color, 1.f, width);
    }

    void DrawFocusRing(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, float radius)
    {
        // Keyboard focus only (the window says when): a thin rounded ring 2 DIPs around the control, kept
        // inside what can be drawn, so a control that fills its own window still shows the whole ring.
        constexpr float kFar = 1e9f;
        const auto grid = painter.Grid();
        StrokeRound(painter, theme::FocusRingRect(r, grid ? grid->bounds : D2D1_RECT_F{ -kFar, -kFar, kFar, kFar }), theme::WithAlpha(colors.focus, 0.85f), 1.5f,
                    radius + 2);
    }

    void DrawButton(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, wchar_t icon, bool primary, ControlState s)
    {
        const bool hot = s.enabled && s.hot, pressed = hot && s.pressed;
        const D2D1_COLOR_F fill = primary ? (pressed ? theme::WithAlpha(c.accent, 0.85f) : hot ? c.accentHover : c.accent)
                                          : (pressed ? c.controlDown : hot ? c.controlHover : c.control);
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        FillRound(painter, r, theme::WithAlpha(fill, alpha), kControlRadius);
        if (!primary)
        {
            StrokeRound(painter, r, c.controlLine, 1.f, kControlRadius);
            // The kit's buttons sit on the surface: their bottom edge a shade stronger.
            if (r.right - r.left > 2 * kControlRadius)
                painter.Line({ r.left + kControlRadius, r.bottom - 1.5f }, { r.right - kControlRadius, r.bottom - 1.5f }, c.controlLine, alpha, 1.f);
        }
        const D2D1_COLOR_F ink = theme::WithAlpha(primary ? c.onAccent : c.text, alpha);
        // Icon and text centred together; a label too long for the button ends in "...".
        const Painter::Font label{ .dip = kControlText, .semibold = primary, .left = true, .ellipsis = true, .inUnits = true };
        const float iconWidth = icon ? (text.empty() ? 16.f : 22.f) : 0.f;
        const float total = iconWidth + (text.empty() ? 0.f : painter.TextWidth(text, label));
        const float x = std::max(r.left + 8.f, (r.left + r.right - total) / 2.f);
        if (icon)
            painter.Text(std::wstring(1, icon), IconFont(14.f), { x, r.top, x + 16.f, r.bottom }, ink);
        painter.Text(text, label, { x + iconWidth, r.top, std::min(x + total + 2.f, r.right - 6.f), r.bottom }, ink);
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawIconButton(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, wchar_t icon, bool on, ControlState s)
    {
        if (on)
            FillRound(painter, r, c.accentSoft, kControlRadius);
        else if (s.enabled && s.hot && s.pressed)
            FillRound(painter, r, c.controlDown, kControlRadius);
        else if (s.enabled && s.hot)
            FillRound(painter, r, c.controlHover, kControlRadius);
        if (icon)
            painter.Text(std::wstring(1, icon), IconFont(r.bottom - r.top < 26 ? 12.f : 16.f), r,
                         theme::WithAlpha(on ? c.accent : c.text, s.enabled ? 1.f : kDisabledAlpha));
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }
}
