// RTF documents, which Windows reads with RichEdit (docs/Rtf.cpp); Linux has no RTF reader yet.
#include "../../DocsTestUtil.h"
#include "TestUtil.h"
#include "Utf.h"
#include "docs/Rtf.h"

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::docs;
using namespace sd::test;

TEST(Docs, RtfPrepareSwapsPicturesAndLinks)
{
    TempDir dir;
    const auto png = PngBytes(dir, 4, 3);
    std::string hex;
    for (const unsigned char c : png)
        hex += std::format("{:02x}", c);
    const std::string rtf = "{\\rtf1 Hello {\\field{\\*\\fldinst{HYPERLINK \"https://x.example/\"}}{\\fldrslt{there}}} "
                            "{\\pict\\pngblip\\picwgoal1500\\pichgoal750 " + hex + "} {\\*\\shppict{\\pict\\pngblip " + hex + "}}{\\nonshppict{\\pict\\wmetafile8 00}}}";
    auto prepared = RtfPrepare(rtf, {});
    ASSERT_EQ(prepared.links.size(), 1u);
    EXPECT_EQ(prepared.links[0], "https://x.example/");
    ASSERT_EQ(prepared.images.size(), 2u);   // the \nonshppict fallback is dropped
    EXPECT_EQ(prepared.images[0], png);
    EXPECT_EQ(prepared.imageWidths[0], 100);   // 1500 twips = 100 px at 96 dpi
    EXPECT_EQ(prepared.imageHeights[0], 50);
    EXPECT_NE(prepared.rtf.find("@@SDLNK0@@"), std::string::npos);
    EXPECT_NE(prepared.rtf.find("@@SDIMG0@@"), std::string::npos);
    EXPECT_EQ(prepared.rtf.find("pngblip"), std::string::npos);
}

TEST(Docs, RtfHeuristics)
{
    const auto run = [](const wchar_t* text, float size, bool bold = false, bool mono = false) {
        RtfRun r;
        r.text = text;
        r.sizePt = size;
        r.bold = bold;
        r.mono = mono;
        return r;
    };
    std::vector<RtfParagraph> ps(9);
    ps[0].runs = { run(L"Big title", 20, true) };
    ps[1].runs = { run(L"Some body text that is long enough to set the body size. ", 12), run(L"@@SDLNK0@@here@@SDEND@@", 12) };
    ps[2].runs = { run(L"Section", 16, true) };
    ps[3].runs = { run(L"item one", 12) };
    ps[3].numbering = 1;
    ps[3].indentTwips = 720;
    ps[4].runs = { run(L"deeper", 12) };
    ps[4].numbering = 1;
    ps[4].indentTwips = 1080;
    ps[5].runs = { run(L"first", 12) };
    ps[5].numbering = 2;
    ps[5].numberStart = 1;
    ps[5].indentTwips = 720;
    ps[6].runs = { run(L"second", 12) };
    ps[6].numbering = 2;
    ps[6].indentTwips = 720;
    ps[7].runs = { run(L"int x;", 10, false, true) };
    ps[8].runs = { run(L"return x;", 10, false, true) };
    RtfPrepared prepared;
    prepared.links = { "https://x.example/" };
    Document doc;
    RtfBuildDocument(ps, prepared, doc);
    EXPECT_EQ(Describe(doc),
              "H1 Big title\n"
              "P Some body text that is long enough to set the body size. [here](https://x.example/)\n"
              "H2 Section\n"
              "L0* item one\nL1* deeper\n"
              "L0#1 first\nL0#2 second\n"
              "C int x;\nreturn x;\n");
}

TEST(Docs, RtfThroughRichEdit)
{
    const std::string rtf =
        "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0 Calibri;}{\\f1 Consolas;}}\\fs24 "
        // As WordPad writes it: switches on and off rather than groups.
        "\\b\\fs40 Heading\\b0\\fs24\\par "
        "Plain \\b bold\\b0  \\i italic\\i0  \\strike gone\\strike0  caf\\'e9 text, long enough to be the body.\\par "
        "{\\f1 mono line\\par}"
        "}";
    Document doc;
    std::wstring error;
    ASSERT_TRUE(ReadRtf(rtf, {}, doc, error)) << Narrow(error);
    EXPECT_EQ(Describe(doc), "H1 Heading\nP Plain **bold** _italic_ ~~gone~~ café text, long enough to be the body.\nC mono line\n");
}
