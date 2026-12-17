#pragma once
#include "Accent.h"
#include "Settings.h"
#include "platform/DrawTypes.h"

#include <cstdint>

// The brand's colours, one theme's tokens built from them, the palettes of the wheel, the top panel and
// the editors, how their motion eases and how their edges are kept crisp: the part of Theme.h that needs
// nothing from Windows.
namespace sd::theme
{
    // The kit's colours, 0xRRGGBB.
    namespace brand
    {
        inline constexpr uint32_t kInk = 0x15171E;        // N900: text, the mark
        inline constexpr uint32_t kN0 = 0xFFFFFF;         // surface
        inline constexpr uint32_t kN25 = 0xF6F7F9;        // page
        inline constexpr uint32_t kN50 = 0xEEF0F3;        // surface 2
        inline constexpr uint32_t kN100 = 0xE3E5EA;       // border
        inline constexpr uint32_t kN200 = 0xD5D8DE;       // strong border
        inline constexpr uint32_t kN500 = 0x6B7180;       // text 3
        inline constexpr uint32_t kN600 = 0x4A4F5A;       // text 2
        inline constexpr uint32_t kN800 = 0x22252D;       // icons
        inline constexpr uint32_t kN950 = 0x0E1014;       // dark page
        inline constexpr uint32_t kDarkText = 0xF2F3F5;   // the dark theme's text, text 2 and text 3
        inline constexpr uint32_t kDarkText2 = 0xB4B9C3;
        inline constexpr uint32_t kDarkText3 = 0x8A909C;
        inline constexpr uint32_t kDarkBorder = 0x2A2E37;
        // Status, on light and on dark. The kit has no info colour: it is the Blue preset's tones.
        inline constexpr uint32_t kOk = 0x1D7F4A, kOkOnDark = 0x4ADE80;
        inline constexpr uint32_t kWarn = 0x8A5A00, kWarnOnDark = 0xF5C04A;
        inline constexpr uint32_t kError = 0xC02B2B, kErrorOnDark = 0xFF7A7A;
        inline constexpr uint32_t kInfo = 0x0067C0, kInfoOnDark = 0x60A5FA;
        // The letters that tell PDFs apart in the page view and the Merge list (A, B, C...), white on
        // the colour in both themes: Tide, purple and orange as the App Editors page shows them, then
        // blue, pink, green, red and graphite.
        inline constexpr uint32_t kFileTags[] = { 0x0B7A69, 0x7B3FC4, 0xB85000, 0x0067C0, 0xB4246F, 0x1D7F4A, 0xC02B2B, 0x4A4F5A };
    }

    D2D1_COLOR_F Rgb(uint32_t rgb, float alpha = 1.f);   // 0xRRGGBB
    uint32_t RgbOf(const D2D1_COLOR_F& c);                // back to 0xRRGGBB, alpha dropped

    // One theme's colours for the windows you work in (App Windows and App Editors pages): Settings,
    // History, Rename, the inspector, the question dialogs and the editors.
    struct Tokens
    {
        bool dark = false;
        D2D1_COLOR_F window;         // behind everything (Mica-like grey); the title bar is tinted with it
        D2D1_COLOR_F card;           // a card on the window: one setting, a side panel, a list
        D2D1_COLOR_F cardLine;       // the card's 1 px edge
        D2D1_COLOR_F divider;        // between the rows of a card and the sections of a panel
        D2D1_COLOR_F navSelected;    // the selected navigation item or tab, behind its text
        D2D1_COLOR_F text;           // body text and labels
        D2D1_COLOR_F subtleText;     // descriptions under a setting, secondary values
        D2D1_COLOR_F faintText;      // placeholders and hints, on a card or the window
        D2D1_COLOR_F control, controlHover, controlDown;   // buttons, segmented choices, drop-downs
        D2D1_COLOR_F controlLine;    // their edge
        D2D1_COLOR_F field;          // an edit box
        D2D1_COLOR_F border;         // around thumbnails and list rows
        D2D1_COLOR_F strongBorder;   // a switch's or a check box's outline when off
        D2D1_COLOR_F stage;          // the picture's well in an editor
        D2D1_COLOR_F track;          // the timeline's well
        D2D1_COLOR_F paper;          // a light card in both themes, for dark ink (signatures, PDF pages)
        D2D1_COLOR_F paperText, paperFaint, paperLine;   // text, hints and rules on paper
        D2D1_COLOR_F ok, warn, error, info;              // status text and marks, readable on the window and cards
        D2D1_COLOR_F shadow;         // floating windows and menus
    };
    Tokens TokensFor(bool dark);

    // How well `text` reads on `background` (WCAG 2 contrast ratio, 1 to 21), each first laid over
    // what is under it: `background` over `under`, `text` over that.
    double Contrast(const D2D1_COLOR_F& text, const D2D1_COLOR_F& background, const D2D1_COLOR_F& under = { 1.f, 1.f, 1.f, 1.f });
    D2D1_COLOR_F Over(const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom);   // `top` composited on `bottom`, opaque if it is

    // The always-on surfaces (App UI page): the wheel, the top panel, the result card, the shelf.
    struct Palette
    {
        bool dark = true;
        D2D1_COLOR_F accent, accentHi, textOnAccent;   // the hovered tile and the active section: fill, its rim, its text
        D2D1_COLOR_F accentMark;                       // the current wheel's dot and progress: the accent as a mark on the theme
        D2D1_COLOR_F text, textDim, shadow;            // labels; a dimmed tile's label; the wheel's shadow
        D2D1_COLOR_F subtleText;                       // the centre's detail line and the card's sizes
        D2D1_COLOR_F disc, discLine;                   // the round plate behind the tiles
        D2D1_COLOR_F tile, tileLine, centre, centreLine;   // wheel tiles and centre
        D2D1_COLOR_F dot;                              // the other wheels' dots in the centre
        D2D1_COLOR_F glassTint;                        // over the blurred backdrop (Glass style)
        D2D1_COLOR_F panel, panelLine, panelText, panelTextDim, keycap;   // top panel, result card and shelf
        D2D1_COLOR_F panelAccent, panelTextOnAccent;   // the accent on the top panel: the active section and the done mark
        D2D1_COLOR_F hover;                            // a hovered row or button on the panel or the shelf
        D2D1_COLOR_F ok, warn, error, info;            // status, readable on the panel
        D2D1_COLOR_F track;                            // under a progress bar and a spinner's arc
        D2D1_COLOR_F page, pageLine, pageMark;         // the brand's file mark: a page, its edge, the done corner (DrawFileMark)
    };
    Palette MakePalette(Style style, bool dark, const accent::Variants& tones);

    // The colours of the Direct2D editors (the PDF page view and Merge list, the picture editor, the
    // video and audio timeline editor), light or dark like everything else that asks Current(), with
    // the accent's tone for that theme (accent::Variants) so text on it and next to it reads.
    struct EditorPalette
    {
        bool dark = true;
        D2D1_COLOR_F window;              // behind everything; the title bar is tinted with it
        D2D1_COLOR_F panel;               // side panels, lists and grids (a card)
        D2D1_COLOR_F stage, track;        // the picture and the timeline wells
        D2D1_COLOR_F line, text, textDim, textFaint;   // dividers; text; secondary text; hints
        D2D1_COLOR_F control, controlHover, controlDown, controlLine;   // buttons and fields
        D2D1_COLOR_F field;               // an edit box while you type in it
        D2D1_COLOR_F thumb;               // a slider's knob
        D2D1_COLOR_F selected;            // the selected tab or tool, behind its label
        D2D1_COLOR_F border;              // around thumbnails and rows
        D2D1_COLOR_F accent, accentHover, onAccent;
        D2D1_COLOR_F accentSoft;          // the selection
        D2D1_COLOR_F danger, dangerSoft, onDanger, focus, shadow;
        D2D1_COLOR_F ok, warn, info;      // status text
        D2D1_COLOR_F paper, paperText, paperFaint, paperLine;   // a light card for dark ink, in both themes (Tokens)
        // The kit's controls (App Editors page): a chip's outline and a slider's bar; an off switch's
        // outline and knob; the line under a text field.
        D2D1_COLOR_F chipLine, outline, fieldLine;
    };
    EditorPalette MakeEditorColors(bool dark, const accent::Variants& tones);

    D2D1_COLOR_F Mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t);
    D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& c, float alphaFactor);
    float EaseOutCubic(float t);
    float EaseInOutCubic(float t);
    // A lightly damped spring from 0 to 1 over t = 0..1: overshoots by about 8% and settles.
    float Spring(float t);

    // Crisp edges for the control kit. `r` (DIPs) with each edge on the nearest device pixel edge, at
    // `scaleX` x `scaleY` pixels per DIP with the DIP origin `dx`, `dy` DIPs into the device; something
    // thinner than a pixel stays one pixel. A line `widthDip` wide in whole pixels (one at least, rounded
    // down unless nearly the next), DIPs.
    D2D1_RECT_F SnapToPixels(const D2D1_RECT_F& r, float dx, float dy, float scaleX, float scaleY);
    float PixelLine(float widthDip, float scale);
    // The keyboard focus ring's rectangle: 2 DIPs around `control`, but inside `bounds` (what can be
    // drawn: a control that fills its own window still shows its whole ring).
    D2D1_RECT_F FocusRingRect(const D2D1_RECT_F& control, const D2D1_RECT_F& bounds);
}
