// The Float shelf's look is locked, as the wheel's is: this draws it in the states it can be in, and
// compares each with its recorded picture (Pictures.h).
#include "Pictures.h"
#include "TestUtil.h"
#include "shelf/ShelfWindow.h"

#include <format>
#include <functional>

namespace sd
{
    // Shelf's friend: puts a shelf in a state and draws it, with no window, cursor or clock.
    struct ShelfPictures
    {
        using Part = shelf::Part;
        using Edge = shelf::Edge;

        Shelf shelf;
        bool ready = false;

        // On a screen of 800 x 600 DIPs with 40 of them kept by a taskbar at the bottom.
        explicit ShelfPictures(Style style = Style::Solid, bool dark = false, float scale = 1.f, Edge edge = Edge::None) : shelf(nullptr, L"")
        {
            ready = shelf.InitGraphics();
            if (!ready)
                return;
            const auto tones = accent::Preset(accent::Choice::Tide);
            shelf.m_painter = std::make_unique<D2DPainter>(shelf.m_d2d.Get(), shelf.m_dwrite.Get(), shelf.m_textFamily, shelf.m_iconFamily);
            shelf.m_painter->SetScale(scale);
            shelf.m_scale = scale;
            shelf.m_metrics = shelf::Metrics(scale);
            shelf.m_appearance.style = style;
            shelf.m_palette = theme::MakePalette(style, dark, tones);
            shelf.m_controls = theme::MakeEditorColors(dark, tones);
            shelf.m_screen = { 0.f, 0.f, 800.f * scale, 600.f * scale };
            shelf.m_work = { 0.f, 0.f, 800.f * scale, 560.f * scale };
            shelf.m_edge = edge;
            shelf.m_presence = shelf.m_open = 1.f;
        }

        static theme::Pixels Thumb(UINT w, UINT h)
        {
            theme::Pixels p;
            p.w = w;
            p.h = h;
            for (UINT y = 0; y < h; ++y)
                for (UINT x = 0; x < w; ++x)
                    p.px.push_back(0xFF000000u | (40 + x * 4 % 200) << 16 | (200 - y * 3 % 180) << 8 | (80 + (x + y) % 100));
            return p;
        }
        shelf::Item Item(const std::wstring& name, const std::wstring& detail, theme::Pixels thumb = {}, bool folder = false)
        {
            shelf::Item item;
            item.path = L"C:\\Files\\" + name;
            item.name = name;
            item.detail = detail;
            item.folder = folder;
            if (!thumb.px.empty())
                item.picture = shelf.m_painter->MakePicture(std::move(thumb));
            return item;
        }
        // A wide picture, a tall one, a document without a thumbnail, a folder and one still being looked at,
        // over again.
        void Files(size_t count)
        {
            for (size_t i = 0; i < count; ++i)
                switch (i % 5)
                {
                case 0: shelf.m_items.push_back(Item(L"Sunset over the bay.jpg", L"2.4 MB · Holiday", Thumb(64, 40))); break;
                case 1: shelf.m_items.push_back(Item(L"Portrait.png", L"812 KB · Pictures", Thumb(30, 64))); break;
                case 2: shelf.m_items.push_back(Item(L"A report whose name goes on for longer than the shelf is wide.docx", L"96 KB · A folder whose name is long too")); break;
                case 3: shelf.m_items.push_back(Item(L"Invoices", L"Folder · Documents", {}, true)); break;
                default: shelf.m_items.push_back(Item(L"Notes.txt", L"")); break;
                }
            shelf.m_selection.Resize(shelf.m_items.size());
        }
        void Folder() { shelf.m_items.push_back(Item(L"Invoices", L"Folder · Documents", {}, true)); }
        void Pin(size_t item) { shelf.m_pinned.push_back(shelf.m_items[item]); }
        void Recent(size_t count)
        {
            for (size_t i = 0; i < count; ++i)
                shelf.m_recent.push_back(Item(std::format(L"Sunset ({}).webp", i + 1), L"310 KB · Holiday", Thumb(64, 40)));
        }
        void DropDown() { shelf.m_dropDown = true; }
        void Select(size_t item, bool add = false) { shelf.m_selection.Click(item, add, false); }
        void Over(Part part, size_t item = 0) { shelf.m_hover = { part, item }; }
        void Press()
        {
            shelf.m_press = shelf.m_hover;
            shelf.m_pressed = true;
        }
        // The keyboard is on this header button, or on a row or one of its buttons.
        void KeyOn(Part part)
        {
            shelf.m_active = true;
            shelf.m_keyPart = part;
        }
        void KeyOn(size_t row, int button = -1)
        {
            shelf.m_active = true;
            shelf.m_focus = row;
            shelf.m_rowButton = button;
        }
        void Scrolled(float rows) { shelf.m_scroll = rows * shelf.m_metrics.row; }
        void Note(const std::wstring& note) { shelf.m_note = note; }
        void FilesOverIt() { shelf.m_dropHover = true; }
        void Open(float open) { shelf.m_open = open; }         // 0: folded into the tab
        void Presence(float presence) { shelf.m_presence = presence; }
        void Moving() { shelf.m_moving = true; }
        void Growing(float height) { m_growing = height; }     // how much of its height it has reached

        HRESULT Draw(test::Picture& out)
        {
            shelf.m_h = shelf::PanelHeight(shelf.m_metrics, shelf.Shape(shelf.Entries())) * m_growing;
            const auto at = shelf::Dock({ 240.f * shelf.m_scale, 120.f * shelf.m_scale, 240.f * shelf.m_scale + shelf.m_metrics.width, 120.f * shelf.m_scale + shelf.m_h },
                                        shelf.m_work, shelf.m_edge);
            shelf.m_x = at.left;
            shelf.m_y = at.top;
            shelf.Measure();
            return test::DrawPicture(shelf.m_d2d.Get(), shelf.m_size, out, [this](ID2D1RenderTarget* target) {
                shelf.m_rt = target;
                shelf.DrawShelf();
                shelf.m_rt = nullptr;
            });
        }

    private:
        float m_growing = 1.f;
    };
}

using namespace sd;
using namespace sd::test;

namespace
{
    struct State
    {
        const wchar_t* name;
        std::function<HRESULT(Picture&)> draw;
    };
    template <class Set>
    std::function<HRESULT(Picture&)> With(Style style, bool dark, float scale, shelf::Edge edge, Set set)
    {
        return [=](Picture& out) {
            ShelfPictures p(style, dark, scale, edge);
            RETURN_HR_IF(E_FAIL, !p.ready);
            set(p);
            return p.Draw(out);
        };
    }

    const std::vector<State>& States()
    {
        using P = ShelfPictures;
        using shelf::Edge;
        using shelf::Part;
        constexpr auto solid = Style::Solid, glass = Style::Glass;
        static const std::vector<State> states = {
            // Holding files
            { L"files-light", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(5); }) },
            { L"files-dark", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(5); p.Pin(1); }) },
            { L"one-file", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(1); }) },
            { L"one-folder", With(solid, true, 1.f, Edge::None, [](P& p) { p.Folder(); }) },
            { L"more-than-fit", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(12); p.Pin(0); }) },
            { L"scrolled", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(12); p.Scrolled(2.4f); p.Over(Part::Item, 4); }) },
            { L"scrolled-to-the-end", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(8); p.Scrolled(3.f); }) },
            // The mouse
            { L"over-a-row", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Item, 1); }) },
            { L"over-a-row-dark", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Pin(2); p.Over(Part::Item, 2); }) },
            { L"over-the-row-pin", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::PinItem, 0); }) },
            { L"over-open", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Open, 0); }) },
            { L"over-show-in-folder", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Reveal, 1); }) },
            { L"pressing-remove", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Remove, 1); p.Press(); }) },
            { L"over-the-title", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::DropDown); }) },
            { L"over-the-pin", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Pin); }) },
            { L"over-clear-all", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Clear); }) },
            { L"pressing-clear-all", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Clear); p.Press(); }) },
            { L"pressing-close", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Close); p.Press(); }) },
            { L"over-the-handle", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.Over(Part::Footer); }) },
            // Selected, and the keyboard
            { L"selected", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.Select(0); p.Select(2, true); p.Over(Part::Item, 2); }) },
            { L"selected-dark", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(4); p.Select(1); p.KeyOn(1); }) },
            { L"key-on-a-row", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.KeyOn(1); }) },
            { L"key-on-a-row-button", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.KeyOn(0, 1); }) },
            { L"key-on-the-title", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(2); p.KeyOn(Part::DropDown); }) },
            { L"key-on-the-pin", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(2); p.KeyOn(Part::Pin); }) },
            { L"key-on-clear-all", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(2); p.KeyOn(Part::Clear); }) },
            { L"key-on-close", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(2); p.KeyOn(Part::Close); }) },
            { L"note", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(2); p.Note(L"Copied, paste it into a folder or an app"); }) },
            // Empty
            { L"empty-light", With(solid, false, 1.f, Edge::None, [](P&) {}) },
            { L"empty-dark", With(solid, true, 1.f, Edge::None, [](P&) {}) },
            { L"empty-files-over-it", With(solid, false, 1.f, Edge::None, [](P& p) { p.FilesOverIt(); }) },
            { L"empty-note", With(solid, true, 1.f, Edge::None, [](P& p) { p.Note(L"The dropped file could not be saved"); }) },
            { L"files-over-it", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.FilesOverIt(); }) },
            // The title's lists
            { L"lists-light", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.Pin(0); p.Pin(3); p.Recent(4); p.DropDown(); p.Over(Part::Item, 5); }) },
            { L"lists-dark", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Pin(1); p.Recent(1); p.DropDown(); p.KeyOn(1, 0); }) },
            { L"lists-empty", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.DropDown(); }) },
            // At the screen's edges, folded, and on the way
            { L"right", With(solid, false, 1.f, Edge::Right, [](P& p) { p.Files(3); }) },
            { L"left-dark", With(solid, true, 1.f, Edge::Left, [](P& p) { p.Files(3); }) },
            { L"top", With(solid, false, 1.f, Edge::Top, [](P& p) { p.Files(2); }) },
            { L"bottom-dark", With(solid, true, 1.f, Edge::Bottom, [](P& p) { p.Files(2); }) },
            { L"tab-right", With(solid, false, 1.f, Edge::Right, [](P& p) { p.Files(3); p.Open(0.f); }) },
            { L"tab-left-many-dark", With(solid, true, 1.f, Edge::Left, [](P& p) { p.Files(128); p.Open(0.f); }) },
            { L"tab-top", With(solid, false, 1.f, Edge::Top, [](P& p) { p.Files(12); p.Open(0.f); }) },
            { L"tab-empty", With(solid, false, 1.f, Edge::Right, [](P& p) { p.Open(0.f); }) },
            { L"folding", With(solid, false, 1.f, Edge::Right, [](P& p) { p.Files(3); p.Open(0.8f); }) },
            { L"nearly-folded", With(solid, true, 1.f, Edge::Bottom, [](P& p) { p.Files(3); p.Open(0.25f); }) },
            { L"appearing", With(solid, false, 1.f, Edge::Right, [](P& p) { p.Files(3); p.Presence(0.3f); }) },
            { L"appearing-in-the-open", With(solid, true, 1.f, Edge::None, [](P& p) { p.Files(3); p.Presence(0.3f); }) },
            { L"growing", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(4); p.Growing(0.7f); }) },
            { L"moving", With(solid, false, 1.f, Edge::None, [](P& p) { p.Files(2); p.Moving(); }) },
            // Glass, and other sizes
            { L"glass-light", With(glass, false, 1.f, Edge::None, [](P& p) { p.Files(3); p.Over(Part::Item, 0); }) },
            { L"glass-dark", With(glass, true, 1.f, Edge::Right, [](P& p) { p.Files(3); p.Select(1); }) },
            { L"scaled-125", With(solid, false, 1.25f, Edge::None, [](P& p) { p.Files(4); p.Pin(0); p.Over(Part::Open, 1); }) },
            { L"scaled-150-dark", With(solid, true, 1.5f, Edge::Right, [](P& p) { p.Files(7); p.Scrolled(1.f); p.KeyOn(2, 2); }) },
            { L"scaled-150-empty", With(solid, false, 1.5f, Edge::None, [](P& p) { p.KeyOn(Part::Close); }) },
            { L"scaled-150-lists", With(solid, false, 1.5f, Edge::None, [](P& p) { p.Files(2); p.Pin(0); p.Recent(2); p.DropDown(); }) },
            { L"scaled-150-tab", With(solid, true, 1.5f, Edge::Right, [](P& p) { p.Files(2); p.Open(0.f); }) },
        };
        return states;
    }
}

TEST(ShelfDrawing, EveryStateLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    for (const auto& state : States())
        CheckPicture(L"shelf", state.name, state.draw);
}
