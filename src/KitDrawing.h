#pragma once
#include "Painter.h"
#include "Palette.h"

#include <string>

// The control kit's buttons, on every platform: how they look in each state, in the editors' colours.
// ControlKit (EditorFrame.h) draws them in Windows' windows, with its other controls; the Float shelf
// has them too (shelf/ShelfDrawing.h). They are drawn in DIPs: whoever draws in pixels scales the
// painter around the call.
namespace sd::kit
{
    struct ControlState
    {
        bool enabled = true;
        bool hot = false;       // under the mouse
        bool pressed = false;   // the mouse is down on it
        bool focused = false;   // has the keyboard focus: drawn with a ring
    };
    inline constexpr float kControlRadius = 4.f;
    inline constexpr float kControlText = 13.f;   // the size of control labels
    inline constexpr float kDisabledAlpha = 0.4f;

    // `r` with its edges on whole device pixels (when the painter only moves), and a line width in whole
    // pixels: what FillRound and StrokeRound draw with.
    D2D1_RECT_F Snap(const Painter& painter, const D2D1_RECT_F& r);
    float PixelWidth(const Painter& painter, float widthDip);
    void FillRound(Painter& painter, const D2D1_RECT_F& r, const D2D1_COLOR_F& color, float radius);
    void StrokeRound(Painter& painter, const D2D1_RECT_F& r, const D2D1_COLOR_F& color, float width, float radius);   // inside `r`
    // The keyboard focus ring around `r`, kept inside what can be drawn.
    void DrawFocusRing(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, float radius);

    void DrawButton(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, wchar_t icon, bool primary, ControlState s);
    // A glyph alone, filled only while hot, pressed or `on`.
    void DrawIconButton(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, wchar_t icon, bool on, ControlState s);
}
