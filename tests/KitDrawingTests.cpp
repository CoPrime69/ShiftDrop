// The control kit draws on every platform: each control says what it should, and leaves the painter as it
// found it. How they look is recorded on Windows (platform/win/WinKitDrawingTests.cpp).
#include "CountingPainter.h"
#include "KitDrawing.h"

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::test;

TEST(KitDrawing, EveryControlDrawsItsTextAndLeavesThePainterAsItWas)
{
    CountingPainter p;
    const theme::EditorPalette c{};
    const D2D1_RECT_F r{ 10, 10, 210, 42 };
    for (const kit::ControlState s : { kit::ControlState{}, { true, true }, { true, true, true }, { true, false, false, true }, { false } })
    {
        p.texts.clear();
        kit::DrawToolBar(p, c, r);
        kit::DrawToolTab(p, c, r, 0xE7A8, L"Crop", true, s);
        kit::DrawToolBarDivider(p, c, r);
        kit::DrawSidePanel(p, c, r, L"Background");
        kit::DrawSectionLabel(p, c, r, L"Ratio");
        kit::DrawFooterBar(p, c, r, L"Enter applies", 150, -1);
        kit::DrawToolTile(p, c, r, 0xE70F, L"Arrow", true, s);
        kit::DrawButton(p, c, r, L"Apply", 0, true, s);
        kit::DrawIconButton(p, c, r, 0xE7A7, false, s);
        kit::DrawSwitch(p, c, r, true, s);
        kit::DrawSlider(p, c, r, 0.7f, 0.5f, s);
        kit::DrawField(p, c, r, true, false, s);
        kit::DrawSwatch(p, c, r, { 1, 0, 0, 1 }, 0xE73E, { 1, 1, 1, 1 }, true, s);
        kit::DrawCard(p, c, r);
        kit::DrawNavItem(p, c, r, 0xE713, L"General", true, s);
        kit::DrawListItem(p, c, r, true, false, true, false);
        kit::DrawPill(p, r, L"Undone", { 1, 0, 0, 1 });
        kit::DrawToggle(p, c, r, true, s);
        for (const auto part : { kit::Part::Only, kit::Part::First, kit::Part::Middle, kit::Part::Last })
            kit::DrawSegment(p, c, r, L"Percent", true, part, s);
        kit::DrawRadio(p, c, r, L"Keep both", L"adds a number", true, s);
        kit::DrawTab(p, c, r, L"Wheel", true, s);
        kit::DrawChip(p, c, r, L"16:9", true, s);
        kit::DrawDropDown(p, c, r, L"Fit", true, s);
        kit::DrawListRow(p, c, r, L"200%", true, false);
        kit::DrawTextBox(p, c, r, true, false, s.enabled);
        kit::DrawExpander(p, c, r, 0xE8B9, L"Pictures", L"JPEG, PNG", L"12", true, s);
        EXPECT_EQ(p.depth, 0);
        for (const wchar_t* text : { L"Crop", L"Background", L"Ratio", L"Enter applies", L"Arrow", L"Apply", L"General", L"Undone", L"On", L"Percent", L"Keep both",
                                     L"adds a number", L"Wheel", L"16:9", L"Fit", L"200%", L"Pictures", L"JPEG, PNG", L"12" })
            EXPECT_TRUE(p.Wrote(text));
    }
}

TEST(KitDrawing, TheSmallWheelHasATileForEachAndMoreForTheRest)
{
    const theme::Palette colours{};
    CountingPainter few;
    kit::DrawMiniWheel(few, { 100, 100 }, 90, { { L"PNG" }, { L"JPG" }, { L"WebP" } }, 1, colours, L"Convert", L"3");
    EXPECT_EQ(few.shapes, 3);
    EXPECT_TRUE(few.Wrote(L"WebP"));
    EXPECT_TRUE(few.Wrote(L"Convert"));
    EXPECT_FALSE(few.Wrote(L"More"));
    CountingPainter many;
    kit::DrawMiniWheel(many, { 100, 100 }, 90, std::vector<kit::MiniTile>(20, { L"Tile" }), 0, colours, L"Convert", L"");
    EXPECT_EQ(many.shapes, 16);   // two full rings, the last of them More
    EXPECT_TRUE(many.Wrote(L"More"));
}

TEST(KitDrawing, TextHasOneLineAndASide)
{
    const auto right = kit::LineFont(12.f, true, kit::Side::Right);
    EXPECT_TRUE(right.right && right.semibold && right.ellipsis && right.inUnits);
    EXPECT_FALSE(right.left || right.wraps);
    const auto middle = kit::LineFont(12.f, false, kit::Side::Middle);
    EXPECT_FALSE(middle.left || middle.right);
    EXPECT_TRUE(kit::LineFont(12.f).left);
}
