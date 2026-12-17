#pragma once
#include "KitDrawing.h"
#include "Painter.h"
#include "Palette.h"
#include "Settings.h"
#include "shelf/ShelfGeometry.h"
#include "shelf/ShelfStore.h"

#include <memory>
#include <string>
#include <vector>

// How the Float shelf looks, on every platform: its panel and shadow, the header with its buttons, the
// rows of files, the handle that drags them all, the empty shelf's drop target, and the slim tab it folds
// into. The window, the mouse and the clock are each platform's (Windows': ShelfWindow.cpp); they say what
// to draw in a ShelfState.
namespace sd::shelf
{
    struct Item
    {
        std::wstring path;
        std::wstring name, detail;
        bool folder = false;
        bool requested = false;                      // a thumbnail is on its way (or arrived)
        std::shared_ptr<Painter::Picture> picture;   // its thumbnail; null for none
    };

    // What the list shows: the shelf's items, or (the header's drop-down) the Pinned items and the
    // Recent conversions under their headings. A row of the list is an Entry; in the shelf's own
    // list entry i is item i.
    enum class List { Shelf, Pinned, Recent };
    struct Entry
    {
        List list = List::Shelf;
        size_t index = 0;
        bool label = false;   // the heading over `list`'s items
    };

    // One moment of the shelf. It refers to what the window keeps, and is made for each frame. Everything
    // is in the pixels of `layout`, which the caller moves the painter to.
    struct ShelfState
    {
        const theme::Palette& palette;
        const theme::EditorPalette& controls;   // its buttons' colours
        Style style = Style::Solid;
        const Metrics& metrics;

        const std::vector<Item>& items;
        const std::vector<Item>& pinned;
        const std::vector<Item>& recent;
        bool dropDown = false;                  // the list shows the last two
        const std::vector<Entry>& entries;
        const ListShape& shape;                 // of the entries
        const Selection& selection;
        const std::wstring& note;               // in the handle's place for a moment ("Copied")

        // Where it is.
        Box shown;                              // the panel as it is now: folding, sliding, appearing
        Box work;                               // the screen's work area
        const Layout& layout;                   // the open panel's content
        Edge edge = Edge::None;
        bool moving = false;                    // following the mouse
        float open = 1.f;                       // 0 folded into the tab .. 1 open
        float scroll = 0.f;

        // The mouse and the keyboard.
        Hit hover, press;
        bool pressed = false;
        bool dropHover = false;                 // files are being dragged over it
        bool active = false;                    // has the keyboard
        Part keyPart = Part::None;              // on a header button; None = the list
        size_t focus = 0;                       // the list's current entry
        int rowButton = -1;                     // and the button of it (kRowButtons), or -1
    };

    // The header's drop-down button, from the title's start, in pixels: ListShape::dropDown.
    float DropDownWidth(Painter& painter, bool dropDown, float scale);
    // How much of the open panel's content shows while it folds: 0 for none.
    float ContentAlpha(float open);

    void DrawShelf(Painter& painter, const ShelfState& state);
}
