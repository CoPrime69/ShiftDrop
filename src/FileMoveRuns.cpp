// The part of FileMove.h that only reads history: which runs were moves and renames, whose undo puts
// items back instead of recycling them (Undo.cpp). It needs no Windows, unlike the moves themselves.
#include "FileMove.h"

#include <nlohmann/json.hpp>

#include <string>

namespace sd
{
    namespace
    {
        // The action of a run's one-step recipe ("file.move"), or empty.
        std::string RunAction(const RunRecord& run)
        {
            const auto json = nlohmann::json::parse(run.recipeJson, nullptr, false);
            if (json.is_discarded() || !json.contains("steps") || !json["steps"].is_array() || json["steps"].size() != 1)
                return {};
            const auto& step = json["steps"][0];
            return step.is_object() ? step.value("action", std::string{}) : std::string{};
        }
    }

    bool IsMoveRun(const RunRecord& run)
    {
        return RunAction(run) == "file.move";
    }

    bool IsRenameRun(const RunRecord& run)
    {
        return RunAction(run) == "file.rename";
    }
}
