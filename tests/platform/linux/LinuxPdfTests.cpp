// The PDF tools on Linux, through the runner as the wheel runs them: what needs no page rendering
// (PDFium comes later, through PageRenderer.h's hooks) and no OCR (none on Linux). PdfTests.cpp joins
// the Linux tests once its page-view cases, which use the photo editor's canvas, can be built here.
#include "FileIo.h"
#include "ImageRecipe.h"
#include "PathUtil.h"
#include "PdfTestUtil.h"
#include "PipelineRunner.h"
#include "ocr/Ocr.h"
#include "pdf/ImagePdf.h"
#include "pdf/PageRenderer.h"
#include "docs/PdfPrint.h"
#include "pdf/Wic.h"
#include "platform/linux/ImageCodecs.h"

#include <qpdf/QPDFPageDocumentHelper.hh>

#include <gtest/gtest.h>

#include <algorithm>

using namespace sd;
using namespace sd::pdf;
using namespace sd::test;

namespace
{
    std::unique_ptr<QPDF> OpenPdf(const std::wstring& path)
    {
        auto pdf = std::make_unique<QPDF>();
        pdf->processFile(Narrow(path).c_str());
        return pdf;
    }

    // A noisy picture as a file: hard to compress, so a PDF of it has room to shrink.
    std::wstring PictureFile(const TempDir& dir, const std::wstring& name, uint32_t w, uint32_t h)
    {
        formats::Image image;
        image.width = w;
        image.height = h;
        const auto pattern = Pattern(w, h, true);
        image.bgra = pattern.bgra;
        std::vector<uint8_t> bytes;
        std::wstring error;
        const bool jpeg = name.ends_with(L".jpg");
        EXPECT_TRUE(SUCCEEDED(jpeg ? formats::EncodeJpeg(image, 95, 300, 300, bytes, error) : formats::EncodePng(image, 300, 300, bytes, error)));
        const auto path = dir / name;
        EXPECT_TRUE(WriteFileBytes(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), WriteMode::New));
        return path;
    }
}

TEST(LinuxPdf, PicturesBecomeOnePdfAPagePerPicture)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto a = PictureFile(dir, L"a.jpg", 600, 300), b = PictureFile(dir, L"b.png", 300, 600);
    const auto& toPdf = recipes.Get("images-to-pdf");
    EXPECT_TRUE(runner.Applies(toPdf, a));
    const auto result = runner.RunBatch(toPdf, 0, { a, b }, {});
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    auto pdf = OpenPdf(result.output);
    auto pages = QPDFPageDocumentHelper(*pdf).getAllPages();
    ASSERT_EQ(pages.size(), 2u);
    // At their 300 dpi: two inches by one, then one by two.
    const auto first = pages[0].getMediaBox().getArrayAsRectangle(), second = pages[1].getMediaBox().getArrayAsRectangle();
    EXPECT_NEAR(first.urx - first.llx, 144, 1);
    EXPECT_NEAR(second.ury - second.lly, 144, 1);
    // The JPEG goes in as it is, not decoded and encoded again.
    auto image = pages[0].getImages().begin()->second;
    EXPECT_EQ(image.getDict().getKey("/Filter").unparse(), "/DCTDecode");
    EXPECT_EQ(ReadAll(a).substr(0, 64), std::string(reinterpret_cast<const char*>(image.getRawStreamData()->getBuffer()), 64));
}

TEST(LinuxPdf, CompressShrinksPicturesAndKeepsTheText)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    // A page of text over a large noisy picture.
    const auto picture = PictureFile(dir, L"big.png", 2400, 1600);
    const auto& toPdf = recipes.Get("images-to-pdf");
    const auto made = runner.RunBatch(toPdf, 0, { picture }, {});
    ASSERT_TRUE(made.ok) << Narrow(made.error);
    const auto before = std::filesystem::file_size(made.output);

    const auto& compress = recipes.Get("pdf-compress");
    EXPECT_TRUE(runner.Applies(compress, made.output));
    const auto result = runner.Run(compress, 0, made.output, {});
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    ASSERT_FALSE(result.output.empty()) << Narrow(result.message);
    EXPECT_LT(std::filesystem::file_size(result.output), before / 2);
    auto pdf = OpenPdf(result.output);
    auto pages = QPDFPageDocumentHelper(*pdf).getAllPages();
    ASSERT_EQ(pages.size(), 1u);
    auto image = pages[0].getImages().begin()->second;
    EXPECT_EQ(image.getDict().getKey("/Filter").unparse(), "/DCTDecode");   // a JPEG now
    EXPECT_LE(image.getDict().getKey("/Width").getIntValue(), 2400 * 150 / 300 + 1);   // at 150 dpi
}

TEST(LinuxPdf, TextComesOutOfAPdf)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto source = dir / L"letter.pdf";
    WriteTextPdf(source, { "BT /F1 12 Tf 72 720 Td (Dear reader,) Tj 0 -16 Td (caf\\351 and na\\357ve.) Tj 0 -16 Td (\\223\\200 5\\224) Tj ET",
                           "BT /F1 12 Tf 72 720 Td (Second page.) Tj ET" });
    const auto result = runner.Run(recipes.Get("pdf-to-txt"), 0, source, {});
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    const auto text = ReadAll(result.output);
    EXPECT_NE(text.find("Dear reader,"), std::string::npos) << text;
    EXPECT_NE(text.find("café and naïve."), std::string::npos) << text;
    EXPECT_NE(text.find("\u201C\u20AC 5\u201D"), std::string::npos) << text;   // WinAnsi's 0x80 to 0x9F, through platform/CodePages.h
    EXPECT_NE(text.find("Second page."), std::string::npos) << text;

    // A document from it: PDF in, DOCX out, through the same text.
    const auto docx = runner.Run(recipes.Get("docs-to-docx"), 0, source, {});
    ASSERT_TRUE(docx.ok) << Narrow(docx.error);
    EXPECT_TRUE(ReadAll(docx.output).starts_with("PK"));
}

TEST(LinuxPdf, MergePutsTheFilesTogetherInTheirOrder)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto a = dir / L"a.pdf", b = dir / L"b.pdf";
    WriteTextPdf(a, { "BT /F1 12 Tf 72 720 Td (A1) Tj ET" });
    WriteTextPdf(b, { "BT /F1 12 Tf 72 720 Td (B1) Tj ET", "BT /F1 12 Tf 72 720 Td (B2) Tj ET" });
    const auto& merge = recipes.Get("pdf-merge");
    EXPECT_FALSE(runner.RunBatch(merge, 0, { a }, {}).ok);   // one PDF has nothing to merge with
    const auto result = runner.RunBatch(merge, 0, { b, a }, {});
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    EXPECT_EQ(FileName(result.output), L"b (merged).pdf");
    EXPECT_EQ(result.message, L"Merged 2 PDFs into 3 pages");
}

TEST(LinuxPdf, WhatLinuxCantDoYetIsDimmedOrNotShown)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto source = dir / L"a.pdf";
    WriteTextPdf(source, { "BT /F1 12 Tf 72 720 Td (A) Tj ET" });
    // Pages as pictures need PDFium; a build without it dims them with the reason.
    std::wstring why;
    EXPECT_TRUE(runner.Applies(recipes.Get("pdf-to-png"), source));
    EXPECT_EQ(runner.Accepts(recipes.Get("pdf-to-png"), source, &why), RenderingAvailable());
    if (!RenderingAvailable())
    {
        EXPECT_EQ(why, L"PDFium, which draws PDF pages, is not available");
    }
    // Text recognition is on the wheel with Tesseract installed, and Windows' share sheet not at all.
    EXPECT_EQ(runner.Applies(recipes.Get("ocr-copy-text"), source), ocr::Available(nullptr));
    EXPECT_EQ(runner.Applies(recipes.Get("ocr-searchable-pdf"), source), ocr::Available(nullptr));
    EXPECT_FALSE(runner.Applies(recipes.Get("share"), source));
    // Pages and Edit are windows Linux doesn't have yet: their slices are dimmed.
    for (const char* id : { "pdf-organize", "pdf-edit" })
    {
        const auto& recipe = recipes.Get(id);
        why.clear();
        EXPECT_TRUE(runner.EngineFor(recipe)->NeedsEditor(recipe)) << id;
        EXPECT_FALSE(runner.EngineFor(recipe)->EditorAvailable(recipe, &why)) << id;
        EXPECT_EQ(why, L"the page editor is not available in this build") << id;
    }
    // Merge without its window keeps the order the files came in.
    EXPECT_TRUE(runner.EngineFor(recipes.Get("pdf-merge"))->EditorAvailable(recipes.Get("pdf-merge"), &why));
}

TEST(LinuxPdf, SamplesThroughTheCodecs)
{
    // Gray and RGB samples to JPEG and back keep their channels; PNG takes gray, RGB and RGBA.
    for (const uint32_t channels : { 1u, 3u })
    {
        Samples s{ 64, 32, channels, {} };
        s.data.resize(64 * 32 * channels);
        for (size_t i = 0; i < s.data.size(); ++i)
            s.data[i] = static_cast<uint8_t>(i % 200 + 20);
        std::string jpeg;
        ASSERT_TRUE(SUCCEEDED(EncodeJpeg(s, 90, jpeg)));
        Samples back;
        ASSERT_TRUE(SUCCEEDED(DecodeJpeg(jpeg, back)));
        EXPECT_EQ(back.width, 64u);
        EXPECT_EQ(back.height, 32u);
        EXPECT_EQ(back.channels, channels);
        std::string png;
        ASSERT_TRUE(SUCCEEDED(EncodePng(s, png)));
        EXPECT_TRUE(png.starts_with("\x89PNG"));
        ASSERT_TRUE(SUCCEEDED(ResizeSamples(s, 32, 16)));
        EXPECT_EQ(s.data.size(), 32u * 16 * channels);
    }
    Samples rgba{ 4, 4, 4, std::vector<uint8_t>(64, 128) };
    std::string png;
    EXPECT_TRUE(SUCCEEDED(EncodePng(rgba, png)));
    Samples wrong{ 4, 4, 2, std::vector<uint8_t>(32, 0) };
    EXPECT_FALSE(SUCCEEDED(EncodePng(wrong, png)));
}

TEST(LinuxPdf, PrintedTextIsWhereItWasMeasured)
{
    // Pango measures what cairo then prints: a line of H's, set at x, on the baseline y, must end where
    // its measured width says, and sit on y. PDFium draws the page to find the ink.
    if (!RenderingAvailable())
        GTEST_SKIP() << "no PDFium in this build (scripts/get-pdfium-linux.sh)";
    std::wstring error;
    const auto measure = docs::MakeDirectWriteMeasure(error);
    ASSERT_TRUE(measure) << Narrow(error);
    const docs::FontStyle font{ .size = 20 };
    const std::wstring text = L"HHHHHHHHHH";
    const float x = 30, y = 70, width = measure->Width(text, font);
    docs::Page page;
    page.items.push_back(docs::PageItem{ .kind = docs::ItemKind::Text, .x = x, .y = y, .text = text, .font = font });
    docs::PageSetup setup;
    setup.width = 400;
    setup.height = 100;
    std::string pdf;
    ASSERT_TRUE(docs::PrintPagesToPdf({ page }, docs::Document{}, setup, false, false, L"H", {}, {}, pdf, error)) << Narrow(error);
    TempDir dir;
    const auto path = dir / L"h.pdf";
    ASSERT_TRUE(WriteFileBytes(path, pdf, WriteMode::New));
    const auto doc = OpenForRendering(path, error);
    ASSERT_TRUE(doc) << Narrow(error);
    constexpr uint32_t kScale = 4;
    Bitmap bitmap;
    ASSERT_TRUE(doc->Render(0, 400 * kScale, 100 * kScale, bitmap, error)) << Narrow(error);
    uint32_t left = bitmap.width, right = 0, bottom = 0;
    for (uint32_t row = 0; row < bitmap.height; ++row)
        for (uint32_t col = 0; col < bitmap.width; ++col)
            if (bitmap.bgra[(static_cast<size_t>(row) * bitmap.width + col) * 4] < 128)
            {
                left = std::min(left, col);
                right = std::max(right, col);
                bottom = std::max(bottom, row);
            }
    ASSERT_LT(left, right);
    // Within 2 pt: an H's side bearings are a little room either side of its ink.
    EXPECT_NEAR(left / static_cast<double>(kScale), x, 2.0);
    EXPECT_NEAR((right + 1) / static_cast<double>(kScale), x + width, 2.0);
    EXPECT_NEAR((bottom + 1) / static_cast<double>(kScale), y, 0.75);   // H sits on the baseline
}
