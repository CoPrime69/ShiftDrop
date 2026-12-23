// The windows' controls look as they did: this draws the control kit's in their states, and compares
// them with recorded pictures (Pictures.h).
#include "EditorFrame.h"
#include "Pictures.h"
#include "TestUtil.h"

#include <functional>

using namespace sd;
using namespace sd::test;

namespace
{
    using Kit = ControlKit;
    constexpr Kit::ControlState kStates[] = {
        {},                             // at rest
        { true, true },                 // under the mouse
        { true, true, true },           // pressed
        { true, false, false, true },   // with the keyboard
        { false },                      // can't be used
    };

    // Each control once in each state, across; places that don't fall on whole pixels too, as layouts give.
    void Buttons(Kit& kit)
    {
        float x = 12.f;
        for (const auto& s : kStates)
        {
            const auto at = [&](float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); };
            kit.DrawButton(at(12, 110, 32), L"Clear all", 0, false, s);
            kit.DrawButton(at(52, 110, 32), L"Open", 0xE8E5, false, s);
            kit.DrawButton(at(92, 32, 32), L"", 0xE711, false, s);
            kit.DrawButton(at(92.4f, 60, 31.5f), L"A label that is too long", 0xE8E5, true, s);
            kit.DrawButton(at(132, 110, 32), L"Apply", 0, true, s);
            kit.DrawIconButton(at(172, 34, 34), 0xE7A7, false, s);
            kit.DrawIconButton(D2D1::RectF(x + 44, 172, x + 78, 206), 0xE718, true, s);
            kit.DrawIconButton(D2D1::RectF(x + 86.3f, 176.6f, x + 110.3f, 200.6f), 0xE711, false, s);
            for (const bool on : { false, true })
            {
                const float y = on ? 250.f : 218.f;
                kit.DrawSwitch(at(y, 40, 20), on, s);
                kit.DrawSlider(D2D1::RectF(x + 52, y + 8, x + 108, y + 12), on ? 0.7f : 0.2f, on ? 0.5f : 0.f, s);
            }
            kit.DrawField(at(284, 110, 32), false, false, s);
            kit.DrawField(at(324, 52, 32), true, false, s);
            kit.DrawField(D2D1::RectF(x + 58, 324, x + 110, 356), false, true, s);
            kit.DrawSwatch(at(364, 32, 32), D2D1::ColorF(0x2E8B57), 0, D2D1::ColorF(1, 1, 1), false, s);
            kit.DrawSwatch(D2D1::RectF(x + 40, 364, x + 72, 396), D2D1::ColorF(0xE0A030), 0xE73E, D2D1::ColorF(0, 0, 0), true, s);
            kit.DrawToolTile(D2D1::RectF(x + 76, 364, x + 120, 404), 0xE70F, L"Text", false, s);
            kit.DrawToolTile(at(408, 52, 48), 0xE70F, L"Arrow", true, s);
            kit.DrawDropDown(at(464, 110, 32), L"Segoe UI Variable Display", s.pressed, s);
            kit.DrawChip(at(504, 110, 28), L"16:9", false, s);
            kit.DrawChip(at(540, 110, 28), L"Square", true, s);
            x += 128.f;
        }
    }

    void Pieces(Kit& kit)
    {
        const auto& c = kit.Theme();
        kit.DrawToolBar(D2D1::RectF(0, 0, 660, 62));
        kit.DrawToolBarDivider(D2D1::RectF(330, 14, 331, 48));
        float x = 12.f;
        for (const auto& s : kStates)
        {
            const bool chosen = s.focused || s.pressed;
            kit.DrawToolTab(D2D1::RectF(x, 6, x + 60, 56), 0xE7A8, L"Crop", chosen, s);
            kit.DrawNavItem(D2D1::RectF(x, 76, x + 120, 112), 0xE713, L"General", chosen, s);
            kit.DrawSegment(D2D1::RectF(x, 120, x + 40, 152), L"One", chosen, Kit::Part::First, s);
            kit.DrawSegment(D2D1::RectF(x + 40, 120, x + 80, 152), L"Two", !chosen, Kit::Part::Middle, s);
            kit.DrawSegment(D2D1::RectF(x + 80, 120, x + 120, 152), L"More", false, Kit::Part::Last, s);
            kit.DrawSegment(D2D1::RectF(x, 160, x + 60, 192), L"Only", true, Kit::Part::Only, s);
            kit.DrawRadio(D2D1::RectF(x, 200, x + 120, 224), L"Quiet", L"-23 LUFS", chosen, s);
            kit.DrawTab(D2D1::RectF(x, 232, x + 100, 268), L"Windows", chosen, s);
            kit.DrawToggle(D2D1::RectF(x, 272, x + 110, 304), chosen, s);
            kit.DrawTextBox(D2D1::RectF(x, 312, x + 110, 344), s.focused, s.pressed, s.enabled);
            kit.DrawListItem(D2D1::RectF(x, 352, x + 120, 388), chosen, s.hot, s.focused, s.enabled);
            kit.DrawListRow(D2D1::RectF(x, 396, x + 120, 426), L"An item", chosen, s.hot);
            x += 128.f;
        }
        const auto card = D2D1::RectF(12, 440, 330, 500);
        kit.DrawCard(card);
        kit.DrawExpander(card, 0xE790, L"Accent colour", L"What buttons and the wheel light up in", L"6", false, {});
        kit.DrawExpander(D2D1::RectF(340, 440, 650, 500), 0, L"Photos", L"", L"12 of 14", true, { true, true });
        kit.DrawPill(D2D1::RectF(12, 510, 92, 530), L"Undone", c.warn);
        kit.DrawGlyph(0xE8B7, 22.f, D2D1::RectF(100, 508, 130, 534), c.accent);
        kit.DrawParagraph(L"What this does, told at some length, so that it has to go on to a second line and then to a third one.", 12.f, DWRITE_FONT_WEIGHT_NORMAL,
                          D2D1::RectF(140, 508, 330, 570), c.textDim);
        kit.DrawSidePanel(D2D1::RectF(340.5f, 508, 650.5f, 620), L"Crop");
        kit.DrawSectionLabel(D2D1::RectF(362, 556, 500, 574), L"Ratio");
        kit.DrawFocusRing(D2D1::RectF(0, 600, 60, 630), 4.f);
        kit.DrawFooterBar(D2D1::RectF(0, 630, 660, 686), L"Saves a copy next to the original, with a name that says what was done to it", 400.f);
        const std::vector<Kit::MiniTile> tiles = { { L"JPG", 0 }, { L"PNG", 0 }, { L"WebP", 0 }, { L"Move", 0xE8DE }, { L"Copy", 0xE8C8 } };
        kit.DrawMiniWheel(D2D1::Point2F(90, 770), 76.f, tiles, 1, theme::MakePalette(Style::Solid, c.dark, accent::Preset(accent::Choice::Tide)), L"Convert", L"3 files");
        kit.DrawMiniWheel(D2D1::Point2F(260, 770), 60.f, { tiles.front() }, -1, theme::MakePalette(Style::Solid, c.dark, accent::Preset(accent::Choice::Tide)), L"One", L"");
    }

    struct Sheet
    {
        const wchar_t* name;
        void (*draw)(Kit&);
        SIZE size;   // DIPs
        bool dark = false;
        float dpi = 96.f;
        D2D1_MATRIX_3X2_F under = D2D1::Matrix3x2F::Identity();   // what the window already moved or scaled by
    };

    const Sheet kSheets[] = {
        { L"buttons-light", Buttons, { 660, 580 } },
        { L"buttons-dark", Buttons, { 660, 580 }, true },
        { L"buttons-150", Buttons, { 660, 580 }, false, 144.f },
        { L"buttons-moved", Buttons, { 660, 580 }, false, 120.f, D2D1::Matrix3x2F::Translation(0.4f, 0.7f) },
        { L"buttons-scaled", Buttons, { 660, 580 }, true, 96.f, D2D1::Matrix3x2F::Scale(0.8f, 0.8f) },
        { L"pieces-light", Pieces, { 660, 860 } },
        { L"pieces-dark", Pieces, { 660, 860 }, true },
        { L"pieces-150", Pieces, { 660, 860 }, true, 144.f },
        { L"pieces-moved", Pieces, { 660, 860 }, false, 120.f, D2D1::Matrix3x2F::Translation(0.4f, 0.7f) },
        { L"pieces-scaled", Pieces, { 660, 860 }, false, 96.f, D2D1::Matrix3x2F::Scale(0.8f, 0.8f) },
    };

    HRESULT Draw(const Sheet& sheet, Picture& out)
    {
        Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
        RETURN_IF_FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()));
        const SIZE size{ static_cast<LONG>(static_cast<float>(sheet.size.cx) * sheet.dpi / 96.f), static_cast<LONG>(static_cast<float>(sheet.size.cy) * sheet.dpi / 96.f) };
        return DrawPicture(d2d.Get(), size, out, [&](ID2D1RenderTarget* target) {
            target->SetDpi(sheet.dpi, sheet.dpi);
            Kit kit;
            kit.SetPalette(theme::MakeEditorColors(sheet.dark, accent::Preset(accent::Choice::Tide)));
            target->Clear(kit.Theme().window);
            target->SetTransform(sheet.under);
            kit.SetTarget(target);
            sheet.draw(kit);
        });
    }
}

TEST(KitDrawing, EveryControlLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    for (const auto& sheet : kSheets)
        CheckPicture(L"controls", sheet.name, [&](Picture& out) { return Draw(sheet, out); });
}
