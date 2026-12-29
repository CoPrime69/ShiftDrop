#include "RecipeStore.h"
#include "BuiltinRecipes.h"   // src/recipes/builtin.json, made by CMakeLists.txt
#include "Engine.h"
#include "FileIo.h"
#include "Log.h"
#include "Utf.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>

namespace sd
{
    nlohmann::json RecipeStore::BuiltInList(std::string_view module)
    {
#ifdef _WIN32
        constexpr std::string_view platform = "windows";
#else
        constexpr std::string_view platform = "linux";
#endif
        static const auto file = nlohmann::json::parse(BuiltInRecipesJson());
        auto list = nlohmann::json::array();
        for (const auto& item : file)
        {
            if (item.value("module", std::string()) != module)
                continue;
            if (const auto only = item.find("platforms");
                only != item.end() && std::none_of(only->begin(), only->end(), [&](const nlohmann::json& p) { return p.get<std::string>() == platform; }))
                continue;
            auto recipe = item;
            recipe.erase("module");      // the keys only builtin.json has (docs/recipes.md)
            recipe.erase("platforms");
            recipe.erase("mac");
            list.push_back(std::move(recipe));
        }
        return list;
    }

    std::string RecipeStore::BuiltInJson()
    {
        auto all = BuiltInList({});   // the core's slices, then each feature module's (Modules.cpp)
        AppendModuleRecipes(all);
        return all.dump();
    }

    const char* RecipeStore::ExampleJson()
    {
        return R"({
  // Example recipe. Edit or copy this file; ShiftDrop reads every *.json in this folder at startup.
  // Reference: docs/recipes.md in the ShiftDrop repository.
  "id": "web-ready",
  "label": "Web",
  "description": "Resize to at most 2048 px, encode WebP quality 80, no metadata",
  "steps": [
    { "action": "image.resize", "params": { "maxEdge": 2048 } },
    { "action": "image.strip_metadata" },
    { "action": "image.encode", "params": { "format": "webp", "quality": 80 } }
  ]
}
)";
    }

    void RecipeStore::Load(const ActionRegistry& registry, const std::wstring& folder)
    {
        m_recipes.clear();
        m_errors.clear();

        const auto builtIns = nlohmann::json::parse(BuiltInJson());
        for (const auto& item : builtIns)
        {
            Recipe r;
            std::string error;
            if (ParseRecipe(item.dump(), registry, r, error))
            {
                r.builtIn = true;
                m_recipes.push_back(std::move(r));
            }
            else
            {
                log::Error(L"recipes: built-in is invalid: {}", Widen(error));   // a bug, caught by tests
            }
        }

        std::error_code ec;
        if (!std::filesystem::exists(folder, ec))
        {
            std::filesystem::create_directories(folder, ec);
            std::ofstream(std::filesystem::path(folder) / L"web-ready.json", std::ios::binary) << ExampleJson();
            log::Info(L"recipes: created {} with an example recipe", folder);
        }

        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
            if (entry.is_regular_file() && entry.path().extension() == L".json")
                files.push_back(entry.path());
        std::sort(files.begin(), files.end());

        for (const auto& path : files)
        {
            std::string text;
            ReadFileBytes(path.wstring(), text);   // an unreadable file parses as empty and is reported below
            Recipe r;
            std::string error;
            if (!ParseRecipe(text, registry, r, error))
            {
                m_errors.push_back(std::format(L"{}: {}", path.filename().wstring(), Widen(error)));
                log::Warn(L"recipes: {} ignored: {}", path.wstring(), Widen(error));
                continue;
            }
            r.sourcePath = path.wstring();
            auto same = std::find_if(m_recipes.begin(), m_recipes.end(), [&](const Recipe& x) { return x.id == r.id; });
            if (same != m_recipes.end())
            {
                log::Info(L"recipes: {} replaces '{}'", path.filename().wstring(), Widen(r.id));
                *same = std::move(r);
            }
            else
            {
                m_recipes.push_back(std::move(r));
            }
        }
        log::Info(L"recipes: {} loaded, {} with errors", m_recipes.size(), m_errors.size());
    }

    const Recipe* RecipeStore::Find(std::string_view id) const
    {
        for (const auto& r : m_recipes)
            if (r.id == id)
                return &r;
        return nullptr;
    }
}
