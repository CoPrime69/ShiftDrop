#include "Engine.h"
#include "RecipeStore.h"

#include <algorithm>

// What the core does with the list of feature modules (FeatureModules, in Modules.cpp): register their
// actions, add their built-in recipes and make their engines. The list itself is per platform: Modules.cpp
// on Windows, platform/linux/Modules.cpp on Linux, which has only the modules ported so far.
namespace sd
{
    void RegisterModuleActions(ActionRegistry& registry)
    {
        for (const auto& m : FeatureModules())
            if (m.registerActions)
                m.registerActions(registry);
    }

    void AppendModuleRecipes(nlohmann::json& builtIns)
    {
        for (const auto& m : FeatureModules())
        {
            // The module's slices in src/recipes/builtin.json ("module": its name), then any it makes itself.
            auto recipes = RecipeStore::BuiltInList(m.name);
            if (m.builtInRecipes)
                for (auto& recipe : nlohmann::json::parse(m.builtInRecipes()))
                    recipes.push_back(std::move(recipe));
            for (auto& recipe : recipes)
            {
                // "after": a slice with a long label goes right after the one named, so on a full
                // wheel it lands where its two lines fit (the end of the list is the outer ring).
                auto at = builtIns.end();
                if (const auto after = recipe.find("after"); after != recipe.end())
                {
                    const auto id = after->get<std::string>();
                    at = std::find_if(builtIns.begin(), builtIns.end(), [&](const nlohmann::json& r) { return r.value("id", "") == id; });
                    if (at != builtIns.end())
                        ++at;
                    recipe.erase("after");
                }
                builtIns.insert(at, std::move(recipe));
            }
        }
    }

    std::vector<std::unique_ptr<IEngine>> MakeModuleEngines(const EngineServices& services)
    {
        std::vector<std::unique_ptr<IEngine>> engines;
        for (const auto& m : FeatureModules())
            if (m.makeEngine)
                if (auto e = m.makeEngine(services))
                    engines.push_back(std::move(e));
        return engines;
    }
}
