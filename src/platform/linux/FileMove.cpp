// FileMove.h's Move and Rename on Linux, for now: each item says it isn't there yet, and nothing is
// touched. FileMoveRuns.cpp, what History knows about them, is shared.
#include "FileMove.h"

namespace sd
{
    namespace
    {
        std::vector<MoveOutcome> NotYet(const std::vector<std::wstring>& sources, int64_t& runId)
        {
            runId = 0;
            std::vector<MoveOutcome> outcomes;
            for (const auto& source : sources)
            {
                MoveOutcome o;
                o.source = source;
                o.error = L"moving and renaming aren't on Linux yet";
                outcomes.push_back(std::move(o));
            }
            return outcomes;
        }
    }

    std::vector<MoveOutcome> MoveToFolder(const Recipe&, const std::vector<std::wstring>& sources, const std::wstring&, HistoryStore*, int64_t& runId)
    {
        return NotYet(sources, runId);
    }

    std::vector<MoveOutcome> RenameItems(const Recipe&, const std::vector<Rename>& renames, HistoryStore*, int64_t& runId)
    {
        std::vector<std::wstring> sources;
        for (const auto& r : renames)
            sources.push_back(r.from);
        return NotYet(sources, runId);
    }
}
