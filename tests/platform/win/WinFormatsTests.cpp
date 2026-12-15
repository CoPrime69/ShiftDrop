// The format tests that need Windows: the HEIC codec (Windows' HEIF and HEVC extensions), the
// preview card's format hooks (ImageHooks.h), the image editors (canvas/Raster.h) and PDF. The others
// are in tests/FormatsTests.cpp, on every platform.
#include "ImageHooks.h"
#include "PathUtil.h"
#include "PipelineRunner.h"
#include "TestUtil.h"
#include "Utf.h"
#include "canvas/Raster.h"
#include "formats/Heic.h"

#include <chrono>
#include <filesystem>
#include <thread>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::shared_ptr<const ImageCodecs> codecs = std::make_shared<const ImageCodecs>();
        PipelineRunner runner{ codecs, nullptr };

        ItemResult Run(std::string_view id, const std::wstring& source) { return runner.Run(recipes.Get(id), 0, source, {}); }
    };
}

// ---- SVG and AVIF ---------------------------------------------------------------------------------

TEST(Formats, PreviewCardReadsSvgAndAvifSizesWithoutDrawing)
{
    // The same sizes the conversions make (FormatsTests.cpp): an SVG without a size is 2048 px on
    // the long side.
    Fixture f;
    const auto svg = f.dir / L"icon.svg";
    WriteText(svg, R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 12"><circle cx="6" cy="6" r="6" fill="blue"/></svg>)");
    uint32_t pw = 0, ph = 0;
    ASSERT_NE(DecodeHookFor(L".svg"), nullptr);
    ASSERT_TRUE(DecodeHookFor(L".svg")->ReadSize(svg, pw, ph));
    EXPECT_EQ(pw, 2048u);
    EXPECT_EQ(ph, 1024u);

    const auto png = f.dir / L"photo.png";
    ASSERT_HRESULT_SUCCEEDED(WritePng(png, 320, 240));
    const auto avif = f.Run("to-avif", png);
    ASSERT_TRUE(avif.ok) << Narrow(avif.error);
    ASSERT_TRUE(DecodeHookFor(L".avif")->ReadSize(avif.output, pw, ph));
    EXPECT_EQ(pw, 320u);
    EXPECT_EQ(ph, 240u);
}

TEST(Formats, SvgConvertsToPdf)
{
    Fixture f;
    const auto svg = f.dir / L"badge.svg";
    WriteText(svg, R"(<svg xmlns="http://www.w3.org/2000/svg" width="64" height="48" viewBox="0 0 64 48">)"
                   R"(<rect width="64" height="48" rx="8" fill="#2266cc"/><path d="M8 24 L32 8 L56 24 Z" fill="#ffcc00"/></svg>)");
    const auto& toPdf = f.recipes.Get("images-to-pdf");
    ASSERT_TRUE(f.runner.Applies(toPdf, svg));
    const auto pdf = f.runner.RunBatch(toPdf, 0, { svg }, {});
    ASSERT_TRUE(pdf.ok) << Narrow(pdf.error);
    EXPECT_EQ(ReadAll(pdf.output).rfind("%PDF-", 0), 0u);
}

// ---- HEIC -----------------------------------------------------------------------------------------

TEST(Formats, MissingHeicCodecDimsTheSliceAndSaysWhy)
{
    Fixture f;
    const auto png = f.dir / L"photo.png";
    ASSERT_HRESULT_SUCCEEDED(WritePng(png, 64, 64));
    const auto& toHeic = f.recipes.Get("to-heic");
    ASSERT_TRUE(f.runner.Applies(toHeic, png));   // shown on the wheel...

    formats::OverrideHeicSupportForTests(formats::HeicSupport::NoHeif);
    std::wstring why;
    EXPECT_FALSE(f.runner.Accepts(toHeic, png, &why));   // ...but dimmed, with what to install
    EXPECT_NE(why.find(L"HEIF Image Extensions"), std::wstring::npos) << Narrow(why);
    EXPECT_NE(why.find(L"HEVC Video Extensions"), std::wstring::npos) << Narrow(why);
    const auto result = f.Run("to-heic", png);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find(L"HEIF Image Extensions"), std::wstring::npos);
    EXPECT_EQ(CountFiles(f.dir, L".heic"), 0u);

    formats::OverrideHeicSupportForTests(formats::HeicSupport::NoHevc);   // HEIF there, HEVC encoder missing
    why.clear();
    EXPECT_FALSE(f.runner.Accepts(toHeic, png, &why));
    EXPECT_NE(why.find(L"HEVC Video Extensions"), std::wstring::npos) << Narrow(why);

    formats::OverrideHeicSupportForTests(formats::HeicSupport::Ready);
    EXPECT_TRUE(f.runner.Accepts(toHeic, png, &why));
    formats::OverrideHeicSupportForTests(std::nullopt);
}

TEST(Formats, HeicSourceWithoutCodecIsExplained)
{
    Fixture f;
    const auto heic = f.dir / L"IMG_0001.heic";
    WriteText(heic, "not really a heic");
    const auto& toJpg = f.recipes.Get("to-jpg");
    EXPECT_TRUE(f.runner.Applies(toJpg, heic));   // an image, whatever this PC can open
    if (f.codecs->CanDecode(L".heic"))
    {
        // Windows' HEIF codec is installed here: a broken file still names the extensions to check.
        const auto result = f.Run("to-jpg", heic);
        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find(L"HEVC Video Extensions"), std::wstring::npos) << Narrow(result.error);
        return;
    }
    std::wstring why;
    EXPECT_FALSE(f.runner.Accepts(toJpg, heic, &why));
    EXPECT_NE(why.find(L"HEIF Image Extensions"), std::wstring::npos) << Narrow(why);
    EXPECT_EQ(f.codecs->MissingCodecLabel(L".heic"), L"Needs HEIF Image Extensions");
    EXPECT_TRUE(f.codecs->MissingCodecLabel(L".png").empty());
    EXPECT_FALSE(f.runner.Applies(toJpg, f.dir / L"notes.txt"));
}

TEST(Formats, KeptHeicFollowsTheEncoderCheck)
{
    // Wired to the HEIF encoder's detection: only Ready writes HEIC. Checking (the moment after
    // start) and both missing-codec answers write JPG, as before.
    for (const auto support : { formats::HeicSupport::Checking, formats::HeicSupport::NoHeif, formats::HeicSupport::NoHevc })
    {
        formats::OverrideHeicSupportForTests(support);
        EXPECT_STREQ(KeptFormatOf(L".heic")->id, "jpg");
    }
    formats::OverrideHeicSupportForTests(formats::HeicSupport::Ready);
    EXPECT_STREQ(KeptFormatOf(L".heic")->id, "heic");
    EXPECT_STREQ(KeptFormatOf(L".png")->id, "png");
    formats::OverrideHeicSupportForTests(std::nullopt);
}

TEST(Formats, HeicThroughToolsStaysHeicWithTheEncoder)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto heic = dir / L"IMG_0001.heic";
    // Resize, Rotate, Flip, Scale ("same") and the editors (Crop, Redact, Edit Photos, metadata).
    formats::OverrideHeicSupportForTests(formats::HeicSupport::Ready);
    for (const char* id : { "rotate-right", "rotate-left", "flip", "max-1920", "max-1080", "half-size" })
    {
        const auto& r = recipes.Get(id);
        EXPECT_STREQ(r.OutputFormatFor(L".heic")->id, "heic") << id;
        EXPECT_EQ(r.OutputExtensionFor(L".heic"), L".heic") << id;
        EXPECT_FALSE(runner.IsNoOp(r, heic)) << id;   // still turned or resized, though the format stays
    }
    EXPECT_STREQ(canvas::EditedFormatFor(L".heic").id, "heic");
    EXPECT_STREQ(canvas::EditedFormatFor(L".hif").id, "heic");
    EXPECT_STREQ(recipes.Get("compress-image").OutputFormatFor(L".heic")->id, "jpg");   // Compress: the upload format, as before

    formats::OverrideHeicSupportForTests(formats::HeicSupport::NoHevc);
    for (const char* id : { "rotate-right", "max-1920" })
    {
        EXPECT_STREQ(recipes.Get(id).OutputFormatFor(L".heic")->id, "jpg") << id;
        EXPECT_EQ(recipes.Get(id).OutputExtensionFor(L".heic"), L".jpg") << id;
    }
    EXPECT_STREQ(canvas::EditedFormatFor(L".heic").id, "jpg");
    formats::OverrideHeicSupportForTests(std::nullopt);
}

TEST(Formats, HeicSameFormatBecomesJpgAndHeifIsAlreadyHeic)
{
    TempDir dir;
    Recipes recipes(dir);
    formats::OverrideHeicSupportForTests(formats::HeicSupport::NoHeif);
    EXPECT_STREQ(recipes.Get("rotate-right").OutputFormatFor(L".heic")->id, "jpg");
    formats::OverrideHeicSupportForTests(std::nullopt);
    EXPECT_STREQ(recipes.Get("rotate-right").OutputFormatFor(L".avif")->id, "avif");
    EXPECT_STREQ(recipes.Get("to-heic").OutputFormatFor(L".png")->id, "heic");
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    EXPECT_TRUE(runner.IsNoOp(recipes.Get("to-heic"), dir / L"x.heif"));
    EXPECT_FALSE(runner.IsNoOp(recipes.Get("to-heic"), dir / L"x.png"));
}

TEST(Formats, HeicRoundTripWhereWindowsHasTheCodec)
{
    auto support = formats::HeicEncoderSupport();
    for (int i = 0; i < 100 && support == formats::HeicSupport::Checking; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        support = formats::HeicEncoderSupport();
    }
    if (support != formats::HeicSupport::Ready)
        GTEST_SKIP() << "Windows' HEIF/HEVC codecs are not installed: " << Narrow(formats::HeicMissingReason(support));
    Fixture f;
    const auto png = f.dir / L"photo.png";
    ASSERT_HRESULT_SUCCEEDED(WritePng(png, 640, 480, true));
    const auto heic = f.Run("to-heic", png);
    ASSERT_TRUE(heic.ok) << Narrow(heic.error);
    const auto back = f.Run("to-png", heic.output);
    ASSERT_TRUE(back.ok) << Narrow(back.error);
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(back.output, w, h));
    EXPECT_EQ(w, 640u);
    EXPECT_EQ(h, 480u);

    // Rotate keeps it HEIC, turned.
    const auto turned = f.Run("rotate-right", heic.output);
    ASSERT_TRUE(turned.ok) << Narrow(turned.error);
    EXPECT_EQ(std::filesystem::path(turned.output).extension(), L".heic");
    ASSERT_TRUE(ImageSize(turned.output, w, h));
    EXPECT_EQ(w, 480u);
    EXPECT_EQ(h, 640u);
    // So does an edited copy (Crop, Redact...), flattened on white like JPEG.
    canvas::Raster raster;
    std::wstring error;
    ASSERT_HRESULT_SUCCEEDED(canvas::LoadRaster(png, raster, error)) << Narrow(error);
    const auto& kept = canvas::EditedFormatFor(L".heic");
    ASSERT_STREQ(kept.id, "heic");
    const auto edited = f.dir / L"edited.heic";
    ASSERT_HRESULT_SUCCEEDED(canvas::SaveRasterToFile(raster, kept, canvas::EditedQuality(kept), edited, error)) << Narrow(error);
    ASSERT_TRUE(ImageSize(edited, w, h));
    EXPECT_EQ(w, 640u);
}

// ---- The image editors (Crop, Redact, Share-safe) take these formats too -------------------------

TEST(Formats, EditorsReadAvifAndSvgAndWriteAvif)
{
    Fixture f;
    const auto svg = f.dir / L"art.svg";
    WriteText(svg, R"(<svg xmlns="http://www.w3.org/2000/svg" width="80" height="60"><rect width="40" height="60" fill="#00ff00"/></svg>)");
    for (const char* id : { "crop", "redact", "share-safe" })
        if (const auto* r = f.recipes.store.Find(id))
            EXPECT_TRUE(f.runner.Applies(*r, svg)) << id;

    canvas::Raster raster;
    std::wstring error;
    ASSERT_HRESULT_SUCCEEDED(canvas::LoadRaster(svg, raster, error)) << Narrow(error);
    EXPECT_EQ(raster.width, 80u);
    EXPECT_EQ(raster.At(10, 10)[1], 255);
    EXPECT_EQ(raster.At(70, 10)[3], 0);

    // An edited AVIF stays AVIF; an edited HEIC becomes JPEG without Windows' HEIF encoder; SVG becomes PNG.
    EXPECT_STREQ(canvas::EditedFormatFor(L".avif").id, "avif");
    formats::OverrideHeicSupportForTests(formats::HeicSupport::NoHeif);
    EXPECT_STREQ(canvas::EditedFormatFor(L".heic").id, "jpg");
    formats::OverrideHeicSupportForTests(std::nullopt);
    EXPECT_STREQ(canvas::EditedFormatFor(L".svg").id, "png");
    const auto avif = f.dir / L"edited.avif";
    ASSERT_HRESULT_SUCCEEDED(canvas::SaveRasterToFile(raster, *FindImageFormat("avif"), canvas::EditedQuality(*FindImageFormat("avif")), avif, error))
        << Narrow(error);
    canvas::Raster back;
    ASSERT_HRESULT_SUCCEEDED(canvas::LoadRaster(avif, back, error)) << Narrow(error);
    EXPECT_EQ(back.width, 80u);
    EXPECT_EQ(back.height, 60u);
    EXPECT_LT(back.At(70, 10)[3], 8);   // transparency survives
}
