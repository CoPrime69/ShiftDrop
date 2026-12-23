#include "AppCore.h"
#include "FormatText.h"
#include "TestUtil.h"
#include "Utf.h"
#include "platform/Editors.h"

#include <algorithm>
#include <condition_variable>
#include <future>
#include <mutex>

using namespace sd;
using namespace sd::test;

// What goes on the wheel for the files in hand, what a drop runs and what a finished batch says and
// records (AppCore.h), the same on every platform. Feature modules add slices of their own on Windows,
// so these look for the slices they mean rather than count them.
namespace
{
    // The top panel, as a list of what it was told.
    struct FakePanel : TopPanel
    {
        struct Result
        {
            Outcome outcome;
            std::wstring title, subtitle;
            size_t files;   // that its actions carry
        };
        void HideSwitcher() override { ++hidden; }
        void ShowProgress(const std::wstring& title, size_t, std::function<void()> onCancel) override
        {
            progress.push_back(title);
            cancel = std::move(onCancel);
        }
        void SetProgress(double) override {}   // the app's own handler calls it, with what BatchPosts posted
        void ShowResult(Outcome outcome, const std::wstring& title, const std::wstring& subtitle, ResultActions actions) override
        {
            results.push_back({ outcome, title, subtitle, actions.files });
        }
        int hidden = 0;
        std::vector<std::wstring> progress;
        std::vector<Result> results;
        std::function<void()> cancel;
    };

    // An app with no windows: its media engine is missing, and what it is asked to do is written down.
    struct Core : AppCore
    {
        explicit Core(const TempDir& dir)
        {
            m_recipes.Load(m_registry, dir / L"recipes");
            m_codecs = std::make_shared<const ImageCodecs>();
            m_history = OpenStore(dir);
            m_media = std::make_shared<const FfmpegEngine>(std::wstring());
            m_runner = std::make_unique<PipelineRunner>(m_codecs, m_history.get(), m_media);
            m_lanes = std::make_unique<JobLanes>(2);
            m_posts.progress = [posted = posted](uint64_t token, int64_t permille) {
                std::scoped_lock lock(posted->mutex);
                posted->progress.emplace_back(token, permille);
            };
            m_posts.done = [posted = posted](std::unique_ptr<BatchResult> done) {
                std::scoped_lock lock(posted->mutex);
                posted->done.push_back(std::move(done));
                posted->more.notify_one();
            };
        }

        // The next finished batch, as it reaches the UI thread; null when none comes.
        std::unique_ptr<BatchResult> NextDone()
        {
            std::unique_lock lock(posted->mutex);
            if (!posted->more.wait_for(lock, std::chrono::seconds(30), [&] { return !posted->done.empty(); }))
                return nullptr;
            auto done = std::move(posted->done.front());
            posted->done.pop_front();
            return done;
        }
        void Drop(std::vector<std::wstring> files, std::wstring action)
        {
            HandleDrop(std::move(files), std::move(action));
            RunPendingDrop();
        }

        TopPanel& Panel() override { return panel; }
        HWND Window() const override { return nullptr; }
        void PostRunDrop() override { ++runDrops; }
        void SetTip(const std::wstring& tip) override { tips.push_back(tip); }
        std::wstring IdleTip() const override { return L"idle"; }
        void Notify(const toast::Content& content, const std::wstring&, const std::wstring& details, bool warning) override
        {
            toasts.push_back(content);
            balloon = details;
            warned = warning;
        }
        void HistoryChanged() override { ++historyChanges; }
        TopPanel::ResultActions CarryActions(const std::vector<std::wstring>& outputs) override
        {
            TopPanel::ResultActions actions{};
            actions.files = outputs.size();
            return actions;
        }
        bool PickFolder(size_t, std::wstring& folder, std::wstring_view) override
        {
            ++folderAsked;
            folder = pick;
            return !pick.empty();
        }
        FileActionResult RunInstant(std::string_view action, const std::vector<std::wstring>&) override
        {
            return { true, L"did " + Widen(std::string(action)) };
        }
        void AskNewNames(std::vector<std::wstring> files, std::function<void(std::vector<Rename>)> done) override
        {
            toRename = std::move(files);
            rename = std::move(done);
        }
        void TakeDragged(PendingDrop& drop) override
        {
            if (dragged)   // never looked into: only that there is one
                drop.virtualDrop = std::shared_ptr<VirtualDrop>(std::shared_ptr<void>(), reinterpret_cast<VirtualDrop*>(this));
        }
        bool PrepareDragged(PendingDrop&, const Recipe&) override
        {
            ++prepared;
            return false;   // the user picked no folder for them
        }

        struct Posted
        {
            std::mutex mutex;
            std::condition_variable more;
            std::deque<std::unique_ptr<BatchResult>> done;
            std::vector<std::pair<uint64_t, int64_t>> progress;
        };
        std::shared_ptr<Posted> posted = std::make_shared<Posted>();
        FakePanel panel;
        int runDrops = 0, historyChanges = 0, folderAsked = 0, prepared = 0;
        std::vector<std::wstring> tips, toRename;
        std::function<void(std::vector<Rename>)> rename;
        std::vector<toast::Content> toasts;
        std::wstring balloon;      // the last notification's details, for where there are no toasts
        bool warned = false, dragged = false;
        std::wstring pick;   // the folder the user picks; empty: cancels

        using AppCore::HandleDrop;
        using AppCore::m_history;
        using AppCore::m_lanes;
        using AppCore::m_lastOutputs;
        using AppCore::m_preferences;
        using AppCore::OnBatchDone;
        using AppCore::RunPendingDrop;
        using AppCore::StartBatch;
        using AppCore::m_recipes;
        using AppCore::BuildRings;
        using AppCore::BuildSettingsTree;
        using AppCore::ContentFor;
        using AppCore::m_features;
        using AppCore::m_settings;
        using AppCore::SectionAt;
        using AppCore::SectionIndex;
        using AppCore::SectionKeys;
    };

    const WheelSlice* Find(const WheelContent& content, std::wstring_view id)
    {
        const auto it = std::find_if(content.slices.begin(), content.slices.end(), [&](const WheelSlice& s) { return s.actionId == id; });
        return it == content.slices.end() ? nullptr : &*it;
    }

    bool AnyEnabled(const WheelContent& content)
    {
        return std::any_of(content.slices.begin(), content.slices.end(), [](const WheelSlice& s) { return s.enabled; });
    }

    std::vector<std::wstring> Titles(const std::vector<WheelRing>& rings)
    {
        std::vector<std::wstring> titles;
        for (const auto& r : rings)
            titles.push_back(r.title);
        return titles;
    }
}

TEST(AppCore, APhotoGetsThePictureFormats)
{
    TempDir dir;
    const Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto content = core.ContentFor({ png }, Ring::Convert);
    EXPECT_EQ(content.centerText, L"1 file");
    EXPECT_FALSE(content.explains);

    const auto* jpg = Find(content, L"to-jpg");
    ASSERT_NE(jpg, nullptr);
    EXPECT_TRUE(jpg->enabled);
    EXPECT_EQ(jpg->label, L"JPG");
    EXPECT_EQ(jpg->detail, L"JPEG, quality 92");
    EXPECT_EQ(jpg->icon, 0) << "a format is its name alone";
    // To PNG on a PNG would do nothing: there, but not to be dropped on.
    const auto* same = Find(content, L"to-png");
    ASSERT_NE(same, nullptr);
    EXPECT_FALSE(same->enabled);
    EXPECT_EQ(Find(content, L"to-mp4"), nullptr) << "video formats are for videos";
    EXPECT_EQ(Find(content, L"rotate-right"), nullptr) << "that is on Tools";

    // With a JPG beside it there is something to do.
    const auto other = dir / L"other.jpg";
    WriteText(other, "x");
    const auto two = core.ContentFor({ png, other }, Ring::Convert);
    EXPECT_EQ(two.centerText, L"2 files");
    ASSERT_NE(Find(two, L"to-png"), nullptr);
    EXPECT_TRUE(Find(two, L"to-png")->enabled);
}

TEST(AppCore, ToolsHaveTheirIcons)
{
    TempDir dir;
    const Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto content = core.ContentFor({ png }, Ring::Tools);
    const auto* right = Find(content, L"rotate-right");
    const auto* left = Find(content, L"rotate-left");
    ASSERT_NE(right, nullptr);
    ASSERT_NE(left, nullptr);
    EXPECT_NE(right->icon, 0);
    EXPECT_EQ(left->icon, right->icon);
    EXPECT_FALSE(right->mirrorIcon);
    EXPECT_TRUE(left->mirrorIcon) << "the same glyph the other way round";
}

TEST(AppCore, AToolThatIsAWindowIsDimmedWhereThereIsNone)
{
    TempDir dir;
    const Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto content = core.ContentFor({ png }, Ring::Tools);
    // Frame is its window: a system without the picture editor (these tests, on Linux) dims it and says why.
    const auto* frame = Find(content, L"add-background");
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->enabled, platform::HasPictureEditor());
    if (!platform::HasPictureEditor())
    {
        EXPECT_EQ(frame->detail, L"the picture editor is not available in this build");
    }
    // Rotate needs no window.
    ASSERT_NE(Find(content, L"rotate-right"), nullptr);
    EXPECT_TRUE(Find(content, L"rotate-right")->enabled);
}

TEST(AppCore, WhatSettingsTurnedOffIsNotThere)
{
    TempDir dir;
    Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    ASSERT_NE(Find(core.ContentFor({ png }, Ring::Convert), L"to-tiff"), nullptr);
    core.m_features.off.insert("to-tiff");
    const auto content = core.ContentFor({ png }, Ring::Convert);
    EXPECT_EQ(Find(content, L"to-tiff"), nullptr);
    EXPECT_NE(Find(content, L"to-jpg"), nullptr);
}

TEST(AppCore, TheSectionsThatAreOnInOrder)
{
    TempDir dir;
    Core core(dir);
    core.m_settings.keys = { VK_SHIFT, 0, 0, VK_CONTROL };
    core.m_settings.keyNames = { L"Shift", L"off", L"off", L"Ctrl" };
    auto rings = core.BuildRings();
    EXPECT_EQ(Titles(rings), (std::vector<std::wstring>{ L"Convert", L"Tools", L"Reduce size", L"File actions" }));
    EXPECT_EQ(rings[0].key, L"Shift");
    EXPECT_EQ(rings[1].key, L"") << "no key opens it";
    EXPECT_EQ(rings[3].key, L"Ctrl");
    EXPECT_TRUE(rings[0].fallThrough);
    EXPECT_FALSE(rings[3].fallThrough);

    // Tools off: the rest move up, each with its own key.
    core.m_features.sections[static_cast<size_t>(Ring::Tools)] = false;
    rings = core.BuildRings();
    EXPECT_EQ(Titles(rings), (std::vector<std::wstring>{ L"Convert", L"Reduce size", L"File actions" }));
    EXPECT_EQ(core.SectionAt(1), Ring::Reduce);
    EXPECT_EQ(core.SectionIndex(Ring::Files), 2);
    EXPECT_EQ(core.SectionIndex(Ring::Tools), -1);
    EXPECT_EQ(core.SectionKeys(), (std::array<UINT, kRingCount>{ VK_SHIFT, 0, VK_CONTROL, 0 }));
    // Out of range is Convert, never past the end.
    EXPECT_EQ(core.SectionAt(-1), Ring::Convert);
    EXPECT_EQ(core.SectionAt(9), Ring::Convert);
}

TEST(AppCore, AVideoWithNoMediaEngineSaysSo)
{
    TempDir dir;
    const Core core(dir);
    const auto video = dir / L"clip.mov";
    WriteText(video, "x");
    const auto content = core.ContentFor({ video }, Ring::Convert);
    ASSERT_NE(Find(content, L"to-mp4"), nullptr) << "its formats are shown";
    EXPECT_FALSE(AnyEnabled(content));
    EXPECT_EQ(content.centerText, L"Media engine missing");
    EXPECT_TRUE(content.explains) << "the wheel opens, so the reason is seen";
    EXPECT_EQ(Find(content, L"to-jpg"), nullptr);
}

TEST(AppCore, FilesNothingOnTheWheelIsFor)
{
    TempDir dir;
    const Core core(dir);
    const auto a = dir / L"a.nothing", b = dir / L"b.nothing", photo = dir / L"photo.png";
    WriteText(a, "x");
    WriteText(b, "x");
    ASSERT_TRUE(SUCCEEDED(WritePng(photo, 8, 8)));
    // Every slice, dimmed, so the wheel still says what it does. (On Reduce size: Convert has slices on
    // Windows that would take any file, to pack it.)
    const auto one = core.ContentFor({ a }, Ring::Reduce);
    EXPECT_NE(Find(one, L"reduce-image-50"), nullptr);
    EXPECT_NE(Find(one, L"reduce-media-50"), nullptr);
    EXPECT_FALSE(AnyEnabled(one));
    EXPECT_FALSE(one.explains);
    EXPECT_EQ(one.centerText, L"Not an image");
    EXPECT_EQ(core.ContentFor({ a, b }, Ring::Reduce).centerText, L"Not all images");
    // One of them is a photo: the photo's slices alone, dimmed, as they can't take both.
    const auto mixed = core.ContentFor({ photo, a }, Ring::Reduce);
    EXPECT_NE(Find(mixed, L"reduce-image-50"), nullptr);
    EXPECT_EQ(Find(mixed, L"reduce-media-50"), nullptr);
    EXPECT_FALSE(AnyEnabled(mixed));
    EXPECT_EQ(mixed.centerText, L"Not all images");
}

TEST(AppCore, ReduceSizeSaysHowBigAndHowBigAfter)
{
    TempDir dir;
    const Core core(dir);
    const auto a = dir / L"a.jpg", b = dir / L"b.jpg";
    WriteText(a, std::string(600'000, 'x'));
    WriteText(b, std::string(400'000, 'x'));
    const auto content = core.ContentFor({ a, b }, Ring::Reduce);
    EXPECT_EQ(content.centerText, SizeText(1'000'000));
    ASSERT_FALSE(content.slices.empty());
    size_t withSize = 0;
    for (const auto& s : content.slices)
        if (!s.headline.empty())
        {
            ++withSize;
            EXPECT_EQ(s.headline.substr(0, 2), L"≈ ") << Narrow(s.headline);
            EXPECT_EQ(s.detail, L"was " + SizeText(1'000'000));
        }
    EXPECT_GT(withSize, 0u);
    const auto half = std::find_if(content.slices.begin(), content.slices.end(), [](const WheelSlice& s) { return s.headline == L"≈ " + SizeText(500'000); });
    EXPECT_NE(half, content.slices.end()) << "one of them halves it";
}

TEST(AppCore, AFolderHasNoSizeOfItsOwn)
{
    TempDir dir;
    const Core core(dir);
    const auto folder = dir / L"folder";
    std::filesystem::create_directories(std::filesystem::path(folder));
    EXPECT_EQ(core.ContentFor({ folder }, Ring::Files).centerText, L"1 file");
    const auto photo = dir / L"a.jpg";
    WriteText(photo, std::string(1000, 'x'));
    const auto content = core.ContentFor({ photo, folder }, Ring::Reduce);
    ASSERT_FALSE(content.slices.empty());
    EXPECT_EQ(content.slices[0].detail, L"was " + SizeText(1000)) << "only the photo is counted";
}

// What Settings lists: every section, the kinds of file its slices are for, and each slice once.
TEST(AppCore, TheSettingsWindowsTree)
{
    TempDir dir;
    const Core core(dir);
    const auto tree = core.BuildSettingsTree();
    ASSERT_EQ(tree.sections.size(), static_cast<size_t>(kRingCount));
    const auto groupOf = [&](Ring ring, std::string_view id) {
        std::wstring group;
        int times = 0;
        for (const auto& g : tree.Find(ring)->groups)
            for (const auto& s : g.slices)
                if (s.id == id)
                {
                    group = g.title;
                    ++times;
                }
        EXPECT_EQ(times, 1) << std::string(id);
        return group;
    };
    EXPECT_EQ(groupOf(Ring::Convert, "to-jpg"), L"Photos");
    EXPECT_EQ(groupOf(Ring::Convert, "to-mp4"), L"Video");
    EXPECT_EQ(groupOf(Ring::Convert, "to-mp3"), L"Video and audio");
    EXPECT_EQ(groupOf(Ring::Reduce, "reduce-image-50"), L"Photos");
    EXPECT_EQ(groupOf(Ring::Files, "copy"), L"Any file");
}

// ---- Drops and batches ------------------------------------------------------------------------------

namespace
{
    // A batch as the workers hand it over, for what is said about it.
    std::unique_ptr<BatchResult> Finished(BatchKind kind, const std::wstring& label, std::vector<FileOutcome> files)
    {
        auto batch = std::make_unique<BatchResult>();
        batch->kind = kind;
        batch->label = label;
        batch->files = std::move(files);
        return batch;   // token 0: no batch was started, so it is the one the panel shows
    }
    FileOutcome Ok(const std::wstring& source, const std::wstring& output)
    {
        FileOutcome f{ source, {} };
        f.result.ok = true;
        f.result.output = output;
        return f;
    }
    FileOutcome Failed(const std::wstring& source, const std::wstring& error, bool skipped = false)
    {
        FileOutcome f{ source, {} };
        f.result.error = error;
        f.result.skipped = skipped;
        return f;
    }
}

TEST(AppCore, ADropIsConvertedAndRecorded)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.png", b = dir / L"b.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 8, 8)));
    ASSERT_TRUE(SUCCEEDED(WritePng(b, 8, 8)));

    // Inside the drop nothing runs: the drag's source is waiting. The app's loop runs it.
    core.HandleDrop({ a, b }, L"to-jpg");
    EXPECT_EQ(core.runDrops, 1);
    EXPECT_TRUE(core.panel.progress.empty());
    core.RunPendingDrop();
    EXPECT_EQ(core.panel.progress, (std::vector<std::wstring>{ L"Converting 2 files to JPG" }));
    EXPECT_TRUE(core.panel.cancel) << "its \u00d7 stops it";

    EXPECT_EQ(core.tips, (std::vector<std::wstring>{ L"ShiftDrop: JPG on 2 file(s)..." }));

    auto done = core.NextDone();
    ASSERT_TRUE(done);
    const auto runId = done->runId;
    {
        // The first file to finish moved the bar, for this batch.
        std::scoped_lock lock(core.posted->mutex);
        ASSERT_FALSE(core.posted->progress.empty());
        for (const auto& [token, permille] : core.posted->progress)
            EXPECT_EQ(token, done->token);
        EXPECT_EQ(core.posted->progress.back().second, 1000);
    }
    core.OnBatchDone(std::move(done));
    ASSERT_EQ(core.panel.results.size(), 1u);
    const auto& result = core.panel.results[0];
    EXPECT_EQ(result.outcome, TopPanel::Outcome::Success);
    EXPECT_EQ(result.title, L"2 files converted to JPG");
    EXPECT_EQ(result.subtitle, L"Saved next to the originals \u00b7 Undo from History");
    EXPECT_EQ(result.files, 2u);
    EXPECT_EQ(core.m_lastOutputs.size(), 2u);
    EXPECT_EQ(core.tips.back(), L"idle");
    EXPECT_EQ(core.historyChanges, 1);
    EXPECT_TRUE(core.toasts.empty()) << "quick, and the panel showed it";

    // History has one run with both files, so Undo can put it all back.
    const auto runs = core.m_history->RecentRuns(10);
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs[0].id, runId);
    EXPECT_EQ(runs[0].recipeId, "to-jpg");
    EXPECT_EQ(runs[0].recipeLabel, L"JPG");
    EXPECT_EQ(runs[0].items, 2);
    EXPECT_EQ(runs[0].done, 2);
    EXPECT_EQ(runs[0].status, "done");
    const auto items = core.m_history->Items(runId);
    ASSERT_EQ(items.size(), 2u);
    for (const auto& item : items)
    {
        EXPECT_EQ(item.status, "done");
        EXPECT_TRUE(PathExists(item.output)) << Narrow(item.output);
        EXPECT_NE(std::find(core.m_lastOutputs.begin(), core.m_lastOutputs.end(), item.output), core.m_lastOutputs.end());
    }
}

TEST(AppCore, WhatFailedIsSaidAndRecorded)
{
    TempDir dir;
    Core core(dir);
    const auto good = dir / L"good.png", bad = dir / L"bad.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(good, 8, 8)));
    WriteText(bad, "not a picture");
    core.Drop({ good, bad }, L"to-jpg");
    auto done = core.NextDone();
    ASSERT_TRUE(done);
    const auto runId = done->runId;
    core.OnBatchDone(std::move(done));
    ASSERT_EQ(core.panel.results.size(), 1u);
    EXPECT_EQ(core.panel.results[0].outcome, TopPanel::Outcome::Partial);
    EXPECT_EQ(core.panel.results[0].title, L"1 of 2 converted to JPG");
    EXPECT_EQ(core.panel.results[0].subtitle.substr(0, 9), L"bad.png: ") << Narrow(core.panel.results[0].subtitle);
    EXPECT_EQ(core.m_lastOutputs.size(), 1u);
    const auto runs = core.m_history->RecentRuns(10);
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs[0].items, 2);
    EXPECT_EQ(runs[0].done, 1);
    EXPECT_EQ(core.m_history->Items(runId).size(), 2u);

    // Alone, it is named.
    core.Drop({ bad }, L"to-jpg");
    done = core.NextDone();
    ASSERT_TRUE(done);
    core.OnBatchDone(std::move(done));
    EXPECT_EQ(core.panel.results.back().outcome, TopPanel::Outcome::Failure);
    EXPECT_EQ(core.panel.results.back().title, L"Couldn\u2019t convert bad.png");
    EXPECT_EQ(core.m_lastOutputs.size(), 1u) << "what was made last is still what a click shows";
}

// The panel belongs to the latest batch; one that ends behind it says so in a notification.
TEST(AppCore, ABatchBehindAnotherNotifies)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.png", b = dir / L"b.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 8, 8)));
    ASSERT_TRUE(SUCCEEDED(WritePng(b, 8, 8)));
    core.Drop({ a }, L"to-jpg");
    auto first = core.NextDone();
    ASSERT_TRUE(first);
    core.Drop({ b }, L"to-webp");
    auto second = core.NextDone();
    ASSERT_TRUE(second);
    core.OnBatchDone(std::move(first));
    EXPECT_TRUE(core.panel.results.empty());
    ASSERT_EQ(core.toasts.size(), 1u);
    EXPECT_EQ(core.toasts[0].title, L"Your file is ready");
    EXPECT_FALSE(core.toasts[0].failed);
    EXPECT_EQ(core.toasts[0].outputs.size(), 1u);
    core.OnBatchDone(std::move(second));
    ASSERT_EQ(core.panel.results.size(), 1u);
    EXPECT_EQ(core.toasts.size(), 1u);
}

TEST(AppCore, HowEachKindOfBatchIsCalled)
{
    TempDir dir;
    Core core(dir);
    const auto title = [&](std::unique_ptr<BatchResult> batch) {
        core.OnBatchDone(std::move(batch));
        return core.panel.results.back().title;
    };
    const auto a = dir / L"a.png", b = dir / L"b.png", c = dir / L"c.png";
    EXPECT_EQ(title(Finished(BatchKind::Tools, L"Flip", { Ok(a, b) })), L"Flip: 1 file done");
    EXPECT_EQ(title(Finished(BatchKind::Tools, L"Flip", { Ok(a, b), Failed(c, L"x") })), L"Flip: 1 of 2 done");
    EXPECT_EQ(title(Finished(BatchKind::Duplicate, L"Duplicate", { Ok(a, b), Ok(b, c) })), L"Duplicated 2 files");
    EXPECT_EQ(title(Finished(BatchKind::Move, L"Desktop", { Ok(a, b) })), L"Moved 1 item to Desktop");
    EXPECT_EQ(core.panel.results.back().subtitle, L"Undo from History in the tray menu");
    EXPECT_EQ(title(Finished(BatchKind::Move, L"Desktop", { Ok(a, b), Failed(b, L"already there", true) })), L"Moved 1 of 2 to Desktop");
    EXPECT_EQ(title(Finished(BatchKind::Rename, L"Rename", { Ok(a, b) })), L"Renamed 1 item");

    // An engine's own line wins for a single file.
    auto own = Finished(BatchKind::Tools, L"Copy text", { Ok(a, {}) });
    own->files[0].result.message = L"Copied 214 words";
    EXPECT_EQ(title(std::move(own)), L"Copied 214 words");

    // Outputs in a subfolder of their own say so.
    core.m_preferences.naming = OutputNaming::Subfolder;
    title(Finished(BatchKind::Convert, L"JPG", { Ok(a, b) }));
    EXPECT_EQ(core.panel.results.back().subtitle.substr(0, 10), L"Saved in a") << Narrow(core.panel.results.back().subtitle);

    // Files dragged out of an app have their outputs in a folder of the user's.
    core.m_preferences.naming = OutputNaming::Parentheses;
    auto saved = Finished(BatchKind::Convert, L"JPG", { Ok(a, b) });
    saved->savedTo = dir / L"Pictures";
    title(std::move(saved));
    EXPECT_EQ(core.panel.results.back().subtitle, L"Saved to Pictures \u00b7 Undo from History");
}

// The panel's \u00d7, before the workers get to it: every file is skipped and nothing is made.
TEST(AppCore, TheCrossStopsTheBatch)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.png", b = dir / L"b.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 8, 8)));
    ASSERT_TRUE(SUCCEEDED(WritePng(b, 8, 8)));
    std::promise<void> go;
    const auto wait = go.get_future().share();
    for (int i = 0; i < 2; ++i)   // both workers are busy
        core.m_lanes->For(JobLane::Pool).Submit([wait](std::stop_token) { wait.wait(); });
    core.Drop({ a, b }, L"to-jpg");
    ASSERT_TRUE(core.panel.cancel);
    core.panel.cancel();
    go.set_value();
    auto done = core.NextDone();
    ASSERT_TRUE(done);
    EXPECT_TRUE(done->cancelled);
    core.OnBatchDone(std::move(done));
    ASSERT_EQ(core.panel.results.size(), 1u);
    EXPECT_EQ(core.panel.results[0].title, L"Cancelled");
    EXPECT_TRUE(core.m_lastOutputs.empty());
    EXPECT_EQ(CountFiles(dir, L".jpg"), 0u);
}

// What an editor opens on is made by a batch first (its pages laid out): the editor gets it, the panel
// says it is ready, and History doesn't keep it.
TEST(AppCore, ABatchForAnEditor)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.png", bad = dir / L"bad.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 8, 8)));
    WriteText(bad, "not a picture");
    const auto* recipe = core.m_recipes.Find("to-jpg");
    ASSERT_NE(recipe, nullptr);
    int opened = 0;
    const auto then = [&](const BatchResult& batch) { opened += static_cast<int>(batch.files.size()); };
    core.StartBatch(*recipe, { a }, nullptr, then);
    auto done = core.NextDone();
    ASSERT_TRUE(done);
    EXPECT_EQ(done->runId, 0);
    core.OnBatchDone(std::move(done));
    EXPECT_EQ(opened, 1);
    ASSERT_EQ(core.panel.results.size(), 1u);
    EXPECT_EQ(core.panel.results[0].title, L"a.png is ready to edit");
    EXPECT_EQ(core.m_lastOutputs, (std::vector<std::wstring>{ a })) << "a click shows the document";

    // One that failed is also reported as any run's is.
    core.StartBatch(*recipe, { bad }, nullptr, then);
    done = core.NextDone();
    ASSERT_TRUE(done);
    core.OnBatchDone(std::move(done));
    EXPECT_EQ(opened, 2);
    EXPECT_EQ(core.panel.results.back().outcome, TopPanel::Outcome::Failure);
    EXPECT_TRUE(core.m_history->RecentRuns(10).empty());
}

TEST(AppCore, CancelledIsNotAFailure)
{
    TempDir dir;
    Core core(dir);
    auto none = Finished(BatchKind::Convert, L"JPG", { Failed(dir / L"a.png", L"cancelled", true) });
    none->cancelled = true;
    core.OnBatchDone(std::move(none));
    EXPECT_EQ(core.panel.results.back().outcome, TopPanel::Outcome::Partial);
    EXPECT_EQ(core.panel.results.back().title, L"Cancelled");
    EXPECT_EQ(core.panel.results.back().subtitle, L"Nothing was saved");
    auto some = Finished(BatchKind::Convert, L"JPG", { Ok(dir / L"a.png", dir / L"a.jpg"), Failed(dir / L"b.png", L"cancelled", true) });
    some->cancelled = true;
    core.OnBatchDone(std::move(some));
    EXPECT_EQ(core.panel.results.back().title, L"Cancelled after 1 of 2");
    EXPECT_EQ(core.panel.results.back().subtitle, L"Finished files are saved next to the originals");
}

TEST(AppCore, ALongJobAlsoNotifies)
{
    TempDir dir;
    Core core(dir);
    auto batch = Finished(BatchKind::Convert, L"JPG", { Failed(dir / L"a.png", L"the disk is full") });
    batch->started -= std::chrono::minutes(2);
    core.OnBatchDone(std::move(batch));
    EXPECT_EQ(core.panel.results.size(), 1u);
    ASSERT_EQ(core.toasts.size(), 1u);
    EXPECT_TRUE(core.toasts[0].failed);
    EXPECT_EQ(core.toasts[0].text, L"the disk is full");
    EXPECT_TRUE(core.warned);

    // Several outputs are summed up; without toasts, the details say how to undo.
    const std::vector<FileOutcome> made = { Ok(dir / L"a.png", dir / L"a.jpg"), Ok(dir / L"b.png", dir / L"b.jpg"), Ok(dir / L"c.png", dir / L"c.jpg") };
    batch = Finished(BatchKind::Convert, L"JPG", made);
    batch->started -= std::chrono::minutes(2);
    core.OnBatchDone(std::move(batch));
    ASSERT_EQ(core.toasts.size(), 2u);
    EXPECT_FALSE(core.toasts[1].failed);
    EXPECT_FALSE(core.warned);
    EXPECT_EQ(core.toasts[1].text, toast::Summary({ L"a.jpg", L"b.jpg", L"c.jpg" }, L"next to the originals"));
    EXPECT_EQ(core.balloon, L"a.jpg\nb.jpg\nc.jpg\nUndo: tray menu > History");
}

TEST(AppCore, FileActionsGoToTheirWindows)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.txt";
    WriteText(a, "x");
    // Copy: at once, with nothing in History.
    core.Drop({ a }, L"copy");
    ASSERT_EQ(core.panel.results.size(), 1u);
    EXPECT_EQ(core.panel.results[0].title, L"did file.copy");
    // Move asks for a folder; cancelled, nothing happens.
    core.Drop({ a }, L"move");
    EXPECT_EQ(core.folderAsked, 1);
    EXPECT_TRUE(core.panel.progress.empty());
    // Rename asks for the names; until they come, nothing happens.
    core.Drop({ a }, L"rename");
    EXPECT_EQ(core.toRename, (std::vector<std::wstring>{ a }));
    EXPECT_TRUE(core.panel.progress.empty());
    EXPECT_EQ(core.panel.hidden, 2) << "the panel makes way for both windows";
    // A slice that is gone: the panel goes too.
    core.Drop({ a }, L"no-such-slice");
    EXPECT_EQ(core.panel.hidden, 3);
    EXPECT_TRUE(core.m_history->RecentRuns(10).empty());
    EXPECT_TRUE(PathExists(a));
}

// Once the folder or the names are there, the work is a batch like any other. (What it does to the
// files is FileMove's, and is tested there.)
TEST(AppCore, MoveRenameAndDuplicateAreBatches)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.txt", b = dir / L"b.txt", c = dir / L"c.txt";
    for (const auto& path : { a, b, c })
        WriteText(path, "x");
    core.pick = dir / L"Pictures";
    std::filesystem::create_directories(std::filesystem::path(core.pick));
    core.Drop({ a }, L"move");
    EXPECT_EQ(core.panel.progress.back(), L"Moving 1 item to Pictures");
    auto done = core.NextDone();
    ASSERT_TRUE(done);
    EXPECT_EQ(done->kind, BatchKind::Move);
    EXPECT_EQ(done->label, L"Pictures");
    ASSERT_EQ(done->files.size(), 1u);
    EXPECT_EQ(done->files[0].source, a);

    core.Drop({ b }, L"rename");
    ASSERT_TRUE(core.rename);
    core.rename({ Rename{ b, dir / L"renamed.txt" } });
    EXPECT_EQ(core.panel.progress.back(), L"Renaming 1 item");
    done = core.NextDone();
    ASSERT_TRUE(done);
    EXPECT_EQ(done->kind, BatchKind::Rename);
    ASSERT_EQ(done->files.size(), 1u);
    EXPECT_EQ(done->files[0].source, b);

    core.Drop({ c }, L"duplicate");
    EXPECT_EQ(core.panel.progress.back(), L"Duplicating 1 file");
    done = core.NextDone();
    ASSERT_TRUE(done);
    EXPECT_EQ(done->kind, BatchKind::Duplicate);
    EXPECT_TRUE(done->files[0].result.ok) << Narrow(done->files[0].result.error);
}

TEST(AppCore, DraggedFilesThatWereNotTakenRunNothing)
{
    TempDir dir;
    Core core(dir);
    const auto a = dir / L"a.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(a, 8, 8)));
    core.dragged = true;
    core.Drop({ a }, L"to-jpg");
    EXPECT_EQ(core.prepared, 1);
    EXPECT_TRUE(core.panel.progress.empty());
    EXPECT_TRUE(core.m_history->RecentRuns(10).empty());
}
