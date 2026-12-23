#pragma once
#include "Painter.h"
#include "Palette.h"

#include <string>
#include <vector>

// The control kit, on every platform: how each control looks in each state, in the editors' colours.
// ControlKit (EditorFrame.h) draws them in Windows' windows; the Float shelf has its buttons too
// (shelf/ShelfDrawing.h). They are drawn in DIPs: whoever draws in pixels scales the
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
    inline constexpr float kCardRadius = 6.f;
    inline constexpr float kNavText = 14.f;     // navigation, tabs, a card's title
    inline constexpr float kSmallText = 12.f;   // a card's description, hints

    // A control's text: one line, centred down its box, ending in "…" when it doesn't fit.
    enum class Side { Left, Middle, Right };
    Painter::Font LineFont(float dip, bool semibold = false, Side side = Side::Left);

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
    // A glyph of the icon font, centred in `r`.
    void DrawGlyph(Painter& painter, wchar_t glyph, float sizeDip, const D2D1_RECT_F& r, const D2D1_COLOR_F& color);

    // ---- The editors' frame (sizes and layout maths in EditorChrome.h) ----
    // The tool bar's background, with a line under it.
    void DrawToolBar(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r);
    // A tool's tab on the tool bar: its icon over its name, and while `selected` a tinted
    // background, a semibold name and a short accent bar under it. Width: chrome::TabWidth.
    void DrawToolTab(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& label,
                     bool selected, ControlState s);
    // The 1 DIP line between groups of the tool bar.
    void DrawToolBarDivider(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r);
    // The options panel: a card with a line on its left and the tool's name at the top. Its rows
    // start chrome::kPanelPadY + chrome::kPanelTitleHeight + chrome::kPanelGap below r.top.
    void DrawSidePanel(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& title);
    // A small semibold heading over a group of the panel's controls ("Ratio", "Size").
    void DrawSectionLabel(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text);
    // The footer: a line over it, `status` on the left (what will be saved; from `textLeft`, or the
    // footer's padding when negative, and ending in "..." before `textRight`). The window draws
    // Cancel and Apply on its right.
    void DrawFooterBar(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& status, float textRight,
                       float textLeft);
    // One option of a choice shown as tiles of an icon over a short name (Annotate's Arrow, Text...):
    // tinted and outlined in the accent when `chosen`.
    void DrawToolTile(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& label,
                      bool chosen, ControlState s);

    // ---- Every window's controls ----
    // An on/off switch, `r` 40 x 20 DIPs.
    void DrawSwitch(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, bool on, ControlState s);
    // A slider's bar `track` (4 DIPs high), filled from `from` to `value` (both 0..1), and its thumb.
    void DrawSlider(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& track, float value, float from, ControlState s);
    // A text field's box; the editor draws its text and caret inside.
    void DrawField(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, bool editing, bool invalid, ControlState s);
    // A round colour swatch as large as fits in `r` with room for the focus ring around it, `glyph`
    // (an icon font character, 0 for none) on it in `ink`, and a ring around it when `selected`.
    void DrawSwatch(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const D2D1_COLOR_F& colour, wchar_t glyph,
                    const D2D1_COLOR_F& ink, bool selected, ControlState s);

    // ---- The windows' pieces: Settings, History, Rename, the inspector and the questions ----
    // A card: one setting, a group of rows, a list.
    void DrawCard(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r);
    // An item of the navigation on the left: its glyph and name; the selected one has a fill and the
    // accent's bar at its start.
    void DrawNavItem(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& text,
                     bool selected, ControlState s);
    // One row of a list (History, Rename, the inspector, a question's options): the selected row
    // filled with the accent's bar at its start (dimmer while the list hasn't the focus), the
    // hovered one lightly, and the focus ring around the focused one. The window draws its text.
    void DrawListItem(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, bool selected, bool hot, bool focused, bool active);
    // A small pill that names a state ("Undone", "Failed", "already exists"): `text` in `ink` on a
    // tint of it, and how wide it is.
    void DrawPill(Painter& painter, const D2D1_RECT_F& r, const std::wstring& text, const D2D1_COLOR_F& ink);
    float PillWidth(Painter& painter, const std::wstring& text);
    // A switch with "On" or "Off" before it, at the right of `r`.
    void DrawToggle(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, bool on, ControlState s);
    // One option of a segmented choice (Windows 11's): a grey track around the options, the selected
    // one raised in the card colour with the accent under it. Each option draws its part of the track,
    // so the options side by side make the whole.
    enum class Part { Only, First, Middle, Last };
    void DrawSegment(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, bool selected, Part part,
                     ControlState s);
    float SegmentWidth(Painter& painter, const std::wstring& text);
    // A radio button: a round mark, its text, and `detail` after it in the subtle colour.
    void DrawRadio(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, const std::wstring& detail,
                   bool selected, ControlState s);
    // A tab: its name, with the accent's bar under the selected one.
    void DrawTab(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, bool selected, ControlState s);
    float TabWidth(Painter& painter, const std::wstring& text);
    // A chip that turns something on or off: a pill, ticked and in the accent's tint while on.
    void DrawChip(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, bool on, ControlState s);
    float ChipWidth(Painter& painter, const std::wstring& text);
    // A closed drop-down list: its value and a chevron; and one row of the open list (`current` is
    // the value it has now: the accent's bar; `hot` under the mouse or the arrow keys).
    void DrawDropDown(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, bool open,
                      ControlState s);
    void DrawListRow(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, const std::wstring& text, bool current, bool hot);
    // `r` filled with `color` where it is inside the rounded rectangle `shape` (a line along a box's edge).
    void FillInside(Painter& painter, const D2D1_RECT_F& shape, float radius, const D2D1_RECT_F& r, const D2D1_COLOR_F& color);
    // The box around a text field (a native edit inside it): a line under it, the accent's while
    // the field has the focus, the error colour when what is typed can't be used.
    void DrawTextBox(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, bool focused, bool invalid, bool enabled);
    // The header of a card that folds open (Settings › Wheel's kinds of file, the accent colours):
    // glyph, title, a line under it, a count at the end, and a chevron.
    void DrawExpander(Painter& painter, const theme::EditorPalette& colors, const D2D1_RECT_F& r, wchar_t icon, const std::wstring& title,
                      const std::wstring& detail, const std::wstring& trailing, bool open, ControlState s);
    // A small picture of the wheel: `tiles` placed where the real wheel places them
    // (keyboard/WheelLayout.h), in the wheel's own colours (`palette`), tile `hot` in the accent, and
    // `centreText` over `detail` in the middle.
    struct MiniTile
    {
        std::wstring label;
        wchar_t icon = 0;
    };
    void DrawMiniWheel(Painter& painter, D2D1_POINT_2F centre, float radius, const std::vector<MiniTile>& tiles, int hot,
                       const theme::Palette& palette, const std::wstring& centreText, const std::wstring& detail);
}
