#include "Hash.h"
#include "PathUtil.h"
#include "PipelineRunner.h"
#include "TestUtil.h"
#include "Utf.h"
#include "Undo.h"

#include <cstdio>
#include <format>
#include <optional>

using namespace sd;
using namespace sd::test;

namespace
{
    struct Fixture
    {
        TempDir dir;
        Recipes recipes{ dir };
        std::unique_ptr<HistoryStore> history;
        std::unique_ptr<PipelineRunner> runner;

        Fixture()
        {
            std::wstring error;
            history = HistoryStore::Open(dir / L"history.db", error);
            runner = std::make_unique<PipelineRunner>(std::make_shared<const ImageCodecs>(), history.get());
        }

        // Runs a recipe on files as the app does, and returns the history run.
        RunRecord Run(std::string_view recipeId, const std::vector<std::wstring>& files, std::vector<ItemResult>* results = nullptr)
        {
            const auto& recipe = recipes.Get(recipeId);
            const auto runId = history->BeginRun(recipe, static_cast<int>(files.size()));
            for (const auto& f : files)
            {
                auto r = runner->Run(recipe, runId, f, std::stop_token{});
                if (results)
                    results->push_back(std::move(r));
            }
            history->FinishRun(runId);
            return history->RecentRuns(1).at(0);
        }
    };
}

TEST(Pipeline, WebReadyIsOneStepWithNoLeftovers)
{
    Fixture f;
    const auto source = f.dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 3000, 1500)));

    std::vector<ItemResult> results;
    const auto run = f.Run("web-ready", { source }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    EXPECT_EQ(FileName(results[0].output), L"photo (converted).webp");
    EXPECT_EQ(run.status, status::Done);
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
    EXPECT_EQ(CountFiles(f.dir, L".webp"), 1u);   // no intermediate resized PNG anywhere

    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 2048u);
    EXPECT_EQ(h, 1024u);

    const auto items = f.history->Items(run.id);
    EXPECT_EQ(items[0].outputSha256, Sha256File(results[0].output));
    EXPECT_TRUE(items[0].staging.empty());   // cleared once the output is committed
}

TEST(Pipeline, RotateKeepsFormatAndSwapsSize)
{
    Fixture f;
    const auto source = f.dir / L"tall.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 40, 30)));
    std::vector<ItemResult> results;
    f.Run("rotate-right", { source }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    EXPECT_EQ(FileName(results[0].output), L"tall (edited).png");
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 30u);
    EXPECT_EQ(h, 40u);
}

TEST(Pipeline, OpaquePicturesSkipTheAlphaChannel)
{
    Fixture f;
    const auto png = f.dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 4000, 3000, true)));
    std::vector<ItemResult> jpg;
    f.Run("to-jpg", { png }, &jpg);
    ASSERT_TRUE(jpg[0].ok) << Narrow(jpg[0].error);

    // A JPEG has no alpha: its PNG is 24-bit, the same pixels without an empty alpha channel.
    std::vector<ItemResult> results;
    f.Run("to-png", { jpg[0].output }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    EXPECT_FALSE(HasAlpha(results[0].output));
    EXPECT_EQ(BitsPerPixel(results[0].output), 24u);
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 4000u);
    EXPECT_EQ(h, 3000u);

    // Shrunk from the JPEG (decoded at half size first, then scaled): exactly the size it always was.
    results.clear();
    f.Run("max-1920", { jpg[0].output }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 1920u);
    EXPECT_EQ(h, 1440u);
    results.clear();
    f.Run("half-size", { jpg[0].output }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 2000u);
    EXPECT_EQ(h, 1500u);

    // A picture with transparency keeps its alpha channel.
    const auto clear = f.dir / L"clear.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(clear, 40, 30)));
    results.clear();
    f.Run("to-tiff", { clear }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    EXPECT_TRUE(HasAlpha(results[0].output));
}

TEST(Pipeline, SameFormatIsSkippedAndNonImagesFail)
{
    Fixture f;
    const auto png = f.dir / L"a.png";
    const auto text = f.dir / L"notes.txt";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    WriteText(text, "hello");
    EXPECT_TRUE(f.runner->IsNoOp(f.recipes.Get("to-png"), png));
    EXPECT_FALSE(f.runner->Accepts(f.recipes.Get("to-png"), text));

    std::vector<ItemResult> results;
    const auto run = f.Run("to-png", { png, text }, &results);
    EXPECT_TRUE(results[0].skipped);
    EXPECT_FALSE(results[1].ok);
    EXPECT_EQ(run.status, status::Failed);   // nothing was produced
    EXPECT_EQ(CountFiles(f.dir, L".png"), 1u);
}

TEST(Pipeline, DuplicateCopiesBytes)
{
    Fixture f;
    const auto source = f.dir / L"notes.txt";
    WriteText(source, "hello");
    std::vector<ItemResult> results;
    f.Run("duplicate", { source }, &results);
    ASSERT_TRUE(results[0].ok);
    EXPECT_EQ(FileName(results[0].output), L"notes (copy).txt");
    EXPECT_EQ(ReadAll(results[0].output), "hello");
    EXPECT_FALSE(f.runner->Accepts(f.recipes.Get("duplicate"), f.dir.path().wstring()));   // folders: not yet
}

// Image and duplicate outputs go through StagedOutput like every engine's: a job that fails after
// its staging file was made removes the "ShiftDrop" folder made for it, and is in history.
TEST(Pipeline, FailedJobsLeaveNoOutputFolder)
{
    Fixture f;
    NamingScope scope(OutputNaming::Subfolder);
    const auto broken = f.dir / L"broken.png";
    WriteText(broken, "not a picture");
    const auto notes = f.dir / L"notes.txt";
    WriteText(notes, "hello");
    // Kept from being read, so the copy fails once its staging file exists, where a file can be kept
    // from being read (on Linux, not as root or on a filesystem that ignores permissions).
    std::vector<std::pair<const char*, std::wstring>> cases{ { "to-jpg", broken } };
    std::optional<ReadLock> lock;
    if (ReadLock::Possible())
        lock.emplace(notes);
    if (lock && lock->Held())
        cases.emplace_back("duplicate", notes);
    else
        std::printf("Pipeline.FailedJobs: \"duplicate\" not tried, as this file can't be kept from being read here\n");

    for (const auto& [id, source] : cases)
    {
        std::vector<ItemResult> results;
        const auto run = f.Run(id, { source }, &results);
        EXPECT_FALSE(results[0].ok) << id;
        EXPECT_FALSE(std::filesystem::exists(f.dir / L"ShiftDrop")) << id;
        const auto items = f.history->Items(run.id);
        ASSERT_EQ(items.size(), 1u) << id;
        EXPECT_EQ(items[0].status, status::Failed) << id;
        EXPECT_TRUE(items[0].staging.empty()) << id;
    }
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

// An output that cannot even start (here a file named "ShiftDrop" is where the output folder goes)
// is a failed row in history for every built-in path, not a silent gap.
TEST(Pipeline, OutputThatCannotStartIsInHistory)
{
    Fixture f;
    NamingScope scope(OutputNaming::Subfolder);
    WriteText(f.dir / L"ShiftDrop", "a file, not a folder");
    const auto png = f.dir / L"a.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto notes = f.dir / L"notes.txt";
    WriteText(notes, "hello");

    for (const auto& [id, source] : { std::pair{ "to-jpg", png }, std::pair{ "duplicate", notes } })
    {
        std::vector<ItemResult> results;
        const auto run = f.Run(id, { source }, &results);
        EXPECT_FALSE(results[0].ok) << id;
        EXPECT_TRUE(results[0].error.starts_with(L"cannot write next to the source")) << id << ": " << Narrow(results[0].error);
        const auto items = f.history->Items(run.id);
        ASSERT_EQ(items.size(), 1u) << id;
        EXPECT_EQ(items[0].status, status::Failed) << id;
        EXPECT_EQ(items[0].error, results[0].error) << id;
    }
    EXPECT_EQ(ReadAll(f.dir / L"ShiftDrop"), "a file, not a folder");
}

TEST(Undo, RefusedWhenAnOutputChanged)
{
    Fixture f;
    const auto a = f.dir / L"a.png";
    const auto b = f.dir / L"b.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 16, 16)));
    ASSERT_TRUE(SUCCEEDED(WritePng(b, 16, 16)));
    std::vector<ItemResult> results;
    const auto run = f.Run("to-bmp", { a, b }, &results);
    ASSERT_TRUE(results[0].ok && results[1].ok);

    WriteText(results[1].output, "edited by someone");
    const auto report = UndoRun(*f.history, run, nullptr);
    EXPECT_FALSE(report.ok);
    ASSERT_EQ(report.modified.size(), 1u);
    EXPECT_EQ(report.modified[0], results[1].output);
    // All or nothing: the unmodified output is still there too.
    EXPECT_TRUE(std::filesystem::exists(results[0].output));
    EXPECT_TRUE(std::filesystem::exists(results[1].output));
    EXPECT_EQ(f.history->RecentRuns(1)[0].status, status::Done);
}

TEST(Undo, RecyclesOutputs)
{
    Fixture f;
    const auto a = f.dir / L"a.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 16, 16)));
    std::vector<ItemResult> results;
    const auto run = f.Run("to-jpg", { a }, &results);
    ASSERT_TRUE(results[0].ok);

    const auto report = UndoRun(*f.history, run, nullptr);
    ASSERT_TRUE(report.ok) << Narrow(report.message);
    EXPECT_EQ(report.recycled, 1);
    EXPECT_FALSE(std::filesystem::exists(results[0].output));
    EXPECT_TRUE(std::filesystem::exists(a));
    EXPECT_EQ(f.history->RecentRuns(1)[0].status, status::Undone);
}

TEST(Compress, QualitySearchFindsTheHighestFit)
{
    int calls = 0;
    const auto linear = [&](int q) { ++calls; return static_cast<int64_t>(q) * 1000; };
    EXPECT_EQ(BestQualityUnder(55'500, 40, 92, linear), 55);
    EXPECT_LE(calls, 7);   // a binary search, not a scan
    EXPECT_EQ(BestQualityUnder(39'000, 40, 92, linear), -1);
    EXPECT_EQ(BestQualityUnder(1'000'000, 40, 92, linear), 92);
    EXPECT_NEAR(ShrinkFactor(250, 1000), 0.46, 1e-9);   // half the side length, minus the margin
    EXPECT_DOUBLE_EQ(ShrinkFactor(0, 1000), 1.0);
}

TEST(Pipeline, CompressFitsTheTargetAndShrinksOnlyWhenNeeded)
{
    Fixture f;
    const auto source = f.dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 1600, 1200, true)));

    std::vector<ItemResult> results;
    f.Run("image-under-1mb", { source }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    EXPECT_EQ(FileName(results[0].output), L"photo (compressed).jpg");
    EXPECT_LE(std::filesystem::file_size(results[0].output), 1024u * 1024u);
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 1600u);   // fits at full size, so it is not scaled

    // A target too small for any quality at full size: the picture is scaled down to fit.
    Recipe tiny;
    std::string error;
    const char* json = R"({ "id": "tiny", "label": "Tiny", "ring": "tools", "suffix": "tiny",
                           "steps": [ { "action": "image.compress", "params": { "maxKB": 30 } } ] })";
    ASSERT_TRUE(ParseRecipe(json, f.recipes.registry, tiny, error)) << error;
    const auto runId = f.history->BeginRun(tiny, 1);
    const auto shrunk = f.runner->Run(tiny, runId, source, std::stop_token{});
    ASSERT_TRUE(shrunk.ok) << Narrow(shrunk.error);
    EXPECT_LE(std::filesystem::file_size(shrunk.output), 30u * 1024u);
    ASSERT_TRUE(ImageSize(shrunk.output, w, h));
    EXPECT_LT(w, 1600u);
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);

    // Already under the target: refused, nothing written.
    const auto again = f.runner->Run(f.recipes.Get("image-under-1mb"), runId, shrunk.output, std::stop_token{});
    EXPECT_FALSE(again.ok);
    EXPECT_EQ(Narrow(again.error), "already under 1 MB");
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

TEST(Pipeline, ReduceSizeEndsAtMostItsShareOfTheSource)
{
    Fixture f;
    const auto source = f.dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 1600, 1200, true)));
    const auto before = std::filesystem::file_size(source);
    for (const int smaller : { 90, 50, 20 })
    {
        const auto id = std::format("reduce-image-{}", smaller);
        const auto& recipe = f.recipes.Get(id);
        EXPECT_EQ(recipe.ring, "reduce");
        const auto runId = f.history->BeginRun(recipe, 1);
        const auto result = f.runner->Run(recipe, runId, source, std::stop_token{});
        ASSERT_TRUE(result.ok) << id << ": " << Narrow(result.error);
        EXPECT_LE(std::filesystem::file_size(result.output), before * static_cast<uintmax_t>(100 - smaller) / 100) << id;
        std::filesystem::remove(result.output);
    }
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

TEST(Pipeline, ConvertsToEveryFormatItCanWrite)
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
        std::vector<ItemResult> results;
        f.Run(c.recipe, { source }, &results);
        ASSERT_TRUE(results[0].ok) << c.recipe << ": " << Narrow(results[0].error);
        EXPECT_EQ(FileName(results[0].output), c.name);
        formats::Image image;
        ASSERT_TRUE(ReadPixels(results[0].output, image)) << c.recipe;
        ASSERT_EQ(image.width, 120u) << c.recipe;
        ASSERT_EQ(image.height, 80u) << c.recipe;
        const uint8_t* left = image.Row(40) + 10 * 4;
        if (c.keepsAlpha)
            EXPECT_EQ(left[3], 0) << c.recipe;
        else   // a format without alpha: the transparent half on white
            EXPECT_TRUE(left[0] >= 245 && left[1] >= 245 && left[2] >= 245 && left[3] == 255) << c.recipe;
    }
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
}

TEST(Pipeline, EditsMoveThePixelsTheRightWay)
{
    Fixture f;
    const auto source = f.dir / L"art.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 120, 80)));
    formats::Image original;
    ASSERT_TRUE(ReadPixels(source, original));
    const auto pixel = [](const formats::Image& image, uint32_t x, uint32_t y) {
        return std::vector<uint8_t>(image.Row(y) + x * 4, image.Row(y) + x * 4 + 4);
    };
    const auto run = [&](const char* recipe, const std::wstring& file) {
        std::vector<ItemResult> results;
        f.Run(recipe, { file }, &results);
        EXPECT_TRUE(results[0].ok) << recipe << ": " << Narrow(results[0].error);
        formats::Image image;
        EXPECT_TRUE(ReadPixels(results[0].output, image)) << recipe;
        return image;
    };

    // A quarter turn clockwise: the top-right corner goes to the bottom right.
    const auto turned = run("rotate-right", source);
    ASSERT_EQ(turned.width, 80u);
    ASSERT_EQ(turned.height, 120u);
    EXPECT_EQ(pixel(turned, 79, 119), pixel(original, 119, 0));
    const auto left = run("rotate-left", source);
    ASSERT_EQ(left.width, 80u);
    ASSERT_EQ(left.height, 120u);
    EXPECT_EQ(pixel(left, 0, 0), pixel(original, 119, 0));   // and anti-clockwise to the top left
    const auto flipped = run("flip", source);
    ASSERT_EQ(flipped.width, 120u);
    ASSERT_EQ(flipped.height, 80u);
    EXPECT_EQ(pixel(flipped, 0, 5), pixel(original, 119, 5));
    const auto half = run("half-size", source);
    EXPECT_EQ(half.width, 60u);
    EXPECT_EQ(half.height, 40u);
    // A picture already small enough is never enlarged.
    EXPECT_EQ(run("max-1920", source).width, 120u);
}

TEST(Pipeline, CameraJpegsComeOutUpright)
{
    Fixture f;
    // A JPEG, then the EXIF block a turned camera writes (orientation 6: turn it clockwise to show it).
    const auto png = f.dir / L"shot.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 64, 48)));
    std::vector<ItemResult> results;
    f.Run("to-jpg", { png }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    auto bytes = ReadAll(results[0].output);
    const std::string app1("\xFF\xE1\x00\x22" "Exif\x00\x00" "II*\x00\x08\x00\x00\x00\x01\x00\x12\x01\x03\x00\x01\x00\x00\x00\x06\x00\x00\x00\x00\x00\x00\x00", 36);
    bytes.insert(2, app1);
    const auto camera = f.dir / L"camera.jpg";
    WriteText(camera, bytes);

    results.clear();
    f.Run("to-png", { camera }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    formats::Image image;
    ASSERT_TRUE(ReadPixels(results[0].output, image));
    ASSERT_EQ(image.width, 48u);
    ASSERT_EQ(image.height, 64u);
    // Stored, the right half was opaque, its blue rising to the right and its green downwards; the
    // left half was transparent, so white in the JPEG. Turned clockwise, the stored right edge is the
    // bottom row: stored top-right at the bottom right, stored bottom-right at the bottom left.
    const uint8_t* bottomRight = image.Row(63) + 47 * 4;
    const uint8_t* bottomLeft = image.Row(63);
    const uint8_t* top = image.Row(2) + 24 * 4;
    EXPECT_GE(bottomRight[0], 200);
    EXPECT_LE(bottomRight[1], 40);
    EXPECT_GE(bottomLeft[0], 200);
    EXPECT_GE(bottomLeft[1], 200);
    EXPECT_GE(top[0], 240);   // the stored left half, white
    EXPECT_GE(top[1], 240);

    // Shrunk while it is decoded (1/2 of 4000 x 3000 covers 2048 x 1536), turned (orientation 8), and
    // still exactly the size the steps give from the whole picture.
    const auto big = f.dir / L"big.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(big, 4000, 3000, true)));
    results.clear();
    f.Run("to-jpg", { big }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    bytes = ReadAll(results[0].output);
    std::string turnedApp1 = app1;
    turnedApp1[28] = 8;
    bytes.insert(2, turnedApp1);
    const auto photo = f.dir / L"photo.jpg";
    WriteText(photo, bytes);
    results.clear();
    f.Run("web-ready", { photo }, &results);
    ASSERT_TRUE(results[0].ok) << Narrow(results[0].error);
    UINT w = 0, h = 0;
    ASSERT_TRUE(ImageSize(results[0].output, w, h));
    EXPECT_EQ(w, 1536u);
    EXPECT_EQ(h, 2048u);
}

TEST(Pipeline, CancellingLeavesNothing)
{
    Fixture f;
    const auto source = f.dir / L"art.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(source, 40, 30)));
    std::stop_source stop;
    stop.request_stop();
    const auto& recipe = f.recipes.Get("to-jpg");
    const auto runId = f.history->BeginRun(recipe, 1);
    // Stopped before it starts: skipped, nothing staged.
    const auto result = f.runner->Run(recipe, runId, source, stop.get_token());
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.skipped);
    EXPECT_EQ(result.error, L"cancelled");
    // Stopped inside the image pipeline, once the picture is decoded: it says so, and the staging
    // file goes.
    {
        StagedOutput out(f.history.get(), runId, source);
        ASSERT_TRUE(out.Ready()) << Narrow(out.Error());
        std::wstring error;
        EXPECT_EQ(RunImageRecipeToFile(recipe, source, out, stop.get_token(), error, recipe.OutputFormatFor(L".png")),
                  HRESULT_FROM_WIN32(ERROR_CANCELLED));
    }
    EXPECT_EQ(CountFiles(f.dir, L".sdpart"), 0u);
    EXPECT_EQ(CountFiles(f.dir, L".jpg"), 0u);
}
