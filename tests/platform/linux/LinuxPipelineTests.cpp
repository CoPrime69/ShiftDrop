// The Linux image pipeline (src/platform/linux/ImagePipeline.cpp) running the built-in recipes, the
// way PipelineRunner runs an image recipe: a staging file next to the source, RunImageRecipeToFile,
// then the commit under the final name. Windows runs the same recipes through WIC in PipelineTests.
#include "ImageRecipe.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "StagedOutput.h"
#include "TestUtil.h"
#include "platform/linux/ImageCodecs.h"

#include <stop_token>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::unique_ptr<HistoryStore> history = OpenStore(dir);

        // As PipelineRunner::Run does for an image recipe.
        ItemResult Run(std::string_view recipeId, const std::wstring& source, std::stop_token stop = {})
        {
            const auto& recipe = recipes.Get(recipeId);
            const auto runId = history->BeginRun(recipe, 1);
            ItemResult result;
            {
                StagedOutput out(history.get(), runId, source);
                if (!out.Ready())
                    return out.Fail(out.Error());
                const auto* format = recipe.OutputFormatFor(LowerExtension(source));
                std::wstring error;
                const HRESULT hr = RunImageRecipeToFile(recipe, source, out, stop, error, format);
                result = FAILED(hr) ? out.Fail(hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"cancelled" : error) : out.Commit(recipe.suffix, format->extension);
            }
            history->FinishRun(runId);
            return result;
        }

        std::wstring Jpeg(const std::wstring& name, uint32_t w, uint32_t h, int orientation = 1)
        {
            formats::Image image;
            image.width = w;
            image.height = h;
            image.bgra.assign(static_cast<size_t>(w) * h * 4, 255);
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint8_t* p = image.Row(y) + x * 4;
                    p[0] = static_cast<uint8_t>(x * 255 / w);
                    p[1] = static_cast<uint8_t>(y * 255 / h);
                    p[2] = x < w / 4 && y < h / 4 ? 255 : 0;   // a red block in the top-left corner
                }
            std::vector<uint8_t> bytes;
            std::wstring error;
            EXPECT_EQ(formats::EncodeJpeg(image, 90, 0, 0, bytes, error), S_OK);
            if (orientation != 1)
            {
                const std::vector<uint8_t> app1 = { 0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0,
                                                    1, 0, 0, 0, static_cast<uint8_t>(orientation), 0, 0, 0, 0, 0, 0, 0 };
                bytes.insert(bytes.begin() + 2, app1.begin(), app1.end());
            }
            const auto path = dir / name;
            EXPECT_TRUE(WriteFileBytes(path, std::span<const uint8_t>(bytes), WriteMode::New));
            return path;
        }
    };

    formats::Image Pixels(const std::wstring& path)
    {
        formats::Image image;
        EXPECT_TRUE(ReadPixels(path, image)) << Narrow(path);
        return image;
    }
}

TEST(LinuxPipeline, ConvertsToEveryFormatItCanWrite)
{
    Fixture f;
    const auto source = f.dir / L"art.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 120, 80)));   // the left half is transparent
    struct Case
    {
        const char* recipe;
        const wchar_t* name;
        bool keepsAlpha;
    };
    for (const Case c : { Case{ "to-jpg", L"art (converted).jpg", false }, Case{ "to-webp", L"art (converted).webp", true },
                          Case{ "to-avif", L"art (converted).avif", true }, Case{ "to-tiff", L"art (converted).tiff", true },
                          Case{ "to-bmp", L"art (converted).bmp", false } })
    {
        const auto r = f.Run(c.recipe, source);
        ASSERT_TRUE(r.ok) << c.recipe << ": " << Narrow(r.error);
        EXPECT_EQ(FileName(r.output), c.name);
        const auto image = Pixels(r.output);
        ASSERT_EQ(image.width, 120u) << c.recipe;
        ASSERT_EQ(image.height, 80u) << c.recipe;
        const uint8_t* left = image.Row(40) + 10 * 4;
        if (c.keepsAlpha)
            EXPECT_EQ(left[3], 0) << c.recipe;
        else   // flattened on white, as WIC's path does for a format without alpha
            EXPECT_TRUE(left[0] >= 245 && left[1] >= 245 && left[2] >= 245 && left[3] == 255) << c.recipe;
    }
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

TEST(LinuxPipeline, EditsKeepTheFormatAndTurnTheRightWay)
{
    Fixture f;
    const auto source = f.dir / L"art.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 120, 80)));
    const auto original = Pixels(source);

    const auto right = f.Run("rotate-right", source);
    ASSERT_TRUE(right.ok) << Narrow(right.error);
    EXPECT_EQ(FileName(right.output), L"art (edited).png");
    const auto turned = Pixels(right.output);
    ASSERT_EQ(turned.width, 80u);
    ASSERT_EQ(turned.height, 120u);
    // A quarter turn clockwise: the top-right corner goes to the bottom right.
    EXPECT_EQ(std::vector<uint8_t>(turned.Row(119) + 79 * 4, turned.Row(119) + 80 * 4),
              std::vector<uint8_t>(original.Row(0) + 119 * 4, original.Row(0) + 120 * 4));

    const auto flipped = Pixels(f.Run("flip", source).output);
    EXPECT_EQ(std::vector<uint8_t>(flipped.Row(5), flipped.Row(5) + 4), std::vector<uint8_t>(original.Row(5) + 119 * 4, original.Row(5) + 120 * 4));

    const auto half = Pixels(f.Run("half-size", source).output);
    EXPECT_EQ(half.width, 60u);
    EXPECT_EQ(half.height, 40u);

    const auto big = f.dir / L"big.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(big, 3000, 1500)));
    const auto fitted = Pixels(f.Run("max-1080", big).output);
    EXPECT_EQ(fitted.width, 1080u);
    EXPECT_EQ(fitted.height, 540u);
    // A picture already small enough is never enlarged.
    const auto same = Pixels(f.Run("max-1920", source).output);
    EXPECT_EQ(same.width, 120u);
}

TEST(LinuxPipeline, CameraJpegsComeOutUpright)
{
    Fixture f;
    // Stored 64 x 48, but the camera was turned: orientation 6 says turn it clockwise to show it.
    const auto source = f.Jpeg(L"camera.jpg", 64, 48, 6);
    const auto r = f.Run("to-png", source);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    const auto image = Pixels(r.output);
    ASSERT_EQ(image.width, 48u);
    ASSERT_EQ(image.height, 64u);
    // The red block stored top-left is now top-right.
    EXPECT_GE(image.Row(2)[45 * 4 + 2], 200);
    EXPECT_LE(image.Row(2)[2 * 4 + 2], 50);
}

TEST(LinuxPipeline, AShrunkJpegHasExactlyTheSizeWindowsGives)
{
    // The JPEG is decoded at 1/2 (2000 x 1500 still covers 1080 x 810), then resized to the size the
    // steps give from the full picture, so the result doesn't depend on the shortcut.
    Fixture f;
    const auto source = f.Jpeg(L"photo.jpg", 4000, 3000);
    const auto fitted = Pixels(f.Run("max-1080", source).output);
    EXPECT_EQ(fitted.width, 1080u);
    EXPECT_EQ(fitted.height, 810u);
    const auto turned = f.Jpeg(L"turned.jpg", 4000, 3000, 8);
    const auto web = f.Run("web-ready", turned);
    ASSERT_TRUE(web.ok) << Narrow(web.error);
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(web.output, w, h));
    EXPECT_EQ(w, 1536u);
    EXPECT_EQ(h, 2048u);
}

TEST(LinuxPipeline, CompressFitsTheTarget)
{
    Fixture f;
    const auto source = f.dir / L"noise.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 1600, 1600, true)));
    ASSERT_GT(FileSize(source), 1024u * 1024);
    const auto r = f.Run("image-under-1mb", source);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    EXPECT_LE(FileSize(r.output), 1024u * 1024);
    EXPECT_EQ(FileName(r.output), L"noise (compressed).jpg");

    // Already under the target: refused with the reason, and nothing left behind.
    const auto small = f.Jpeg(L"small.jpg", 64, 48);
    const auto refused = f.Run("image-under-1mb", small);
    EXPECT_FALSE(refused.ok);
    EXPECT_EQ(refused.error, L"already under 1 MB");
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

TEST(LinuxPipeline, FailuresSayWhyAndLeaveNothing)
{
    Fixture f;
    const auto source = f.dir / L"art.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 40, 30)));
    // HEIC can't be written on Linux (no HEVC encoder that isn't GPL).
    const auto heic = f.Run("to-heic", source);
    EXPECT_FALSE(heic.ok);
    EXPECT_EQ(heic.error, L"HEIC can't be written on Linux");

    const auto broken = f.dir / L"broken.png";
    ASSERT_TRUE(WriteFileBytes(broken, std::string_view("\x89PNG\r\n\x1a\n then nothing"), WriteMode::New));
    const auto bad = f.Run("to-jpg", broken);
    EXPECT_FALSE(bad.ok);
    EXPECT_TRUE(bad.error.starts_with(L"decode: ")) << Narrow(bad.error);

    std::stop_source stop;
    stop.request_stop();
    const auto cancelled = f.Run("to-jpg", source, stop.get_token());
    EXPECT_FALSE(cancelled.ok);
    EXPECT_EQ(cancelled.error, L"cancelled");

    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
    EXPECT_FALSE(PathExists(f.dir / L"art (converted).heic"));
    EXPECT_FALSE(PathExists(f.dir / L"art (converted).jpg"));
}

TEST(LinuxPipeline, CodecsSayWhatTheyHandle)
{
    const ImageCodecs codecs;
    for (const auto* ext : { L".jpg", L".jpeg", L".png", L".webp", L".avif", L".svg", L".svgz", L".tif", L".tiff", L".gif", L".bmp" })
        EXPECT_TRUE(codecs.CanDecode(ext)) << Narrow(ext);
    EXPECT_FALSE(codecs.CanDecode(L".heic"));
    EXPECT_TRUE(codecs.IsImage(L".heic"));   // an image type the recipes are for, shown dimmed
    EXPECT_FALSE(codecs.MissingCodecLabel(L".heic").empty());
    EXPECT_FALSE(codecs.IsImage(L".txt"));
    std::wstring why;
    EXPECT_FALSE(codecs.CanEncode(*FindImageFormat("heic"), &why));
    EXPECT_FALSE(why.empty());
    EXPECT_TRUE(codecs.CanEncode(*FindImageFormat("avif")));
}
