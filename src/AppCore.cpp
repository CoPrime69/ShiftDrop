#include "AppCore.h"
#include "Brand.h"
#include "Engine.h"
#include "FormatText.h"
#include "Log.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "Utf.h"
#include "platform/DraggedFiles.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>

namespace sd
{
    namespace
    {
        constexpr size_t kMaxSlices = 60;            // two rings hold 16; past that the wheel pages (keyboard/WheelLayout.h)

        // A Reduce size recipe's target, as a percentage of the source's size (10 for "90% smaller").
        int ReducePercent(const Recipe& recipe)
        {
            for (const auto& step : recipe.steps)
                if (const int percent = step.params.value("percent", 0); percent > 0)
                    return percent;
            return 0;
        }

        struct BatchState
        {
            BatchPosts notify;
            Recipe recipe;   // a copy: workers never touch the RecipeStore
            std::mutex mutex;
            BatchResult result;
            std::atomic<size_t> remaining{ 0 };
            std::stop_source cancel;          // the top panel's ×; also requested when the app shuts down
            std::atomic<int> lastPermille{ -1 };   // throttles progress posts to whole tenths of a percent
            std::shared_ptr<VirtualDrop> virtualDrop;   // dragged out of an app: its saved copies last as long as the batch
            std::vector<double> done;              // each file's own progress, 0..1 (under mutex)

            // Sets file i's progress and returns the whole batch's, in files.
            double Progress(size_t i, double fraction)
            {
                std::scoped_lock lock(mutex);
                done[i] = fraction;
                double sum = 0;
                for (const double d : done)
                    sum += d;
                return sum;
            }
        };

        // "Desktop" for a user's Desktop folder; a drive's root has no file name, so it is shown whole.
        std::wstring FolderName(const std::wstring& folder)
        {
            const auto name = FileName(folder);
            return name.empty() ? folder : name;
        }
    }

    Look SliceLook(const Recipe& recipe)
    {
        if (recipe.icon)
            return { recipe.icon };   // the recipe names its own (feature modules, user recipes)
        if (recipe.NameOnlySlice())
            return {};
        const auto& step = recipe.steps.front();
        const auto& a = step.action;
        if (a == "image.rotate")
        {
            // Rotate (clockwise arrow); counter-clockwise is the same glyph mirrored.
            const auto degrees = step.params.value("degrees", std::string("90"));
            return { 0xE7AD, degrees == "270" };
        }
        if (a == "image.flip") return { 0xE8AB };              // Switch (two arrows)
        if (a == "image.scale") return { 0xE73F };             // BackToWindow (shrink)
        if (a == "image.resize") return { 0xE740 };            // FullScreen (fit)
        if (a == "image.strip_metadata") return { 0xE72E };    // Lock
        if (a == "file.copy") return { 0xE8C8 };               // Copy
        if (a == "file.move") return { 0xE8DE };               // MoveToFolder
        if (a == "file.copy_path") return { 0xE71B };          // Link
        if (a == "file.terminal") return { 0xE756 };           // CommandPrompt
        if (a == "file.duplicate") return { 0xE8A5 };          // Document
        if (a == "file.rename") return { 0xE8AC };             // Rename
        return { 0xE9F5 };                                     // Processing (a generic recipe)
    }

    WheelContent AppCore::ContentFor(const std::vector<std::wstring>& files, Ring ring) const
    {
        WheelContent content;
        content.centerText = files.size() == 1 ? std::wstring(L"1 file") : std::format(L"{} files", files.size());
        const char* ringId = RingId(ring);
        // Files dragged out of a browser or a mail app are not on disk until they are dropped, so
        // until then their names alone decide; the job checks the rest once they are saved.
        const bool unsaved = !files.empty() && platform::OnlyANameYet(files.front());
        const auto accepts = [&](const Recipe& recipe, const std::wstring& f, std::wstring* why) {
            if (const auto* engine = m_runner->EngineFor(recipe); engine && engine->NeedsEditor(recipe) && !engine->EditorAvailable(recipe, why))
                return false;
            if (!unsaved)
                return m_runner->Accepts(recipe, f, why);
            if (recipe.IsMedia() && !m_media->Available())
            {
                *why = L"the media engine is missing; reinstall to convert video and audio";
                return false;
            }
            if (m_runner->Applies(recipe, f))
                return true;
            *why = L"not for this kind of file";
            return false;
        };
        // Each wheel shows the recipes meant for these files: video formats for videos, image formats
        // for photos. With nothing meant for all of them (a photo and a video), the ones meant for
        // some; with nothing meant for any (a PDF), all of them, disabled, so the wheel still says
        // what it does.
        std::vector<const Recipe*> forAll, forAny, onRing;
        for (const auto& recipe : m_recipes.All())
        {
            if (recipe.ring != ringId || !m_features.RecipeOn(recipe) || !m_runner->AppliesToDrop(recipe, files.size()))
                continue;
            onRing.push_back(&recipe);
            const auto applies = [&](const std::wstring& f) { return m_runner->Applies(recipe, f); };
            if (std::all_of(files.begin(), files.end(), applies))
                forAll.push_back(&recipe);
            else if (std::any_of(files.begin(), files.end(), applies))
                forAny.push_back(&recipe);
        }
        const bool meantForThese = !forAll.empty();
        if (forAll.empty())
            forAll.insert(forAll.end(), forAny.begin(), forAny.end());
        const auto& shown = forAll.empty() ? onRing : forAll;

        // Reduce size: the centre shows how big the files are now.
        uint64_t totalBytes = 0;
        if (ring == Ring::Reduce)
        {
            for (const auto& f : files)
                if (!IsFolder(f))
                    totalBytes += FileSize(f);
            if (totalBytes > 0)
                content.centerText = SizeText(totalBytes);
        }

        std::wstring firstReason;
        bool anyEnabled = false;
        for (const Recipe* recipe : shown)
        {
            if (content.slices.size() == kMaxSlices)
            {
                log::Warn(L"wheel: more than {} recipes fit these files on the {} wheel; '{}' and later ones are not shown",
                          kMaxSlices, RingTitle(ring), recipe->label);
                break;
            }
            // Mixed selections only get recipes every file supports. A slice is also disabled when
            // it would do nothing for every file (to PNG on PNGs).
            std::wstring reason;
            const bool all = std::all_of(files.begin(), files.end(),
                                         [&](const std::wstring& f) { return accepts(*recipe, f, &reason); });
            const bool anyToDo = std::any_of(files.begin(), files.end(),
                                             [&](const std::wstring& f) { return !m_runner->IsNoOp(*recipe, f); });
            if (!all && firstReason.empty())
                firstReason = reason;
            const auto look = SliceLook(*recipe);
            // A slice dimmed for a reason (HEIC without Windows' codec) carries that reason as its detail.
            std::wstring detail = !all && !reason.empty() ? reason : recipe->description.empty() ? recipe->label : recipe->description;
            if (!all && !reason.empty())
                log::Info(L"wheel: '{}' dimmed: {}", recipe->label, reason);
            content.slices.push_back(WheelSlice{ recipe->label, Widen(recipe->id), all && anyToDo, look.icon, look.mirror, std::move(detail) });
            if (ring == Ring::Reduce && totalBytes > 0)
            {
                // Hovered, the centre shows the size it comes out at over the size it has now.
                const int percent = ReducePercent(*recipe);
                if (percent > 0)
                {
                    content.slices.back().headline = L"\u2248 " + SizeText(totalBytes * static_cast<uint64_t>(percent) / 100);
                    content.slices.back().detail = L"was " + SizeText(totalBytes);
                }
            }
            anyEnabled |= all && anyToDo;
        }
        if (!anyEnabled && !firstReason.empty())
        {
            log::Info(L"wheel: nothing applies: {}", firstReason);
            if (ring != Ring::Files)
                content.centerText = NothingHereText(files);
            content.explains = meantForThese;   // e.g. video formats for a video, but no engine
        }
        return content;
    }

    std::vector<WheelRing> AppCore::BuildRings()
    {
        std::vector<WheelRing> rings;
        m_sections.clear();
        // Tab icons (Segoe Fluent Icons / MDL2): Sync, Repair (wrench), BackToWindow (arrows in), Folder.
        constexpr wchar_t kRingIcons[kRingCount] = { 0xE895, 0xE90F, 0xE73F, 0xE8B7 };
        for (int i = 0; i < kRingCount; ++i)
        {
            const auto ring = static_cast<Ring>(i);
            if (!m_features.SectionOn(ring))
                continue;
            m_sections.push_back(ring);
            rings.push_back(WheelRing{ RingTitle(ring), m_settings.keys[i] ? m_settings.keyNames[i] : L"", kRingIcons[i],
                                       ring == Ring::Convert });
        }
        return rings;
    }

    Ring AppCore::SectionAt(int index) const
    {
        return index >= 0 && static_cast<size_t>(index) < m_sections.size() ? m_sections[static_cast<size_t>(index)] : Ring::Convert;
    }

    int AppCore::SectionIndex(Ring ring) const
    {
        const auto it = std::find(m_sections.begin(), m_sections.end(), ring);
        return it == m_sections.end() ? -1 : static_cast<int>(it - m_sections.begin());
    }

    std::array<UINT, kRingCount> AppCore::SectionKeys() const
    {
        std::array<UINT, kRingCount> keys{};
        for (size_t i = 0; i < m_sections.size() && i < keys.size(); ++i)
            keys[i] = m_settings.keys[static_cast<size_t>(m_sections[i])];
        return keys;
    }

    std::wstring AppCore::NothingHereText(const std::vector<std::wstring>& files) const
    {
        bool video = false, audio = false, other = false;
        for (const auto& f : files)
        {
            switch (MediaKindOfExtension(LowerExtension(f)))
            {
            case MediaKind::Video: video = true; break;
            case MediaKind::Audio: audio = true; break;
            default: other = true; break;
            }
        }
        if ((video || audio) && !m_media->Available())
            return L"Media engine missing";
        if (int(video) + int(audio) + int(other) > 1)
            return L"Mixed files";
        if (video)
            return L"Not for videos";
        if (audio)
            return L"Not for audio";
        for (const auto& f : files)   // a HEIC on a PC without Windows' HEIF codec says what to install
            if (auto label = m_codecs->MissingCodecLabel(LowerExtension(f)); !label.empty())
                return label;
        return files.size() == 1 ? L"Not an image" : L"Not all images";
    }

    std::wstring AppCore::Count(size_t n, const wchar_t* noun)
    {
        return n == 1 ? std::format(L"1 {}", noun) : std::format(L"{} {}s", n, noun);
    }

    void AppCore::HandleDrop(std::vector<std::wstring> files, std::wstring actionId)
    {
        log::Info(L"drop: {} file(s), action '{}'", files.size(), actionId.empty() ? L"(none)" : actionId);
        for (const auto& f : files)
            log::Info(L"  {}", f);
        PendingDrop drop{ std::move(files), Narrow(actionId), nullptr, {} };
        // Dragged out of a browser or a mail app: saved now, while the source still holds them.
        TakeDragged(drop);
        m_pendingDrops.push_back(std::move(drop));
        PostRunDrop();
    }

    void AppCore::RunPendingDrop()
    {
        if (m_pendingDrops.empty())
            return;
        auto drop = std::move(m_pendingDrops.front());
        m_pendingDrops.pop_front();

        const Recipe* recipe = m_recipes.Find(drop.recipeId);
        if (!recipe)
        {
            Panel().HideSwitcher();
            return;
        }
        if (drop.virtualDrop && !PrepareDragged(drop, *recipe))
            return;
        if (recipe->IsFileAction())
        {
            const auto& action = recipe->steps[0].action;
            if (action == "file.move")
            {
                Panel().HideSwitcher();   // the folder picker comes first
                StartMove(*recipe, std::move(drop.files), drop.virtualDrop != nullptr);
                return;
            }
            if (action == "file.rename")
            {
                Panel().HideSwitcher();   // the Rename window comes first
                StartRename(*recipe, std::move(drop.files));
                return;
            }
            if (action != "file.duplicate")
            {
                // Copy, Copy path, Terminal: instant, nothing written to disk, so no history.
                const auto r = RunInstant(action, drop.files);
                Panel().ShowResult(r.ok ? TopPanel::Outcome::Success : TopPanel::Outcome::Failure, r.message, {});
                return;
            }
        }
        if (const auto* engine = m_runner->EngineFor(*recipe); engine && engine->NeedsEditor(*recipe))
        {
            // Trim, crop, annotate...: the engine's window asks first, then the batch runs with the
            // user's choices in the recipe's params.
            Panel().HideSwitcher();
            auto run = [this, dragged = drop.virtualDrop](Recipe adjusted, std::vector<std::wstring> files) {
                StartBatch(adjusted, std::move(files), dragged);
            };
            // Edit on a document: its pages are laid out first, as a batch with progress and ×.
            if (auto input = engine->EditorInput(*recipe, drop.files))
            {
                StartBatch(*input, drop.files, drop.virtualDrop, [this, engine, recipe = *recipe, run](const BatchResult& batch) {
                    std::vector<std::wstring> files, made;
                    for (const auto& f : batch.files)
                    {
                        files.push_back(f.source);
                        made.push_back(f.result.ok ? f.result.output : std::wstring());
                    }
                    engine->OpenEditorOn(Window(), recipe, files, made, batch.cancelled, run);
                });
                return;
            }
            engine->OpenEditor(Window(), *recipe, drop.files, run);
            return;
        }
        StartBatch(*recipe, std::move(drop.files), std::move(drop.virtualDrop));
    }

    void AppCore::StartBatch(const Recipe& recipe, std::vector<std::wstring> files, std::shared_ptr<VirtualDrop> dragged,
                             std::function<void(const BatchResult&)> then)
    {
        auto state = std::make_shared<BatchState>();
        state->notify = m_posts;
        state->recipe = recipe;
        if (dragged)
            state->result.savedTo = platform::OutputFolderOf(*dragged);
        state->virtualDrop = std::move(dragged);
        state->result.kind = recipe.IsFileAction() ? BatchKind::Duplicate : recipe.ring == RingId(Ring::Convert) ? BatchKind::Convert : BatchKind::Tools;
        state->result.label = recipe.label;
        state->result.runId = m_history && !then ? m_history->BeginRun(recipe, static_cast<int>(files.size())) : 0;
        state->result.then = std::move(then);
        state->result.token = m_islandBatch = m_nextBatch++;
        state->result.files.resize(files.size());
        state->done.assign(files.size(), 0.0);
        state->remaining = files.size();
        const auto verb = state->result.kind == BatchKind::Convert ? std::format(L"Converting {} to {}", Count(files.size(), L"file"), recipe.label)
                          : state->result.kind == BatchKind::Duplicate ? std::format(L"Duplicating {}", Count(files.size(), L"file"))
                                                                       : std::format(L"{}: {}", recipe.label, Count(files.size(), L"file"));
        // The panel's × stops this batch: the file in progress is abandoned (its staging file
        // deleted) and the rest are skipped. Files already finished stay.
        Panel().ShowProgress(verb, files.size(), [cancel = state->cancel]() mutable { cancel.request_stop(); });
        // Video and audio go through the media queue, one file at a time; images use every worker;
        // shell work and office exports each have an STA thread. A batch action (join, merge, zip) is
        // one job for all files.
        JobQueue& queue = m_lanes->For(m_runner->Lane(recipe));
        if (const auto* engine = m_runner->EngineFor(recipe); engine && engine->IsBatch(recipe))
        {
            state->result.files.resize(1);
            state->result.files[0].source = files.front();
            state->remaining = 1;
            queue.Submit([state, runner = m_runner.get(), history = m_history.get(), files, token = state->result.token](std::stop_token stop) {
                std::stop_callback onShutdown(stop, [&] { state->cancel.request_stop(); });
                const auto progress = [&](double fraction) {
                    const auto at = static_cast<int>(fraction * 1000.0);
                    if (at != state->lastPermille.exchange(at))
                        state->notify.progress(token, at);
                };
                auto result = runner->RunBatch(state->recipe, state->result.runId, files, state->cancel.get_token(), progress);
                if (result.ok)
                    log::Info(L"job: {} file(s) -> {}", files.size(), result.output);
                else
                    log::Warn(L"job: batch of {} {}: {}", files.size(), result.skipped ? L"skipped" : L"failed", result.error);
                if (history)
                    history->FinishRun(state->result.runId);
                auto done = std::make_unique<BatchResult>(std::move(state->result));
                done->files[0].result = std::move(result);
                done->cancelled = state->cancel.stop_requested();
                state->notify.done(std::move(done));
            });
            Panel().ShowProgress(std::format(L"{}: {}", recipe.label, Count(files.size(), L"file")), 1,
                                   [cancel = state->cancel]() mutable { cancel.request_stop(); });
            return;
        }
        for (size_t i = 0; i < files.size(); ++i)
        {
            state->result.files[i].source = files[i];
            queue.Submit([state, runner = m_runner.get(), history = m_history.get(), i, source = files[i], total = files.size(),
                          token = state->result.token](std::stop_token stop) {
                // Shutting down stops the batch the same way the × does.
                std::stop_callback onShutdown(stop, [&] { state->cancel.request_stop(); });
                // Within-file progress (media only): every file's own fraction added up (several run
                // at once on the audio lane), in thousandths of a file, posted when it moves by a
                // tenth of a percent of the batch.
                const auto progress = [&](double fraction) {
                    const auto at = static_cast<int>(state->Progress(i, fraction) * 1000.0);
                    if (at / static_cast<int>(total) != state->lastPermille.exchange(at / static_cast<int>(total)))
                        state->notify.progress(token, at);
                };
                auto result = runner->Run(state->recipe, state->result.runId, source, state->cancel.get_token(), progress);
                if (result.ok)
                    log::Info(L"job: {} -> {}", source, result.output);
                else
                    log::Warn(L"job: {} {}: {}", source, result.skipped ? L"skipped" : L"failed", result.error);
                {
                    std::scoped_lock lock(state->mutex);
                    state->result.files[i].result = std::move(result);
                }
                const double batchDone = state->Progress(i, 1.0);
                const size_t left = state->remaining.fetch_sub(1) - 1;
                if (left > 0)
                    state->notify.progress(token, static_cast<int64_t>(batchDone * 1000));
                else   // last file of the batch
                {
                    if (history)
                        history->FinishRun(state->result.runId);
                    std::unique_ptr<BatchResult> done;
                    {
                        std::scoped_lock lock(state->mutex);
                        state->result.cancelled = state->cancel.stop_requested();
                        done = std::make_unique<BatchResult>(std::move(state->result));
                    }
                    state->notify.done(std::move(done));
                }
            });
        }
        SetTip(std::format(L"" SD_NAME L": {} on {} file(s)...", recipe.label, files.size()));
    }

    void AppCore::StartMove(const Recipe& recipe, std::vector<std::wstring> files, bool dragged)
    {
        std::wstring folder;
        if (!PickFolder(files.size(), folder, L"Move"))
        {
            log::Info(L"move: folder picker cancelled");
            return;
        }
        if (dragged)
        {
            std::wstring error;
            const auto kept = platform::KeepDraggedFiles(files, folder, error);
            if (!kept.empty())
                m_lastOutputs = kept;
            const auto title = kept.size() == files.size() ? std::format(L"Saved {} to {}", Count(kept.size(), L"file"), FolderName(folder))
                                                           : std::format(L"Saved {} of {} to {}", kept.size(), files.size(), FolderName(folder));
            const auto outcome = kept.empty() ? TopPanel::Outcome::Failure : error.empty() ? TopPanel::Outcome::Success : TopPanel::Outcome::Partial;
            Panel().ShowResult(outcome, title, error, kept.empty() ? TopPanel::ResultActions{} : CarryActions(kept));
            return;
        }
        SetTip(std::format(L"" SD_NAME L": moving {} item(s)...", files.size()));
        const uint64_t token = m_islandBatch = m_nextBatch++;
        Panel().ShowProgress(std::format(L"Moving {} to {}", Count(files.size(), L"item"), FolderName(folder)),
                               files.size());
        m_lanes->For(JobLane::Shell).Submit([notify = m_posts, recipe, files = std::move(files), folder,
                                             history = m_history.get(), token, started = std::chrono::steady_clock::now()](std::stop_token) {
            int64_t runId = 0;
            const auto outcomes = MoveToFolder(recipe, files, folder, history, runId);
            auto done = std::make_unique<BatchResult>();
            done->kind = BatchKind::Move;
            done->started = started;
            done->label = FolderName(folder);
            done->runId = runId;
            done->token = token;
            for (const auto& o : outcomes)
            {
                ItemResult r;
                r.ok = o.ok;
                r.skipped = o.skipped;
                r.output = o.destination;
                r.error = o.error;
                done->files.push_back(FileOutcome{ o.source, std::move(r) });
            }
            notify.done(std::move(done));
        });
    }

    void AppCore::StartRename(const Recipe& recipe, std::vector<std::wstring> files)
    {
        AskNewNames(std::move(files), [this, recipe](std::vector<Rename> renames) {
            const uint64_t token = m_islandBatch = m_nextBatch++;
            Panel().ShowProgress(std::format(L"Renaming {}", Count(renames.size(), L"item")), renames.size());
            m_lanes->For(JobLane::Shell).Submit([notify = m_posts, recipe, renames = std::move(renames), history = m_history.get(), token,
                                                 started = std::chrono::steady_clock::now()](std::stop_token) {
                int64_t runId = 0;
                const auto outcomes = RenameItems(recipe, renames, history, runId);
                auto done = std::make_unique<BatchResult>();
                done->kind = BatchKind::Rename;
                done->started = started;
                done->label = recipe.label;
                done->runId = runId;
                done->token = token;
                for (const auto& o : outcomes)
                {
                    ItemResult r;
                    r.ok = o.ok;
                    r.skipped = o.skipped;
                    r.output = o.destination;
                    r.error = o.error;
                    done->files.push_back(FileOutcome{ o.source, std::move(r) });
                }
                notify.done(std::move(done));
            });
        });
    }

    void AppCore::OnBatchDone(std::unique_ptr<BatchResult> batch)
    {
        SetTip(IdleTip());
        // An editor's input is made (Edit's pages laid out): the editor opens on it. A file that
        // failed, or the ×, is reported below as any run's is.
        if (auto then = std::move(batch->then))
        {
            then(*batch);
            if (!batch->cancelled && std::all_of(batch->files.begin(), batch->files.end(), [](const FileOutcome& f) { return f.result.ok; }))
            {
                m_lastOutputs.clear();   // a click on the line shows the documents
                for (const auto& f : batch->files)
                    m_lastOutputs.push_back(f.source);
                if (batch->token == m_islandBatch)
                    Panel().ShowResult(TopPanel::Outcome::Success, batch->files.size() == 1 ? std::format(L"{} is ready to edit", FileName(batch->files[0].source))
                                                                                            : std::format(L"{} ready to edit", Count(batch->files.size(), L"file")),
                                         {});
                return;
            }
        }
        size_t ok = 0, skipped = 0, failed = 0;
        std::vector<std::wstring> outputs;
        std::wstring details;
        for (const auto& f : batch->files)
        {
            if (f.result.ok)
            {
                ++ok;
                if (!f.result.output.empty())   // empty: the result is not a file (Copy text)
                    outputs.push_back(f.result.output);
                details += (f.result.output.empty() ? f.result.message : FileName(f.result.output)) + L"\n";
            }
            else
            {
                ++(f.result.skipped ? skipped : failed);
                details += std::format(L"{}: {}\n", FileName(f.source), f.result.error);
            }
        }
        if (!outputs.empty())
            m_lastOutputs = outputs;

        const size_t total = batch->files.size();
        const bool all = failed == 0 && skipped == 0;
        std::wstring title;
        switch (batch->kind)
        {
        case BatchKind::Convert:
            title = all ? std::format(L"{} converted to {}", Count(ok, L"file"), batch->label)
                        : std::format(L"{} of {} converted to {}", ok, total, batch->label);
            break;
        case BatchKind::Tools:
            title = all ? std::format(L"{}: {} done", batch->label, Count(ok, L"file"))
                        : std::format(L"{}: {} of {} done", batch->label, ok, total);
            break;
        case BatchKind::Duplicate:
            title = all ? std::format(L"Duplicated {}", Count(ok, L"file")) : std::format(L"Duplicated {} of {}", ok, total);
            break;
        case BatchKind::Move:
            title = all ? std::format(L"Moved {} to {}", Count(ok, L"item"), batch->label)
                        : std::format(L"Moved {} of {} to {}", ok, total, batch->label);
            break;
        case BatchKind::Rename:
            title = all ? std::format(L"Renamed {}", Count(ok, L"item")) : std::format(L"Renamed {} of {}", ok, total);
            break;
        }
        // An engine's own line for a single result ("Copied 214 words", "4.2 MB to 1.1 MB").
        if (total == 1 && ok == 1 && !batch->files[0].result.message.empty())
            title = batch->files[0].result.message;
        // One file that could not be converted says which (the brand kit's wording).
        if (total == 1 && ok == 0 && batch->kind == BatchKind::Convert)
            title = std::format(L"Couldn\u2019t convert {}", FileName(batch->files[0].source));
        const bool shownInPanel = batch->token == m_islandBatch;
        if (shownInPanel)
        {
            // The panel: one line on what happened, one on where (or what went wrong first).
            std::wstring sub;
            if (failed || skipped)
            {
                for (const auto& f : batch->files)
                    if (!f.result.ok)
                    {
                        sub = std::format(L"{}: {}", FileName(f.source), f.result.error);
                        break;
                    }
            }
            else if (batch->kind == BatchKind::Move || batch->kind == BatchKind::Rename)
                sub = L"Undo from History in the tray menu";
            else if (!outputs.empty())
                sub = std::format(L"Saved {} \u00b7 Undo from History", SavedWhere(batch->savedTo));
            auto outcome = ok == 0 ? TopPanel::Outcome::Failure : (failed || skipped) ? TopPanel::Outcome::Partial : TopPanel::Outcome::Success;
            if (batch->cancelled)
            {
                // Asked for, so not a failure: say what is left on disk.
                outcome = TopPanel::Outcome::Partial;
                title = ok == 0 ? std::wstring(L"Cancelled") : std::format(L"Cancelled after {} of {}", ok, total);
                sub = ok == 0 ? std::wstring(L"Nothing was saved") : L"Finished files are saved " + SavedWhere(batch->savedTo);
            }
            // Outputs can be carried on from the panel: dragged into an app, floated, copied.
            Panel().ShowResult(outcome, title, sub, outputs.empty() ? TopPanel::ResultActions{} : CarryActions(outputs));
        }
        // A later job owns the panel, or this one took long enough that the user may have looked
        // away: a toast says so (with Open folder and Open), or a balloon where toasts are not
        // available. Windows' own setting for ShiftDrop's notifications (and Do not disturb) applies.
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - batch->started);
        if (toast::ShouldNotify(shownInPanel, took, batch->cancelled))
        {
            if (ok > 0 && m_history)
                details += L"Undo: tray menu > History";
            // The toast in the brand kit's words: what was made and where, a long single job's
            // size and time, or what went wrong with the one file.
            toast::Content content{ title, details, outputs };
            if (ok == 0 && !batch->files.empty())
            {
                content.text = total == 1 ? batch->files[0].result.error : details;
                content.failed = true;
            }
            else if (!failed && !skipped && outputs.size() == 1 && total == 1)
            {
                const auto& out = outputs.front();
                const auto kind = MediaKindOfExtension(LowerExtension(out));
                content.title = kind == MediaKind::Video ? L"Your video is ready" : kind == MediaKind::Audio ? L"Your audio is ready" : L"Your file is ready";
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(out, ec);
                content.text = ec ? std::format(L"{} \u00b7 took {}", FileName(out), DurationText(took.count()))
                                  : std::format(L"{} \u00b7 {} \u00b7 took {}", FileName(out), SizeText(bytes), DurationText(took.count()));
            }
            else if (!failed && !skipped && !outputs.empty())
            {
                std::vector<std::wstring> names;
                for (const auto& out : outputs)
                    names.push_back(FileName(out));
                content.text = toast::Summary(names, SavedWhere(batch->savedTo));
            }
            Notify(content, title, details, failed > 0);
        }
        log::Info(L"batch (run {}): {} ok, {} skipped, {} failed, {:.1f} s", batch->runId, ok, skipped, failed, took.count() / 1000.0);
        HistoryChanged();
    }

    std::wstring AppCore::SavedWhere(const std::wstring& savedTo) const
    {
        const bool subfolder = m_preferences.naming == OutputNaming::Subfolder;
        if (savedTo.empty())
            return subfolder ? std::format(L"in a \u201c{}\u201d folder next to the originals", kOutputSubfolder) : L"next to the originals";
        return subfolder ? std::format(L"to {}\\{}", FolderName(savedTo), kOutputSubfolder) : std::format(L"to {}", FolderName(savedTo));
    }

    SettingsTree AppCore::BuildSettingsTree() const
    {
        SettingsTree tree;
        struct Kind
        {
            const wchar_t* title;
            const wchar_t* sample;   // a name its slices apply to (by extension; the file need not exist)
        };
        static constexpr Kind kKinds[] = {
            { L"Photos", L"x.jpg" },          { L"Video", L"x.mp4" },          { L"Audio", L"x.mp3" },
            { L"PDF", L"x.pdf" },             { L"Documents", L"x.docx" },     { L"Spreadsheets", L"x.xlsx" },
            { L"Subtitles", L"x.srt" },       { L"Archives", L"x.zip" },
        };
        for (int i = 0; i < kRingCount; ++i)
        {
            const auto ring = static_cast<Ring>(i);
            SettingsTree::Section section{ ring, RingTitle(ring), {} };
            std::vector<SettingsTree::Group> groups;
            const auto groupFor = [&](const std::wstring& title) -> SettingsTree::Group& {
                for (auto& g : groups)
                    if (g.title == title)
                        return g;
                return groups.emplace_back(SettingsTree::Group{ title, {} });
            };
            for (const auto& recipe : m_recipes.All())
            {
                if (recipe.ring != RingId(ring))
                    continue;
                std::vector<bool> applies;
                for (const auto& k : kKinds)
                    applies.push_back(m_runner->Applies(recipe, k.sample));
                std::wstring title = L"Other";
                if (recipe.IsFileAction() || std::all_of(applies.begin(), applies.begin() + 4, [](bool b) { return b; }))
                    title = L"Any file";
                else if (applies[1] && applies[2])
                    title = L"Video and audio";
                else
                    for (size_t k = 0; k < applies.size(); ++k)
                        if (applies[k])
                        {
                            title = kKinds[k].title;
                            break;
                        }
                groupFor(title).slices.push_back(SettingsTree::Slice{ recipe.id, recipe.label, recipe.description, SliceLook(recipe).icon });
            }
            section.groups = std::move(groups);
            tree.sections.push_back(std::move(section));
        }
        return tree;
    }
}
