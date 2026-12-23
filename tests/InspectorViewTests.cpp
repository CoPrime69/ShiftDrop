// What the inspector window shows and copies (inspect/InspectorView.h), the same on every system.
#include "TestUtil.h"
#include "inspect/InspectorView.h"

using namespace sd;
using namespace sd::inspect;

TEST(InspectorView, TitleStatusAndOneLineValues)
{
    EXPECT_EQ(WindowTitle({ L"C:/photos/a.jpg" }), L"Inspect: a.jpg");
    EXPECT_EQ(WindowTitle({ L"a.jpg", L"b.mp4", L"c.pdf" }), L"Inspect: 3 files");
    EXPECT_EQ(ListStatus(1, 1, false), L"1 field \u00B7 Ctrl+C copies the value");
    EXPECT_EQ(ListStatus(12, 12, false), L"12 fields \u00B7 Ctrl+C copies the value");
    EXPECT_EQ(ListStatus(3, 12, true), L"3 of 12 fields match \u00B7 Ctrl+C copies the value");
    EXPECT_EQ(OneLine(L"first\r\nsecond"), L"first \u21B5 second");
}

TEST(InspectorView, WhatEachCopyPutsOnTheClipboard)
{
    const Field model{ L"Camera", L"Model", L"EOS R6" }, make{ L"Camera", L"Make", L"Canon" }, lat{ L"GPS", L"Latitude", L"48.85" };
    // One value alone, as it is; several, a line each.
    EXPECT_EQ(CopyText({ &model }, CopyKind::Value, L"\n"), L"EOS R6");
    EXPECT_EQ(CopyText({ &model, &make }, CopyKind::Value, L"\n"), L"EOS R6\nCanon\n");
    EXPECT_EQ(CopyText({ &model }, CopyKind::FieldAndValue, L"\r\n"), L"Model: EOS R6\r\n");
    // All: under each group's name.
    EXPECT_EQ(CopyText({ &model, &make, &lat }, CopyKind::All, L"\n"), L"Camera\nModel: EOS R6\nMake: Canon\n\nGPS\nLatitude: 48.85\n");
    EXPECT_EQ(CopiedText({ &model }), L"Copied Model");
    EXPECT_EQ(CopiedText({ &model, &lat }), L"Copied 2 fields");
}
