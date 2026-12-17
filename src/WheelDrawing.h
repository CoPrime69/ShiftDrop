#pragma once
#include "Painter.h"
#include "Palette.h"
#include "Settings.h"
#include "WheelTypes.h"
#include "keyboard/WheelLabels.h"
#include "keyboard/WheelLayout.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// How the wheel looks, on every platform: the plate and its shadow, the tiles with their icons and
// labels, the centre with its count, detail and dots, the badge beside a drag picture, and every step of
// opening, turning and closing. The window, the drag and the clock are each platform's (Windows':
// Overlay.cpp); they say what to draw in a WheelState.
namespace sd::wheel
{
    // Sizes in DIPs, times the wheel's scale when drawn. The ring radii are in WheelLayout.h.
    inline constexpr float kLiftDip = 7.f;        // a hovered tile grows outward by this much
    inline constexpr float kMarginDip = 34.f;     // room around the tiles for the lift and the shadow
    // The centre's main line and the detail under it, DIPs from the wheel's centre (the dots sit
    // below them, 9 DIPs above the disc's edge).
    inline constexpr float kMainTopDip = -29.f, kMainBottomDip = -3.f;
    inline constexpr float kDetailTopDip = -1.f, kDetailBottomDip = 35.f;

    // The fonts of the labels and of the centre's two lines (Brand Guidelines › Wheel type rules).
    inline constexpr Painter::Font kLabelFont{ .dip = kLabelDip, .semibold = true };
    inline constexpr Painter::Font kMainFont{ .dip = kCentreMainDip, .semibold = true };
    inline constexpr Painter::Font kDetailFont{ .dip = kCentreDetailDip, .wraps = true, .fromTop = true, .ellipsis = true };

    // One moment of the wheel. It refers to what the window keeps, and is made for each frame. Lengths are
    // window pixels, and every `...T` runs from 0 to 1.
    struct WheelState
    {
        const theme::Palette& palette;
        Style style = Style::Solid;
        float scale = 1.f;                       // pixels per DIP
        D2D1_POINT_2F centre{};                  // of the wheel
        float inner = 0.f;                       // the centre disc's radius
        float tileIn = 0.f, tileOut = 0.f;       // inner edge of the inner ring, outer edge of the outermost

        const std::vector<WheelRing>& rings;     // the sections: a dot each
        int ring = 0;                            // the one shown
        const std::wstring& centerText;          // "3 files"
        const Layout& layout;
        const std::vector<WheelSlice>& shown;    // the visible slots (this page, plus "More")
        const std::vector<FittedLabel>& fits;    // their labels
        const std::vector<float>& hotT;          // how far each is highlighted
        // What it turned from (another section or page), while switchT < 1.
        const Layout& prevLayout;
        const std::vector<WheelSlice>& prevShown;
        const std::vector<FittedLabel>& prevFits;
        float switchT = 1.f;
        int switchDir = 1;

        int hot = kCentre;                       // the highlighted slot
        int detail = -1;                         // slot whose detail the centre shows (kept while it fades out)
        int why = -1;                            // dimmed slot whose reason the centre shows, the same way
        float whyT = 0.f;
        std::optional<Rect> picture;             // the drag picture, DIPs from the centre
        float badgeT = 0.f;                      // the centre's text fading into the badge
        D2D1_POINT_2F badgeAt{};                 // the badge's centre

        bool motion = true;                      // off: no spring on opening
        float openT = 1.f;
        bool closing = false;
        float closeT = 0.f;
        bool dropped = false;                    // closing after a drop, not because the cursor left
        float away = 0.f;                        // the cursor past the tiles: the wheel draws back a little

        const wchar_t* placeholder = nullptr;    // the placeholder build: this name on a plain ring, no slices
    };

    // An enabled slice or "More"; a dimmed slice with a reason to show.
    bool Selectable(const std::vector<WheelSlice>& shown, int slot);
    bool Explains(const std::vector<WheelSlice>& shown, int slot);

    // The badge the count moves into when the drag picture is over the centre, DIPs.
    D2D1_SIZE_F BadgeSize(Painter& painter, const WheelState& state);

    class WheelDrawing
    {
    public:
        // The whole wheel, over what is already there (nothing, for a window of its own).
        void Draw(Painter& painter, const WheelState& state);
        // The tiles' shapes are kept from frame to frame; forget them when the scale or the centre changes.
        void Forget() { m_tiles.clear(); }

    private:
        void Slices(const std::vector<WheelSlice>& slices, const std::vector<FittedLabel>& fits, const Layout& layout,
                    const std::vector<float>& hotT, float alpha, float rotation);
        void Centre();
        void CentreLine(const std::wstring& text, const D2D1_RECT_F& line, float alpha);
        void Badge();
        D2D1_POINT_2F Polar(float radius, float degrees) const;   // 0° = 12 o'clock, clockwise
        std::shared_ptr<Painter::Shape> Tile(size_t count, size_t index, float inner, float outer);
        std::shared_ptr<Painter::Shape> Keep(uint64_t key, std::shared_ptr<Painter::Shape> shape);

        Painter* m_painter = nullptr;          // during Draw
        const WheelState* m_state = nullptr;
        std::map<uint64_t, std::shared_ptr<Painter::Shape>> m_tiles;
    };
}
