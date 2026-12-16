// A multi-page TIFF in Images to PDF keeps every page (src/pdf/PdfEngine.cpp). Windows only, as the
// PDF module is for now; the rest of Frames' tests run everywhere (tests/FramesTests.cpp).
#include "PipelineRunner.h"
#include "TestUtil.h"
#include "Utf.h"
#include "formats/Frames.h"

using namespace sd;
using namespace sd::test;

namespace
{
    formats::Image Solid(uint32_t w, uint32_t h, uint8_t b, uint8_t g, uint8_t r)
    {
        formats::Image image;
        image.width = w;
        image.height = h;
        image.bgra.resize(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < image.bgra.size(); i += 4)
        {
            image.bgra[i] = b;
            image.bgra[i + 1] = g;
            image.bgra[i + 2] = r;
            image.bgra[i + 3] = 255;
        }
        return image;
    }

    size_t Count(const std::string& text, const std::string& what)
    {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
            ++n;
        return n;
    }
}

TEST(Frames, TiffPagesToPdfKeepEveryPage)
{
    TempDir dir;
    Recipes recipes{ dir };
    PipelineRunner runner{ std::make_shared<const ImageCodecs>(), nullptr };
    const auto tiff = dir / L"scan.tiff";
    ASSERT_TRUE(SUCCEEDED(WriteTiffPages(tiff, { Solid(30, 20, 0, 0, 255), Solid(20, 30, 0, 255, 0), Solid(10, 10, 255, 0, 0) })));
    const auto still = dir / L"cover.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(still, 40, 40)));
    const auto pdf = runner.RunBatch(recipes.Get("images-to-pdf"), 0, { still, tiff }, {});
    ASSERT_TRUE(pdf.ok) << Narrow(pdf.error);
    const auto bytes = ReadAll(pdf.output);
    EXPECT_EQ(Count(bytes, "/Type /Page /Parent"), 4u);   // the PNG and all three TIFF pages
    EXPECT_NE(pdf.message.find(L"4 pages"), std::wstring::npos) << Narrow(pdf.message);
}
