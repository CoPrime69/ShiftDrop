#include "Undo.h"
#include "ErrorText.h"
#include "FileMove.h"
#include "Hash.h"
#include "Log.h"
#include "PathUtil.h"
#include "Strings.h"
#include "platform/RecycleBin.h"

#include <filesystem>
#include <format>
#include <vector>

namespace sd
{
    namespace
    {
        // Also undoes a rename: the item moves back into the folder it is already in, under its old name.
        UndoReport UndoMove(HistoryStore& history, const RunRecord& run, HWND owner, bool rename)
        {
            UndoReport report;
            const int64_t runId = run.id;
            std::vector<const ItemRecord*> toMove;
            const auto items = history.Items(runId);
            for (const auto& item : items)
            {
                if (item.status != status::Done || item.output.empty())
                    continue;
                if (!PathExists(item.output))
                    ++report.alreadyGone;
                // A rename that only changed the case finds itself at the old name: not in the way.
                else if (!EqualsNoCase(item.source, item.output) && PathExists(item.source))
                    report.occupied.push_back(item.source);
                else
                    toMove.push_back(&item);
            }
            if (!report.occupied.empty())
            {
                report.message = std::format(L"Not undone: there is a new {} where the original was.",
                                             FileName(report.occupied.front()));
                log::Warn(L"undo: move run {} refused, {} original location(s) taken", runId, report.occupied.size());
                return report;
            }

            HRESULT hr = S_OK;
            std::vector<std::wstring> alsoThere;
            if (!toMove.empty())
            {
                std::vector<platform::PutBack> back;
                for (const auto* item : toMove)
                    back.push_back({ item->output, item->source });
                hr = platform::PutItemsBack(back, rename, owner, alsoThere);
            }
            if (FAILED(hr))
            {
                report.message = std::format(L"Undo failed ({}).", HexCode(hr));
                log::Error(L"undo: move run {} failed {}", runId, HexCode(hr));
                return report;
            }
            for (const auto* item : toMove)
                history.SetItemStatus(item->id, status::Undone);
            history.SetRunStatus(runId, status::Undone);
            report.ok = true;
            report.movedBack = static_cast<int>(toMove.size());
            const auto done = rename ? std::format(L"Gave {} item(s) their old names back", report.movedBack)
                                     : std::format(L"Moved {} item(s) back", report.movedBack);
            report.message = done + (report.alreadyGone ? std::format(L" ({} were no longer there).", report.alreadyGone) : std::wstring(L"."));
            if (!alsoThere.empty())
                report.message += std::format(L" {} changed meanwhile, so some of it is also still in {}.", FileName(alsoThere.front()),
                                              std::filesystem::path(alsoThere.front()).parent_path().wstring());
            log::Info(L"undo: {} run {}: {}", rename ? L"rename" : L"move", runId, report.message);
            return report;
        }
    }

    UndoReport UndoRun(HistoryStore& history, const RunRecord& run, HWND owner)
    {
        if (IsMoveRun(run) || IsRenameRun(run))
            return UndoMove(history, run, owner, IsRenameRun(run));
        const int64_t runId = run.id;
        UndoReport report;
        const auto items = history.Items(runId);
        std::vector<const ItemRecord*> toRecycle;

        for (const auto& item : items)
        {
            if (item.status != status::Done || item.output.empty())
                continue;
            if (!PathExists(item.output))
            {
                ++report.alreadyGone;
                continue;
            }
            // Hashing each output is the honest check (a timestamp can be preserved by an editor).
            // It is quick for pictures; a large video takes a moment.
            // Folder outputs (frames, pages) carry no hash; they are recycled as they are.
            if (!item.outputSha256.empty() && Sha256File(item.output) != item.outputSha256)
            {
                report.modified.push_back(item.output);
                continue;
            }
            toRecycle.push_back(&item);
        }

        if (!report.modified.empty())
        {
            report.message = std::format(L"Not undone: {} was changed after ShiftDrop created it.",
                                         FileName(report.modified.front()));
            log::Warn(L"undo: run {} refused, {} output(s) modified", runId, report.modified.size());
            return report;
        }

        if (!toRecycle.empty())
        {
            std::vector<std::wstring> paths;
            for (const auto* item : toRecycle)
                paths.push_back(item->output);
            const HRESULT hr = platform::RecycleItems(paths, owner);
            if (FAILED(hr))
            {
                report.message = std::format(L"Undo failed ({}).", HexCode(hr));
                log::Error(L"undo: run {} failed {}", runId, HexCode(hr));
                return report;
            }
        }

        for (const auto* item : toRecycle)
            history.SetItemStatus(item->id, status::Undone);
        history.SetRunStatus(runId, status::Undone);
        report.ok = true;
        report.recycled = static_cast<int>(toRecycle.size());
        report.message = report.alreadyGone ? std::format(L"Moved {} file(s) to the {} ({} were already gone).", report.recycled,
                                                          platform::RecycleBinName(), report.alreadyGone)
                                            : std::format(L"Moved {} file(s) to the {}.", report.recycled, platform::RecycleBinName());
        log::Info(L"undo: run {}: {}", runId, report.message);
        return report;
    }
}
