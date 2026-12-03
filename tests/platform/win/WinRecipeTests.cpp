// The recipe tests that count on every feature module, which only the Windows build has so far (each
// module's slices: video and audio editors, PDF, archives...). Linux's own are in
// tests/platform/linux/LinuxRecipeTests.cpp; the others are in tests/RecipeTests.cpp.
#include "Recipe.h"
#include "TestUtil.h"

#include <filesystem>

using namespace sd;
using namespace sd::test;

TEST(Recipe, BuiltInsAndExampleLoadWithoutErrors)
{
    TempDir dir;
    Recipes recipes(dir);
    EXPECT_TRUE(recipes.store.Errors().empty());
    // The example is seeded into an empty recipes folder and loads like any user recipe.
    EXPECT_TRUE(std::filesystem::exists(dir / L"recipes\\web-ready.json"));
    const auto& web = recipes.Get("web-ready");
    EXPECT_FALSE(web.builtIn);
    EXPECT_EQ(web.steps.size(), 3u);

    size_t convert = 0, tools = 0, reduce = 0, files = 0;
    for (const auto& r : recipes.store.All())
        ++(r.ring == "convert" ? convert : r.ring == "tools" ? tools : r.ring == "reduce" ? reduce : files);
    EXPECT_EQ(convert, 52u);  // PNG, JPG, WebP, AVIF, HEIC, TIFF, BMP + Web + 15 video/audio formats + 5 PDF + 6 documents, 5 spreadsheets, 3 subtitles, 3 office bridge + 7 archive
    EXPECT_EQ(tools, 39u);    // 6 quick edits + 2 image and 4 media compress presets + Inspect + 7 PDF/OCR + 7 video and 5 audio tools + Crop, Redact, Share-safe + Edit, Annotate, Background, Collage
    EXPECT_EQ(reduce, 24u);   // 90% to 20% smaller, for pictures, video and audio, and PDFs
    EXPECT_EQ(files, 10u);    // Copy, Move to folder, Copy path, Terminal, Duplicate, Remove metadata, Rename, Float, Share, Zip
    EXPECT_TRUE(recipes.Get("move").IsFileAction());
}

TEST(Recipe, SliceLabelsReadAsWholeWords)
{
    TempDir dir;
    Recipes recipes(dir);
    // The two rotations say which way in words: arrows alone were hard to tell apart.
    EXPECT_EQ(recipes.Get("rotate-right").label, L"Rotate right");
    EXPECT_EQ(recipes.Get("rotate-left").label, L"Rotate left");
    EXPECT_EQ(recipes.Get("move").label, L"Move to folder");
    EXPECT_EQ(recipes.Get("rename").label, L"Rename");
    // Slices that open an editor have no trailing "...", which read as a cut-off label.
    const std::pair<const char*, const wchar_t*> editors[] = {
        { "video-trim", L"Trim" },   { "video-crop", L"Crop" },         { "video-speed", L"Speed" },   { "video-join", L"Join" },
        { "video-frames", L"Frames" }, { "video-split", L"Split" },     { "video-redact", L"Redact" }, { "audio-trim", L"Trim" },
        { "audio-channels", L"Channel" }, { "audio-bleep", L"Bleep" }, { "audio-visualizer", L"Visuals" },
    };
    for (const auto& [id, label] : editors)
        EXPECT_EQ(recipes.Get(id).label, label) << id;
    for (const auto& r : recipes.store.All())
    {
        EXPECT_FALSE(r.label.ends_with(L"\u2026") || r.label.ends_with(L"...")) << r.id;
        EXPECT_EQ(r.label.find_first_of(L"\u21bb\u21ba"), std::wstring::npos) << r.id;
    }
    // Which slices show their label alone, in bold: format names and media presets.
    EXPECT_TRUE(recipes.Get("to-png").NameOnlySlice());
    EXPECT_TRUE(recipes.Get("media-under-10mb").NameOnlySlice());
    EXPECT_FALSE(recipes.Get("rotate-right").NameOnlySlice());
    EXPECT_FALSE(recipes.Get("image-under-1mb").NameOnlySlice());
    EXPECT_FALSE(recipes.Get("video-trim").NameOnlySlice());
}
