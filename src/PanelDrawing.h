#pragma once
#include "Painter.h"
#include "Palette.h"
#include "PanelLayout.h"
#include "Settings.h"
#include "TopPanel.h"
#include "WheelTypes.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

// How the top panel looks, on every platform: its pill and shadow, the sections with the mark that
// slides between them, a job's progress, and what came of it with its buttons. The window, the mouse
// and the clock are each platform's (Windows': Island.cpp); they say what to draw in a PanelState.
namespace sd::panel
{
    inline constexpr float kProgressHeightDip = 48.f;   // a job's pill
    inline constexpr float kResultHeightDip = 44.f;     // and its result's

    enum class View { Hidden, Switcher, Progress, Result };

    // A result's buttons, in their order.
    enum class Button { Open, Reveal, Float, Copy, Dismiss };
    std::vector<Button> ButtonsFor(const TopPanel::ResultActions& actions);

    // One moment of the panel. It refers to what the window keeps, and is made for each frame. Lengths are
    // window pixels, and every `...T` runs from 0 to 1.
    struct PanelState
    {
        const theme::Palette& palette;
        Style style = Style::Solid;
        float scale = 1.f;            // pixels per DIP (Scale())
        float maxContent = 0.f;       // the widest it may be on this screen
        View view = View::Hidden;

        const std::vector<WheelRing>& rings;
        float tabPos = 0.f;           // the mark: between two sections while it slides

        const std::wstring& title;
        const std::wstring& subtitle;

        size_t total = 0;             // a job: its files, and how many are done
        double done = 0.0;
        float bar = 0.f;              // the part of the bar that is filled
        float spin = 0.f;             // the spinner's angle, degrees
        bool canCancel = false, cancelled = false, overCancel = false;

        TopPanel::Outcome outcome = TopPanel::Outcome::Success;
        const TopPanel::ResultActions& actions;
        const std::vector<Button>& buttons;       // ButtonsFor(actions)
        std::span<const bool> buttonDone;         // Float and Copy, clicked: a tick
        int overButton = -1;
        bool over = false;            // the mouse is on the result

        // Where it is: the middle of the pill, the room above it for its shadow, and its size now, on the way
        // to ContentWidth() x ContentHeight().
        float centreX = 0.f, pad = 0.f;
        float width = 0.f, height = 0.f;
        float presence = 1.f;         // 0: tucked above the top edge, 1: down
        float contentT = 1.f;         // the content fading in
    };

    // Each section's name as wide as it is drawn, in DIPs, for FitScale.
    std::vector<float> NameWidths(Painter& painter, const std::vector<WheelRing>& rings, float scale);

    // The pill's size for what it shows, in whole pixels.
    float ContentHeight(const PanelState& state);
    float ContentWidth(Painter& painter, const PanelState& state);

    // Where the mouse can click, as drawn.
    struct Spots
    {
        std::optional<D2D1_RECT_F> cancel;
        std::vector<D2D1_RECT_F> buttons;   // in PanelState::buttons' order
    };
    Spots DrawPanel(Painter& painter, const PanelState& state);

    // The brand's file mark (a page with a rounded-off corner), as large as fits in `box`, centred; `done`
    // adds the accent corner that says "made by ShiftDrop". For a file that has no picture of its own.
    void DrawFileMark(Painter& painter, const D2D1_RECT_F& box, const theme::Palette& palette, bool done, float alpha = 1.f);
}
