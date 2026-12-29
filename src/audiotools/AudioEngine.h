#pragma once
#include "Action.h"
#include "Engine.h"
#include "Recipe.h"
#include "mediaeditor/EditorApi.h"
#include "platform/WinTypes.h"

#include <stop_token>
#include <string>

// The audio tools' actions (audio.*) and how each one runs (their slices: src/recipes/builtin.json).
namespace sd::audiotools
{
    void RegisterActions(ActionRegistry& registry);
    // A tool's own built-in recipe (id, label, suffix, icon, action; src/recipes/builtin.json), for one
    // picked in the editor's tabs. Null for a tool of the other kind.
    nlohmann::json ToolRecipe(mediatools::EditorTool tool);

    bool NeedsEditor(const RecipeStep& step);
    // Normalize's chooser: Speech (-16), Music (-14) or Broadcast (-23 LUFS). False when cancelled.
    bool ChooseLoudness(HWND owner, size_t files, double& target);

    ItemResult Run(const EngineServices& services, const Recipe& recipe, int64_t runId, const std::wstring& source, std::stop_token stop,
                   const ProgressFn& progress);
}
