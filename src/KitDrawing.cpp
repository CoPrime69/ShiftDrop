#include "KitDrawing.h"
#include "EditorChrome.h"
#include "keyboard/WheelLabels.h"
#include "keyboard/WheelLayout.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sd::kit
{
    namespace
    {
        constexpr Painter::Font IconFont(float dip)
        {
            return { .face = Painter::Font::Face::Icon, .dip = dip, .inUnits = true };
        }
    }

    Painter::Font LineFont(float dip, bool semibold, Side side)
    {
        return { .dip = dip, .semibold = semibold, .left = side == Side::Left, .right = side == Side::Right, .ellipsis = true, .inUnits = true };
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
            painter.Text(std::wstring(1, icon), IconFont(r.bottom - r.top < 26 ? 12.f : 16.f), r, theme::WithAlpha(on ? c.accent : c.text,
                         s.enabled ? 1.f : kDisabledAlpha));
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawGlyph(Painter& painter, wchar_t glyph, float sizeDip, const D2D1_RECT_F& r, const D2D1_COLOR_F& color)
    {
        if (glyph)
            painter.Text(std::wstring(1, glyph), IconFont(sizeDip), r, color);
    }

    // ---- The editors' frame -------------------------------------------------------------------------

    void DrawToolBar(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r)
    {
        painter.FillBox(r, c.window);
        painter.Line(D2D1_POINT_2F{ r.left, r.bottom - 0.5f }, D2D1_POINT_2F{ r.right, r.bottom - 0.5f }, c.line, 1.f, 1.f);
    }

    void DrawToolTab(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& label, bool selected,
                     ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        if (selected)
            FillRound(painter, r, c.selected, kControlRadius);
        else if (hot)
            FillRound(painter, r, s.pressed ? c.controlDown : c.controlHover, kControlRadius);
        // Icon 16 DIPs, 3 between it and the name, 3 between the name and the bar (the kit's tab).
        const float top = r.top + 6.f;
        if (icon)
        {
            DrawGlyph(painter, icon, 16.f, D2D1_RECT_F{ r.left, top, r.right, top + 16.f }, theme::WithAlpha(selected ? c.accent : c.text, alpha));
        }
        painter.Text(label, LineFont(12.f, selected, Side::Middle), D2D1_RECT_F{ r.left + 2, top + 19.f, r.right - 2, top + 35.f },
                     theme::WithAlpha(selected ? c.text : c.textDim, alpha));
        if (selected)
        {
            const float cx = (r.left + r.right) / 2;
            FillRound(painter, D2D1_RECT_F{ cx - 8.f, top + 38.f, cx + 8.f, top + 41.f }, theme::WithAlpha(c.accent, alpha), 1.5f);
        }
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawToolBarDivider(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r)
    {
        if (r.bottom > r.top)
            painter.FillBox(r, c.line);
    }

    void DrawSidePanel(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& title)
    {
        painter.FillBox(r, c.panel);
        painter.Line(D2D1_POINT_2F{ r.left + 0.5f, r.top }, D2D1_POINT_2F{ r.left + 0.5f, r.bottom }, c.line, 1.f, 1.f);
        const float top = r.top + chrome::kPanelPadY;
        painter.Text(title, LineFont(chrome::kPanelTitle, true), D2D1_RECT_F{ r.left + chrome::kPanelPadX, top, r.right - chrome::kPanelPadX,
                     top + chrome::kPanelTitleHeight }, c.text);
    }

    void DrawSectionLabel(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text)
    {
        painter.Text(text, LineFont(chrome::kSectionLabel, true), r, c.textDim);
    }

    void DrawFooterBar(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& status, float textRight,
                       float textLeft)
    {
        painter.FillBox(r, c.window);
        painter.Line(D2D1_POINT_2F{ r.left, r.top + 0.5f }, D2D1_POINT_2F{ r.right, r.top + 0.5f }, c.line, 1.f, 1.f);
        const float left = textLeft < 0 ? r.left + chrome::kFooterPadX : textLeft;
        painter.Text(status, LineFont(12.5f), D2D1_RECT_F{ left, r.top, std::max(left, textRight - 12.f), r.bottom }, c.textDim);
    }

    void DrawToolTile(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& label, bool chosen,
                      ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        if (chosen)
        {
            FillRound(painter, r, theme::WithAlpha(c.accentSoft, alpha), kControlRadius);
            StrokeRound(painter, r, theme::WithAlpha(c.accent, alpha), 1.f, kControlRadius);
        }
        else if (hot)
            FillRound(painter, r, theme::WithAlpha(s.pressed ? c.controlDown : c.controlHover, alpha), kControlRadius);
        const float h = r.bottom - r.top, top = r.top + std::max(2.f, (h - 34.f) / 2);
        DrawGlyph(painter, icon, 16.f, D2D1_RECT_F{ r.left, top, r.right, top + 18.f }, theme::WithAlpha(chosen ? c.accent : c.text, alpha));
        painter.Text(label, LineFont(10.5f, false, Side::Middle), D2D1_RECT_F{ r.left + 1, top + 19.f, r.right - 1, top + 34.f },
                     theme::WithAlpha(chosen ? c.text : c.textDim, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    // ---- Every window's controls --------------------------------------------------------------------

    void DrawSwitch(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, bool on, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        const float radius = (r.bottom - r.top) / 2;
        if (on)
            FillRound(painter, r, theme::WithAlpha(hot ? c.accentHover : c.accent, alpha), radius);
        else
        {
            if (hot)
                FillRound(painter, r, theme::WithAlpha(c.controlHover, alpha), radius);
            StrokeRound(painter, r, theme::WithAlpha(c.outline, alpha), 1.f, radius);
        }
        // A 12 DIP knob, 4 DIPs in from the end (the kit's switch), a little larger while pressed.
        const float knob = hot && s.pressed ? 7.f : 6.f;
        const float inset = 4.f + knob;
        const auto centre = D2D1_POINT_2F{ on ? r.right - inset : r.left + inset, (r.top + r.bottom) / 2 };
        painter.FillCircle(centre, knob, theme::WithAlpha(on ? c.onAccent : c.outline, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, r, radius);
    }

    void DrawSlider(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& track, float value, float from, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        const float width = track.right - track.left;
        const float x = track.left + std::clamp(value, 0.f, 1.f) * width;
        const float start = track.left + std::clamp(from, 0.f, 1.f) * width;
        const float y = (track.top + track.bottom) / 2;
        FillRound(painter, track, theme::WithAlpha(c.chipLine, alpha), 2.f);
        FillRound(painter, D2D1_RECT_F{ std::min(start, x), track.top, std::max(start, x), track.bottom }, theme::WithAlpha(c.accent, alpha), 2.f);
        // A 16 DIP knob on the surface with an 8 DIP accent dot (larger while hovered or dragged).
        const float radius = 8.f;
        const float dot = s.pressed ? 5.f : hot ? 4.5f : 4.f;
        painter.FillCircle(D2D1_POINT_2F{ x, y + 1 }, radius, theme::WithAlpha(c.shadow, alpha * 0.5f));
        painter.FillCircle(D2D1_POINT_2F{ x, y }, radius, theme::WithAlpha(c.thumb, alpha));
        painter.OutlineCircle(D2D1_POINT_2F{ x, y }, radius - 0.5f, theme::WithAlpha(c.chipLine, alpha), 1.f);
        painter.FillCircle(D2D1_POINT_2F{ x, y }, dot, theme::WithAlpha(c.accent, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ x - radius, y - radius, x + radius, y + radius }, radius);
    }

    void DrawField(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, bool editing, bool invalid, ControlState s)
    {
        const D2D1_COLOR_F fill = editing ? c.field : s.enabled && s.hot ? c.controlHover : c.control;
        FillRound(painter, r, theme::WithAlpha(fill, s.enabled ? 1.f : kDisabledAlpha), kControlRadius);
        StrokeRound(painter, r, invalid ? c.danger : c.controlLine, invalid ? 1.5f : 1.f, kControlRadius);
        if (editing)
            FillRound(painter, D2D1_RECT_F{ r.left + 2, r.bottom - 2, r.right - 2, r.bottom }, invalid ? c.danger : c.accent, 1.f);
        else if (!invalid && r.right - r.left > 2 * kControlRadius)
            FillRound(painter, D2D1_RECT_F{ r.left + kControlRadius - 1, r.bottom - 1, r.right - kControlRadius + 1, r.bottom },
                      theme::WithAlpha(c.fieldLine, s.enabled ? 1.f : kDisabledAlpha), 0.5f);
        if (s.focused && !editing)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawSwatch(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const D2D1_COLOR_F& colour, wchar_t glyph,
                    const D2D1_COLOR_F& ink, bool selected, ControlState s)
    {
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        const auto centre = D2D1_POINT_2F{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
        const float outer = std::max(4.f, std::min(r.right - r.left, r.bottom - r.top) / 2 - 4.f);   // the focus ring goes around it
        // Selected: a ring in the text colour, a gap, then the colour; hot or pressed: the colour grows
        // a little, like the slider's thumb.
        const bool hot = s.enabled && s.hot;
        const float dot = selected ? outer - 4.5f : hot && s.pressed ? outer : hot ? outer - 0.5f : outer - 1.5f;
        if (selected)
            painter.OutlineCircle(centre, outer - 1.f, theme::WithAlpha(c.accent, alpha), 2.f);
        painter.FillCircle(centre, dot, theme::WithAlpha(colour, alpha));
        // A faint edge, so a colour close to the window's still shows its shape.
        painter.OutlineCircle(centre, dot - 0.5f, theme::WithAlpha(c.controlLine, alpha), 1.f);
        if (glyph)
        {
            const wchar_t text[2] = { glyph, 0 };
            painter.Text(text, IconFont(std::max(8.f, std::round(dot * 0.9f))), D2D1_RECT_F{ centre.x - dot, centre.y - dot, centre.x + dot, centre.y + dot },
                         theme::WithAlpha(ink, alpha));
        }
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ centre.x - outer, centre.y - outer, centre.x + outer, centre.y + outer }, outer);
    }

    // ---- The windows' pieces ------------------------------------------------------------------------

    void DrawCard(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r)
    {
        FillRound(painter, r, c.panel, kCardRadius);
        StrokeRound(painter, r, c.line, 1.f, kCardRadius);
    }

    void DrawNavItem(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& text, bool selected,
                     ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        if (selected || (hot && s.pressed))
            FillRound(painter, r, c.selected, kControlRadius);
        else if (hot)
            FillRound(painter, r, theme::WithAlpha(c.selected, 0.6f), kControlRadius);
        if (selected)
        {
            const float cy = (r.top + r.bottom) / 2;
            FillRound(painter, D2D1_RECT_F{ r.left, cy - 8, r.left + 3, cy + 8 }, c.accent, 1.5f);
        }
        DrawGlyph(painter, icon, 16.f, D2D1_RECT_F{ r.left + 12, r.top, r.left + 30, r.bottom }, c.text);
        painter.Text(text, LineFont(kNavText, selected), D2D1_RECT_F{ r.left + 44, r.top, r.right - 8, r.bottom }, c.text);
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawListItem(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, bool selected, bool hot, bool focused, bool active)
    {
        const auto row = D2D1_RECT_F{ r.left + 4, r.top + 1, r.right - 4, r.bottom - 1 };
        if (selected)
            FillRound(painter, row, active ? c.selected : theme::WithAlpha(c.selected, 0.7f), kControlRadius);
        else if (hot)
            FillRound(painter, row, theme::WithAlpha(c.selected, 0.5f), kControlRadius);
        if (selected)
        {
            const float cy = (row.top + row.bottom) / 2;
            FillRound(painter, D2D1_RECT_F{ row.left, cy - 8, row.left + 3, cy + 8 }, active ? c.accent : c.textFaint, 1.5f);
        }
        if (focused)
            DrawFocusRing(painter, c, row, kControlRadius);
    }

    void DrawPill(Painter& painter, const D2D1_RECT_F& r, const std::wstring& text, const D2D1_COLOR_F& ink)
    {
        const float radius = (r.bottom - r.top) / 2;
        FillRound(painter, r, theme::WithAlpha(ink, 0.14f), radius);
        painter.Text(text, LineFont(kSmallText, true, Side::Middle), r, ink);
    }

    float PillWidth(Painter& painter, const std::wstring& text)
    {
        return std::ceil(painter.TextWidth(text, LineFont(kSmallText, true))) + 20.f;
    }

    void DrawToggle(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, bool on, ControlState s)
    {
        const float cy = std::round((r.top + r.bottom) / 2);
        const auto track = D2D1_RECT_F{ r.right - 40, cy - 10, r.right, cy + 10 };
        DrawSwitch(painter, c, track, on, { s.enabled, s.hot, s.pressed, false });
        painter.Text(on ? L"On" : L"Off", LineFont(kNavText, false, Side::Right), D2D1_RECT_F{ r.left, r.top, track.left - 12, r.bottom }, theme::WithAlpha(c.text,
                     s.enabled ? 1.f : kDisabledAlpha));
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ r.left + 3, r.top + 3, r.right - 3, r.bottom - 3 }, kControlRadius);
    }

    float SegmentWidth(Painter& painter, const std::wstring& text)
    {
        return std::ceil(painter.TextWidth(text, LineFont(kControlText, true))) + 32.f;
    }

    void DrawSegment(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, bool selected, Part part,
                     ControlState s)
    {
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        // The track runs on past the sides another option continues; the clip cuts it there.
        const bool open0 = part == Part::Middle || part == Part::Last, open1 = part == Part::First || part == Part::Middle;
        painter.Clip(r);
        const auto track = D2D1_RECT_F{ open0 ? r.left - 12 : r.left, r.top, open1 ? r.right + 12 : r.right, r.bottom };
        FillRound(painter, track, theme::WithAlpha(c.window, alpha), 5.f);
        StrokeRound(painter, track, c.controlLine, 1.f, 5.f);
        painter.Unclip();
        const auto pill = D2D1_RECT_F{ r.left + (open0 ? 1.f : 3.f), r.top + 3, r.right - (open1 ? 1.f : 3.f), r.bottom - 3 };
        const bool hot = s.enabled && s.hot;
        if (selected)
        {
            FillRound(painter, pill, theme::WithAlpha(c.panel, alpha), kControlRadius);
            StrokeRound(painter, pill, c.controlLine, 1.f, kControlRadius);
            FillInside(painter, pill, kControlRadius, D2D1_RECT_F{ pill.left, pill.bottom - 2, pill.right, pill.bottom }, theme::WithAlpha(c.accent, alpha));
        }
        else if (hot)
            FillRound(painter, pill, s.pressed ? c.controlDown : c.controlHover, kControlRadius);
        painter.Text(text, LineFont(kControlText, selected, Side::Middle), pill, theme::WithAlpha(selected || hot ? c.text : c.textDim, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, pill, kControlRadius);
    }

    void DrawRadio(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, const std::wstring& detail,
                   bool selected, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        const auto centre = D2D1_POINT_2F{ r.left + 10, std::round((r.top + r.bottom) / 2) };
        if (selected)
        {
            painter.FillCircle(centre, 9.f, theme::WithAlpha(hot ? c.accentHover : c.accent, alpha));
            painter.FillCircle(centre, hot && s.pressed ? 3.f : 4.f, theme::WithAlpha(c.onAccent, alpha));
        }
        else
        {
            painter.FillCircle(centre, 9.f, theme::WithAlpha(hot ? c.controlHover : c.control, alpha));
            painter.OutlineCircle(centre, 8.5f, theme::WithAlpha(c.textDim, alpha), 1.f);
        }
        const auto format = LineFont(kControlText);
        const float x = r.left + 30;
        const float width = text.empty() ? 0.f : std::ceil(painter.TextWidth(text, format));
        painter.Text(text, format, D2D1_RECT_F{ x, r.top, std::min(r.right, x + width + 2), r.bottom }, theme::WithAlpha(c.text, alpha));
        if (!detail.empty())
            painter.Text(detail, LineFont(kSmallText), D2D1_RECT_F{ x + width + 12, r.top, r.right, r.bottom }, theme::WithAlpha(c.textDim, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ r.left + 1, centre.y - 9, r.left + 19, centre.y + 9 }, 9.f);
    }

    float TabWidth(Painter& painter, const std::wstring& text)
    {
        return std::ceil(painter.TextWidth(text, LineFont(kNavText, true))) + 6.f;
    }

    void DrawTab(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, bool selected, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        painter.Text(text, LineFont(kNavText, selected, Side::Middle), D2D1_RECT_F{ r.left, r.top, r.right, r.bottom - 9 },
                     theme::WithAlpha(selected || hot ? c.text : c.textDim, s.enabled ? 1.f : kDisabledAlpha));
        const float cx = (r.left + r.right) / 2;
        if (selected)
            FillRound(painter, D2D1_RECT_F{ cx - 9, r.bottom - 6, cx + 9, r.bottom - 3 }, c.accent, 1.5f);
        else if (hot)
            FillRound(painter, D2D1_RECT_F{ cx - 9, r.bottom - 6, cx + 9, r.bottom - 3 }, c.controlLine, 1.5f);
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ r.left + 2, r.top + 4, r.right - 2, r.bottom - 2 }, kControlRadius);
    }

    float ChipWidth(Painter& painter, const std::wstring& text)
    {
        return std::ceil(painter.TextWidth(text, LineFont(kControlText, true))) + 42.f;
    }

    void DrawChip(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, bool on, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        const float radius = (r.bottom - r.top) / 2;
        if (on)
        {
            FillRound(painter, r, theme::WithAlpha(hot ? theme::WithAlpha(c.accent, s.pressed ? 0.34f : 0.26f) : c.accentSoft, alpha), radius);
            StrokeRound(painter, r, theme::WithAlpha(c.accent, alpha), 1.f, radius);
            DrawGlyph(painter, 0xE73E, 11.f, D2D1_RECT_F{ r.left + 9, r.top, r.left + 23, r.bottom }, theme::WithAlpha(c.text, alpha));   // CheckMark
        }
        else
        {
            FillRound(painter, r, theme::WithAlpha(hot && s.pressed ? c.controlDown : hot ? c.controlHover : c.control, alpha), radius);
            StrokeRound(painter, r, theme::WithAlpha(c.controlLine, alpha), 1.f, radius);
        }
        // The label keeps its place on and off, so chips don't shift as they are ticked.
        painter.Text(text, LineFont(kControlText, on), D2D1_RECT_F{ r.left + 27, r.top, r.right - 10, r.bottom }, theme::WithAlpha(on ? c.text : c.textDim, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, r, radius);
    }

    void DrawDropDown(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, bool open, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        FillRound(painter, r, theme::WithAlpha(open || (hot && s.pressed) ? c.controlDown : hot ? c.controlHover : c.control, alpha), kControlRadius);
        StrokeRound(painter, r, c.controlLine, 1.f, kControlRadius);
        painter.Text(text, LineFont(kControlText), D2D1_RECT_F{ r.left + 12, r.top, r.right - 34, r.bottom }, theme::WithAlpha(c.text, alpha));
        DrawGlyph(painter, open ? 0xE70E : 0xE70D, 11.f, D2D1_RECT_F{ r.right - 30, r.top, r.right - 10, r.bottom }, theme::WithAlpha(c.textDim, alpha));   // ChevronUp / ChevronDown
        if (s.focused)
            DrawFocusRing(painter, c, r, kControlRadius);
    }

    void DrawListRow(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, const std::wstring& text, bool current, bool hot)
    {
        painter.FillBox(r, c.field);
        const auto inner = D2D1_RECT_F{ r.left + 4, r.top + 2, r.right - 4, r.bottom - 2 };
        if (hot || current)
            FillRound(painter, inner, hot ? c.controlHover : c.selected, kControlRadius);
        if (current)
        {
            const float cy = (r.top + r.bottom) / 2;
            FillRound(painter, D2D1_RECT_F{ inner.left, cy - 8, inner.left + 3, cy + 8 }, c.accent, 1.5f);
        }
        painter.Text(text, LineFont(kControlText), D2D1_RECT_F{ inner.left + 12, r.top, inner.right - 8, r.bottom }, c.text);
    }

    void FillInside(Painter& painter, const D2D1_RECT_F& shape, float radius, const D2D1_RECT_F& r, const D2D1_COLOR_F& color)
    {
        if (painter.Clip(shape, radius, 1.f))
            painter.FillBox(r, color);
        painter.Unclip();
    }

    void DrawTextBox(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, bool focused, bool invalid, bool enabled)
    {
        FillRound(painter, r, theme::WithAlpha(c.field, enabled ? 1.f : kDisabledAlpha), kControlRadius);
        StrokeRound(painter, r, invalid ? c.danger : c.controlLine, 1.f, kControlRadius);
        // The line under it follows the rounded corners; thicker while typing or when it is wrong.
        const float thick = focused || invalid ? 2.f : 1.f;
        const auto line = invalid ? c.danger : focused ? c.accent : theme::WithAlpha(c.textFaint, enabled ? 1.f : kDisabledAlpha);
        FillInside(painter, r, kControlRadius, D2D1_RECT_F{ r.left, r.bottom - thick, r.right, r.bottom }, line);
    }

    void DrawExpander(Painter& painter, const theme::EditorPalette& c, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& title,
                      const std::wstring& detail, const std::wstring& trailing, bool open, ControlState s)
    {
        const bool hot = s.enabled && s.hot;
        // The header is the top of its card: the hover stays inside the card's border.
        if (hot)
            FillRound(painter, D2D1_RECT_F{ r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 }, s.pressed ? c.controlDown : c.controlHover, kCardRadius - 1);
        const float alpha = s.enabled ? 1.f : kDisabledAlpha;
        DrawGlyph(painter, icon, 18.f, D2D1_RECT_F{ r.left + 16, r.top, r.left + 40, r.bottom }, theme::WithAlpha(c.text, alpha));
        const float x = r.left + (icon ? 54.f : 18.f), cy = (r.top + r.bottom) / 2;
        const float right = r.right - 46 - (trailing.empty() ? 0.f : std::ceil(painter.TextWidth(trailing, LineFont(kControlText))) + 16);
        if (detail.empty())
            painter.Text(title, LineFont(kNavText), D2D1_RECT_F{ x, r.top, right, r.bottom }, theme::WithAlpha(c.text, alpha));
        else
        {
            painter.Text(title, LineFont(kNavText), D2D1_RECT_F{ x, cy - 19, right, cy }, theme::WithAlpha(c.text, alpha));
            painter.Text(detail, LineFont(kSmallText), D2D1_RECT_F{ x, cy + 1, right, cy + 18 }, theme::WithAlpha(c.textDim, alpha));
        }
        painter.Text(trailing, LineFont(kControlText, false, Side::Right), D2D1_RECT_F{ right, r.top, r.right - 46, r.bottom }, theme::WithAlpha(c.textDim, alpha));
        DrawGlyph(painter, open ? 0xE70E : 0xE70D, 11.f, D2D1_RECT_F{ r.right - 42, r.top, r.right - 18, r.bottom }, theme::WithAlpha(c.text, alpha));
        if (s.focused)
            DrawFocusRing(painter, c, D2D1_RECT_F{ r.left + 3, r.top + 3, r.right - 3, r.bottom - 3 }, kCardRadius);
    }

    void DrawMiniWheel(Painter& painter, D2D1_POINT_2F centre, float radius, const std::vector<MiniTile>& tiles, int hot, const theme::Palette& p,
                       const std::wstring& centreText, const std::wstring& detail)
    {
        // The real wheel's layout: which ring and place each tile takes, the rings' radii, and "More"
        // when there are more tiles than two rings hold.
        const auto layout = wheel::Arrange(tiles.size());
        constexpr float kDiscMargin = 6.f;   // the plate around the outer ring, DIPs at full size
        const float scale = radius / (layout.OuterEdge() + kDiscMargin);
        constexpr float kDeg = 180.f / std::numbers::pi_v<float>;
        const auto polar = [&](float r, float degrees) {
            return D2D1_POINT_2F{ centre.x + r * std::sin(degrees / kDeg), centre.y - r * std::cos(degrees / kDeg) };
        };
        painter.FillCircle(centre, radius, p.disc);
        painter.OutlineCircle(centre, radius - 0.5f, p.discLine, 1.f);
        const float gap = wheel::kTileGapDip * scale / 2.f;
        for (int i = 0; i < static_cast<int>(layout.slots.size()); ++i)
        {
            const auto band = layout.BandOf(i);
            const float in = band.inner * scale, out = band.outer * scale, mid = layout.MidDeg(i), span = layout.SpanDeg(i);
            std::vector<Painter::Figure> figures;
            if (layout.slots[static_cast<size_t>(i)].count == 1)
            {
                // A ring with one tile is the whole ring.
                for (const float r : { out, in })
                    figures.push_back({ polar(r, 0.f), { { .to = polar(r, 180.f), .radius = r }, { .to = polar(r, 360.f), .radius = r } } });
            }
            else
            {
                // Each side `gap` from the radial line, so the gap between tiles is as wide all along.
                const float a0 = mid - span / 2, a1 = mid + span / 2;
                const float dOut = std::asin(std::min(1.f, gap / out)) * kDeg, dIn = std::asin(std::min(1.f, gap / std::max(in, gap))) * kDeg;
                figures.push_back({ polar(out, a0 + dOut),
                                    { { .to = polar(out, a1 - dOut), .radius = out, .large = span - 2 * dOut > 180.f },
                                      { .to = polar(in, a1 - dIn) },
                                      { .to = polar(in, a0 + dIn), .radius = in, .clockwise = false, .large = span - 2 * dIn > 180.f } } });
            }
            const auto shape = painter.MakeShape(figures);
            if (!shape)
                return;
            const int index = layout.ContentIndex(i);
            const bool lit = index >= 0 && index == hot;
            painter.FillShape(*shape, lit ? p.accent : p.tile, 1.f);
            if (!lit)
                painter.OutlineShape(*shape, p.tileLine, 1.f, 1.f);
            const bool more = layout.IsMore(i);
            if (!more && (index < 0 || static_cast<size_t>(index) >= tiles.size()))
                continue;
            const std::wstring label = more ? std::wstring(L"More") : tiles[static_cast<size_t>(index)].label;
            const wchar_t icon = more ? wchar_t(0xE712) : tiles[static_cast<size_t>(index)].icon;   // More: three dots
            const auto at = polar((in + out) / 2, mid);
            const float width = std::min(out - in, 2.f * (in + out) / 2 * std::sin(std::min(span, 180.f) / 2 / kDeg)) * 0.92f;
            const float size = std::max(6.f, std::round(13.f * scale * 2) / 2);
            const auto ink = lit ? p.textOnAccent : p.text;
            if (icon)
            {
                const float iconSize = std::max(7.f, std::round(18.f * scale));
                DrawGlyph(painter, icon, iconSize, D2D1_RECT_F{ at.x - iconSize, at.y - iconSize - 1, at.x + iconSize, at.y + 1 }, ink);
                painter.Text(label, LineFont(size, true, Side::Middle), D2D1_RECT_F{ at.x - width / 2, at.y + 1, at.x + width / 2, at.y + 2 + size * 1.4f }, ink);
            }
            else
            {
                auto bold = LineFont(size, false, Side::Middle);
                bold.bold = true;
                painter.Text(label, bold, D2D1_RECT_F{ at.x - width / 2, at.y - size, at.x + width / 2, at.y + size }, ink);
            }
        }
        const float hub = wheel::kCentreDip * scale;
        painter.FillCircle(centre, hub, p.centre);
        painter.OutlineCircle(centre, hub - 0.5f, p.centreLine, 1.f);
        const float size = std::max(7.f, std::round(15.f * scale * 2) / 2), detailSize = std::max(6.f, std::round(11.f * scale * 2) / 2);
        painter.Text(centreText, LineFont(size, true, Side::Middle), D2D1_RECT_F{ centre.x - hub, centre.y - size * 1.2f, centre.x + hub,
                     centre.y + (detail.empty() ? size * 1.2f : 0.f) }, p.text);
        painter.Text(detail, LineFont(detailSize, false, Side::Middle), D2D1_RECT_F{ centre.x - hub + 4, centre.y + 1, centre.x + hub - 4,
                     centre.y + 1 + detailSize * 1.4f }, p.subtleText);
    }
}
