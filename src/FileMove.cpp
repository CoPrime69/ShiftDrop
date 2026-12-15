#include "FileMove.h"
#include "Log.h"
#include "PathUtil.h"
#include "platform/MoveItems.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>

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

        // One run of either kind: its history entries, what each item came to, and which of them go to
        // the platform. The items it is told a reason for stay where they are.
        struct Run
        {
            HistoryStore* history;
            int64_t id = 0;
            std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
            std::vector<MoveOutcome> outcomes;
            std::vector<int64_t> itemIds;
            std::vector<platform::Moving> moving;
            std::vector<size_t> which;   // moving's places in `outcomes`

            Run(const Recipe& recipe, size_t count, HistoryStore* store) : history(store)
            {
                id = history ? history->BeginRun(recipe, static_cast<int>(count)) : 0;
            }
            MoveOutcome& Begin(const std::wstring& source)
            {
                auto& out = outcomes.emplace_back();
                out.source = source;
                itemIds.push_back(history ? history->BeginItem(id, source, L"") : 0);
                return out;
            }
            void Move(std::wstring name = {})
            {
                moving.push_back({ outcomes.back().source, std::move(name) });
                which.push_back(outcomes.size() - 1);
            }
            void Finish(const wchar_t* what, bool sizes)
            {
                for (size_t i = 0; i < moving.size(); ++i)
                {
                    auto& out = outcomes[which[i]];
                    out.ok = moving[i].error.empty() && !moving[i].to.empty();
                    out.destination = moving[i].to;
                    out.error = moving[i].error;
                }
                const auto ms = static_cast<int64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
                for (size_t i = 0; i < outcomes.size(); ++i)
                {
                    const auto& out = outcomes[i];
                    if (out.ok)
                        log::Info(L"{}: {} -> {}", what, out.source, out.destination);
                    else
                        log::Warn(L"{}: {} {}: {}", what, out.source, out.skipped ? L"skipped" : L"failed", out.error);
                    // No hash: undoing a move never deletes anything, so an edited file can safely go back.
                    if (history)
                        history->FinishItem(itemIds[i], out.ok ? status::Done : out.skipped ? status::Skipped : status::Failed, out.destination,
                                            sizes && out.ok && !IsFolder(out.destination) ? FileSize(out.destination) : 0, "", out.error, ms);
                }
                if (history)
                    history->FinishRun(id);
            }
        };
    }

    std::vector<MoveOutcome> MoveToFolder(const Recipe& recipe, const std::vector<std::wstring>& sources,
                                          const std::wstring& folderIn, HistoryStore* history, int64_t& runId)
    {
        Run run(recipe, sources.size(), history);
        const std::wstring folder = platform::FolderPath(folderIn);
        for (const auto& given : sources)
        {
            auto& out = run.Begin(given);
            const auto source = platform::ItemPath(given);
            if (platform::SamePath(std::filesystem::path(source).parent_path().wstring(), folder))
            {
                out.skipped = true;
                out.error = L"already in that folder";
            }
            else if (platform::SamePath(source, folder) || IsWithin(folder, source))
                out.error = L"a folder can't be moved into itself";
            else
                run.Move();
        }
        if (!run.moving.empty())
            platform::MoveItems(run.moving, folder);
        run.Finish(L"move", true);
        runId = run.id;
        return std::move(run.outcomes);
    }

    std::vector<MoveOutcome> RenameItems(const Recipe& recipe, const std::vector<Rename>& renames, HistoryStore* history, int64_t& runId)
    {
        Run run(recipe, renames.size(), history);
        for (const auto& rename : renames)
        {
            auto& out = run.Begin(rename.from);
            const std::filesystem::path to(rename.to);
            if (rename.to == rename.from)
            {
                out.skipped = true;
                out.error = L"the name stays the same";
            }
            else if (!platform::SamePath(to.parent_path().wstring(), std::filesystem::path(rename.from).parent_path().wstring()))
                out.error = L"a new name can't move it to another folder";
            else
                run.Move(to.filename().wstring());
        }
        if (!run.moving.empty())
            platform::RenameItems(run.moving);
        run.Finish(L"rename", false);
        runId = run.id;
        return std::move(run.outcomes);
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
