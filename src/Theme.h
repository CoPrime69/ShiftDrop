#pragma once
#include "Accent.h"
#include "Palette.h"
#include "Settings.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Colours, sizes, motion and the frosted-glass snapshot shared by the wheel and the top panel.
//
// Every colour a window draws with comes from here: the brand's colours (Brand Guidelines > Colour)
// in `brand`, the tokens of one theme built from them (Tokens), and what each kind of window takes
// from those (Palette for the wheel, the top panel, the result card and the shelf; EditorPalette for
// the Direct2D editors; DialogColors for the windows of standard controls). UI files never write a
// colour of their own. The builders are pure (TokensFor and MakePalette in Palette.h, which is every
// platform's; MakeEditorColors and MakeDialog in ThemeTokens.cpp), so the unit tests check every text
// colour reads on what it sits on.
namespace sd::theme
{
    // From the Windows light/dark app setting (or the Settings window's override) and the accent colour
    // (accent::Current(), Settings › Accent colour), read each time a wheel opens so a change applies
    // without a restart.
    Palette Current(Style style);
    // Settings > Theme: follow Windows, or always light or dark. Every window that asks Current()
    // follows it: the wheel, the top panel, the shelf, Settings and the editors. UI thread.
    void SetChoice(ThemeChoice choice);
    bool IsDark();   // the theme Current() uses now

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
    EditorPalette EditorColors();
    EditorPalette MakeEditorColors(bool dark, const accent::Variants& tones);

    // The title bar of `hwnd` light or dark; on Windows 11 also filled with `caption` (left as
    // Windows draws it by default).
    void ApplyDarkCaption(HWND hwnd, bool dark, COLORREF caption = CLR_INVALID);
    COLORREF ToColorRef(const D2D1_COLOR_F& c);

    // How wide `text` is in `format` (with `typography`, such as tabular figures, if given), in DIPs.
    float TextWidth(IDWriteFactory* dwrite, std::wstring_view text, IDWriteTextFormat* format, IDWriteTypography* typography = nullptr);

    // The GDI colours of the windows built from standard controls (Settings, History, Rename, the
    // inspector), light or dark like everything else that asks Current(): the Tokens, laid over the
    // window where they are see-through. `lightBackground` is the system colour the window had in
    // light mode: COLOR_WINDOW windows are a card (white), COLOR_BTNFACE ones the grey window.
    struct DialogColors
    {
        bool dark = false;
        COLORREF background = 0;   // the window behind the controls
        COLORREF text = 0;
        COLORREF field = 0;        // edit boxes, drop-down lists and list views
        COLORREF card = 0;         // one setting's card
        COLORREF cardLine = 0;     // its edge
        COLORREF divider = 0;      // between rows and sections
        COLORREF navSelected = 0;  // the selected navigation item
        COLORREF subtleText = 0;   // a setting's description
        COLORREF muted = 0;        // hints, and what no longer counts (an undone run)
        COLORREF problem = 0;      // what can't be used or went wrong (a name Rename refuses, a failed run)
        COLORREF ok = 0, warn = 0, info = 0;
        COLORREF accentText = 0;   // links and the accent as text
    };
    DialogColors Dialog(int lightBackground = COLOR_WINDOW);
    DialogColors MakeDialog(bool dark, const accent::Variants& tones, int lightBackground = COLOR_WINDOW);

    // Pixels per DIP for a monitor: its DPI scale times the size preset. Auto also follows the
    // monitor's height in DIPs, so a 1440p screen gets a larger wheel than a 1080p one at the same
    // DPI (within limits, so it never gets silly on huge or tiny screens).
    float ScaleFor(HMONITOR monitor, WheelSize size);

    // Windows' "Animation effects" setting (Settings > Accessibility > Visual effects). Off: no
    // springs or slides, things just appear.
    bool AnimationsOn();

    struct Pixels   // CPU copy of an image, so D2D bitmaps can be rebuilt after a device loss
    {
        std::vector<uint32_t> px;   // premultiplied BGRA, top-down
        UINT w = 0, h = 0;
    };
    // The screen inside `rect` (physical pixels), shrunk by `step` and blurred. Used for the Glass
    // style; kept in memory only. Must be called before our window covers that area.
    Pixels CaptureBlurred(const RECT& rect, int step);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> ToBitmap(ID2D1RenderTarget* rt, const Pixels& pixels);
    // The shell's thumbnail of a file (Explorer's cache, so usually instant), or its icon, at most
    // `px` pixels on its longer side. Empty when the shell has none. Worker threads with COM, too.
    Pixels ShellThumbnail(const std::wstring& path, UINT px);

    // Windows 11 has Segoe UI Variable and Segoe Fluent Icons; Windows 10 has Segoe UI and Segoe
    // MDL2 Assets, with the same icon code points.
    std::wstring TextFamily(IDWriteFactory* dwrite);
    std::wstring IconFamily(IDWriteFactory* dwrite);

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
