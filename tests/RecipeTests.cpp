#include "BuiltinRecipes.h"
#include "Features.h"
#include "Recipe.h"
#include "RecipeStore.h"
#include "TestUtil.h"

#include <set>

using namespace sd;
using namespace sd::test;

namespace
{
    std::string ErrorOf(std::string_view json)
    {
        ActionRegistry registry;
        Recipe r;
        std::string error;
        EXPECT_FALSE(ParseRecipe(json, registry, r, error)) << json;
        return error;
    }
}

TEST(Recipe, DefaultsAreFilledIn)
{
    ActionRegistry registry;
    Recipe r;
    std::string error;
    ASSERT_TRUE(ParseRecipe(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.resize" }, { "action": "image.encode" } ] })",
                            registry, r, error)) << error;
    EXPECT_EQ(r.steps[0].params["maxEdge"], 2048);
    EXPECT_EQ(r.steps[1].params["format"], "png");
    EXPECT_EQ(r.steps[1].params["quality"], 90);
    EXPECT_EQ(r.ring, "convert");
    EXPECT_EQ(r.suffix, L"converted");
}

TEST(Recipe, CommentsAreAllowed)
{
    ActionRegistry registry;
    Recipe r;
    std::string error;
    EXPECT_TRUE(ParseRecipe("// note\n{ \"id\": \"x\", \"label\": \"X\", /* inline */ \"steps\": [ { \"action\": \"image.encode\" } ] }",
                            registry, r, error)) << error;
}

TEST(Recipe, ErrorsNameTheField)
{
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.encode", "params": { "quality": 140 } } ] })")
                  .find("steps[0].params.quality"), std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.blur" } ] })").find("unknown action 'image.blur'"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "colour": "red", "steps": [ { "action": "image.encode" } ] })").find("colour"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.encode", "params": { "format": "gif" } } ] })")
                  .find("format"), std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "a b", "label": "X", "steps": [ { "action": "image.encode" } ] })").find("id"), std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "ring": "edit", "steps": [ { "action": "image.encode" } ] })").find("ring"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "suffix": "a/b", "steps": [ { "action": "image.encode" } ] })").find("suffix"),
              std::string::npos);
}

TEST(Recipe, StepOrderIsEnforced)
{
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.encode" }, { "action": "image.resize" } ] })")
                  .find("must be the last step"), std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "image.resize" } ] })").find("last step must be image.encode"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({ "id": "x", "label": "X", "steps": [ { "action": "file.copy" }, { "action": "image.encode" } ] })")
                  .find("only step"), std::string::npos);
}

TEST(Recipe, SameFormatResolvesPerSource)
{
    TempDir dir;
    Recipes recipes(dir);
    const auto& rotate = recipes.Get("rotate-right");
    EXPECT_STREQ(rotate.OutputFormatFor(L".jpeg")->id, "jpg");
    EXPECT_STREQ(rotate.OutputFormatFor(L".webp")->id, "webp");
    EXPECT_STREQ(rotate.OutputFormatFor(L".gif")->id, "png");   // no GIF encoder: PNG keeps every pixel
}

TEST(Recipe, UserRecipeReplacesBuiltIn)
{
    TempDir dir;
    std::filesystem::create_directories(dir.path() / L"recipes");
    WriteText((dir.path() / L"recipes" / L"png.json").wstring(), R"({ "id": "to-png", "label": "PNG!", "steps": [ { "action": "image.encode" } ] })");
    WriteText((dir.path() / L"recipes" / L"broken.json").wstring(), R"({ "id": "broken", "steps": [] })");
    Recipes recipes(dir);
    EXPECT_EQ(recipes.Get("to-png").label, L"PNG!");
    ASSERT_EQ(recipes.store.Errors().size(), 1u);
    EXPECT_NE(recipes.store.Errors()[0].find(L"broken.json"), std::wstring::npos);
}

// src/recipes/builtin.json, as compiled in: one array of recipes with unique ids, whose keys for the
// apps that share it are well formed (docs/recipes.md). Every slice of this platform's list loads
// (BuiltInsAndExampleLoadWithoutErrors).
TEST(Recipe, SharedBuiltInFileParsesWithUniqueIds)
{
    const auto file = nlohmann::json::parse(BuiltInRecipesJson(), nullptr, /*allow_exceptions*/ false);
    ASSERT_TRUE(file.is_array());
    EXPECT_GT(file.size(), 50u);
    std::set<std::string> ids;
    for (const auto& r : file)
    {
        ASSERT_TRUE(r.is_object());
        ASSERT_TRUE(r.contains("id") && r["id"].is_string()) << r.dump();
        const auto id = r["id"].get<std::string>();
        EXPECT_TRUE(ids.insert(id).second) << "id used twice: " << id;
        if (r.contains("module"))
        {
            EXPECT_TRUE(r["module"].is_string() && !r["module"].get<std::string>().empty()) << id;
        }
        if (r.contains("platforms"))
        {
            ASSERT_TRUE(r["platforms"].is_array() && !r["platforms"].empty()) << id;
            for (const auto& p : r["platforms"])
                EXPECT_TRUE(p == "windows" || p == "linux" || p == "mac") << id << ": " << p.dump();
        }
        if (r.contains("mac"))
        {
            EXPECT_TRUE(r["mac"].is_object()) << id;
        }
    }

    // This platform's list: unique ids, without the shared file's own keys, Mac-only slices left out.
    const auto list = nlohmann::json::parse(RecipeStore::BuiltInJson());
    std::set<std::string> listed;
    for (const auto& r : list)
    {
        EXPECT_TRUE(listed.insert(r.at("id").get<std::string>()).second) << r.at("id");
        EXPECT_FALSE(r.contains("module") || r.contains("platforms") || r.contains("mac")) << r.at("id");
    }
    EXPECT_FALSE(listed.contains("reveal"));   // Show in Finder, the Mac's own
    EXPECT_TRUE(listed.contains("rename"));
    EXPECT_TRUE(listed.contains("to-mp4"));
}

TEST(Features, SlicesAndSectionsTurnOff)
{
    EXPECT_EQ(SplitIds(" to-tiff, to-bmp,,to-tiff "), (std::set<std::string>{ "to-bmp", "to-tiff" }));
    EXPECT_EQ(JoinIds({ "b", "a" }), "a,b");
    EXPECT_TRUE(SplitIds("").empty());

    Features f;
    Recipe tiff;
    tiff.id = "to-tiff";
    tiff.ring = "convert";
    Recipe rotate;
    rotate.id = "rotate-right";
    rotate.ring = "tools";
    EXPECT_TRUE(f.RecipeOn(tiff));
    f.off.insert("to-tiff");
    EXPECT_FALSE(f.RecipeOn(tiff));
    EXPECT_TRUE(f.RecipeOn(rotate));
    f.sections[static_cast<size_t>(Ring::Tools)] = false;
    EXPECT_FALSE(f.RecipeOn(rotate));
    EXPECT_EQ(f.SectionsOn(), 3);
    EXPECT_EQ(RingFromId("reduce"), Ring::Reduce);
    EXPECT_EQ(RingFromId("nonsense"), Ring::Convert);
}
