// The recipe tests for what the Linux build has: the core's slices and those of the modules ported so far
// (platform/linux/Modules.cpp). Windows' are in tests/platform/win/WinRecipeTests.cpp; the others are in
// tests/RecipeTests.cpp. When a module is ported, its slices join the counts here.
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
    EXPECT_TRUE(std::filesystem::exists(dir.path() / L"recipes" / L"web-ready.json"));
    const auto& web = recipes.Get("web-ready");
    EXPECT_FALSE(web.builtIn);
    EXPECT_EQ(web.steps.size(), 3u);

    size_t convert = 0, tools = 0, reduce = 0, files = 0;
    for (const auto& r : recipes.store.All())
        ++(r.ring == "convert" ? convert : r.ring == "tools" ? tools : r.ring == "reduce" ? reduce : files);
    EXPECT_EQ(convert, 49u);   // PNG, JPG, WebP, AVIF, HEIC, TIFF, BMP + Web + 15 video/audio formats + 5 for spreadsheets + 6 for documents + 5 for PDFs + 3 for the Office bridge + 7 for archives and folders
    EXPECT_EQ(tools, 36u);     // 6 quick edits + 2 image and 4 media compress presets + 5 PDF tools + 2 for OCR (shown with Tesseract) + Inspect + 4 photo tools + 7 video and 5 audio tools
    EXPECT_EQ(reduce, 24u);    // 90% to 20% smaller, for pictures, for video and audio, and for PDFs
    EXPECT_EQ(files, 9u);      // Copy, Move to folder, Copy path, Terminal, Duplicate, Rename + the shelf's Float + Share (not shown on Linux) + Zip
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
    for (const auto& r : recipes.store.All())
    {
        EXPECT_FALSE(r.label.ends_with(L"…") || r.label.ends_with(L"...")) << r.id;
        EXPECT_EQ(r.label.find_first_of(L"↻↺"), std::wstring::npos) << r.id;
    }
    // Which slices show their label alone, in bold: format names and media presets.
    EXPECT_TRUE(recipes.Get("to-png").NameOnlySlice());
    EXPECT_TRUE(recipes.Get("media-under-10mb").NameOnlySlice());
    EXPECT_FALSE(recipes.Get("rotate-right").NameOnlySlice());
    EXPECT_FALSE(recipes.Get("image-under-1mb").NameOnlySlice());
}
