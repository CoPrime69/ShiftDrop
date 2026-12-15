// What the Linux image pipeline (src/platform/linux/ImagePipeline.cpp) does that Windows doesn't: no HEIC
// output, its own reasons, and the types its decoders read. Everything both platforms do is in
// tests/PipelineTests.cpp.
#include "PathUtil.h"
#include "PipelineRunner.h"
#include "TestUtil.h"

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
        PipelineRunner runner{ std::make_shared<const ImageCodecs>(), history.get() };

        ItemResult Run(std::string_view recipeId, const std::wstring& source)
        {
            const auto& recipe = recipes.Get(recipeId);
            const auto runId = history->BeginRun(recipe, 1);
            auto result = runner.Run(recipe, runId, source, std::stop_token{});
            history->FinishRun(runId);
            return result;
        }
    };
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
