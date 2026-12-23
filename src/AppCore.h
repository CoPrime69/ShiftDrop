#pragma once
#include "Action.h"
#include "Features.h"
#include "FileActionResult.h"
#include "FileMove.h"
#include "HistoryStore.h"
#include "ImageRecipe.h"
#include "JobQueue.h"
#include "Media.h"
#include "PipelineRunner.h"
#include "RecipeStore.h"
#include "Settings.h"
#include "TopPanel.h"
#include "WheelContents.h"
#include "WheelTypes.h"
#include "platform/WinTypes.h"
#include "toast/ToastXml.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sd
{
    // A slice's icon (a Segoe Fluent Icons / MDL2 code point). Single-step conversions show only
    // their format name, which says it best; everything else gets an icon above its label.
    struct Look
    {
        wchar_t icon = 0;
        bool mirror = false;
    };
    Look SliceLook(const Recipe& recipe);

    class VirtualDrop;

    // What a finished batch is called in its notification.
    enum class BatchKind { Convert, Tools, Duplicate, Move, Rename };

    struct FileOutcome
    {
        std::wstring source;
        ItemResult result;
    };

    struct BatchResult
    {
        BatchKind kind = BatchKind::Convert;
        std::wstring label;    // recipe label, or the destination folder's name for a move
        std::wstring savedTo;  // files dragged out of an app: the folder the outputs went to
        int64_t runId = 0;     // history run (0 when history is unavailable)
        uint64_t token = 0;    // which batch, so its progress and result reach the top panel
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();   // a long one also gets a toast
        bool cancelled = false;
        std::vector<FileOutcome> files;
        // A batch that makes an editor's input (IEngine::EditorInput): called with this batch when it
        // ends, before (and, once every file is done, instead of) its result.
        std::function<void(const BatchResult&)> then;
    };

    // How a job reaches the UI thread. Called on worker threads, until the job queues are joined.
    struct BatchPosts
    {
        std::function<void(uint64_t token, int64_t permille)> progress;   // thousandths of a file, for the top panel
        std::function<void(std::unique_ptr<BatchResult> done)> done;   // for OnBatchDone
    };

    struct PendingDrop
    {
        std::vector<std::wstring> files;
        std::string recipeId;
        std::shared_ptr<VirtualDrop> virtualDrop;   // files dragged out of a browser or a mail app
        std::wstring error;                         // why none of them could be saved
    };

    // The app's logic, the same on every platform: what goes on the wheel for the files in hand, what a
    // drop runs, and what is said when it is done. Each platform's App (Windows' is in main.cpp) is one
    // of these, with its own windows around it. UI thread only.
    class AppCore
    {
    protected:
        AppCore() = default;
        ~AppCore() = default;   // an App is never deleted through this
        AppCore(const AppCore&) = delete;
        AppCore& operator=(const AppCore&) = delete;

        // The slices of section `ring` for these files, and what the wheel's centre says.
        WheelContent ContentFor(const std::vector<std::wstring>& files, Ring ring) const;
        // The wheel's centre when none of its slices can take the dragged files.
        std::wstring NothingHereText(const std::vector<std::wstring>& files) const;

        // The wheel's sections that are on, in scroll order; m_sections[i] is what ring i of the
        // overlay and the top panel shows.
        std::vector<WheelRing> BuildRings();
        Ring SectionAt(int index) const;
        // Where a section sits on the wheel, or -1 when it is turned off.
        int SectionIndex(Ring ring) const;
        // The wheel keys by place on the wheel, for the click-mode wheel (KeyboardController).
        std::array<UINT, kRingCount> SectionKeys() const;
        // Every slice, by section and by the kind of file it is for, for the Settings window.
        SettingsTree BuildSettingsTree() const;

        // Called from inside OLE's IDropTarget::Drop, while Explorer's drag loop waits for us. Queue the
        // work and return at once; RunPendingDrop() does it a moment later.
        void HandleDrop(std::vector<std::wstring> files, std::wstring actionId);
        void RunPendingDrop();
        // `dragged`: the files were dragged out of an app and saved in its drop folder, which the
        // batch keeps until its last file is done.
        // `then`: the batch makes an editor's input (BatchResult::then); History does not keep it.
        void StartBatch(const Recipe& recipe, std::vector<std::wstring> files, std::shared_ptr<VirtualDrop> dragged = nullptr,
                        std::function<void(const BatchResult&)> then = {});
        // `dragged`: files dragged out of an app and saved in a drop folder. They are kept in the folder
        // picked: a new file there, with no history entry (there is no original place to move back to).
        void StartMove(const Recipe& recipe, std::vector<std::wstring> files, bool dragged = false);
        // The Rename window asks for the names; they are then given on the shell thread, as one undoable
        // history run.
        void StartRename(const Recipe& recipe, std::vector<std::wstring> files);
        // A job is over: the panel's result, a notification when it took long, and History.
        void OnBatchDone(std::unique_ptr<BatchResult> batch);
        // Where outputs went, for the result's second line: "next to the originals", "to Desktop".
        std::wstring SavedWhere(const std::wstring& savedTo) const;
        // "1 file", "3 files".
        static std::wstring Count(size_t n, const wchar_t* noun);

        // ---- What the platform's app does ------------------------------------------------------------

        virtual TopPanel& Panel() = 0;
        virtual HWND Window() const = 0;   // owns the engines' windows; null where there are none
        virtual void PostRunDrop() = 0;    // calls RunPendingDrop soon, from the app's own loop
        virtual void SetTip(const std::wstring& tip) = 0;   // the tray icon's
        virtual std::wstring IdleTip() const = 0;           // its tip while nothing runs
        // A finished job's toast, or where toasts can't be shown, its title and details another way.
        virtual void Notify(const toast::Content& content, const std::wstring& title, const std::wstring& details, bool warning) = 0;
        virtual void HistoryChanged() = 0;   // an open History window shows the new run
        // What the panel's result offers to do with its outputs (none: nothing).
        virtual TopPanel::ResultActions CarryActions(const std::vector<std::wstring>& outputs) = 0;
        // FileMove.h's PickDestinationFolder: false when the user cancels.
        virtual bool PickFolder(size_t itemCount, std::wstring& folder, std::wstring_view verb) = 0;
        // Copy, Copy path, Terminal...: at once, with the line to show.
        virtual FileActionResult RunInstant(std::string_view action, const std::vector<std::wstring>& files) = 0;
        // The Rename window: `done` gets the new names, unless the user cancels.
        virtual void AskNewNames(std::vector<std::wstring> files, std::function<void(std::vector<Rename> renames)> done) = 0;
        // Files dragged out of an app (platform/DraggedFiles.h): TakeDragged saves them inside the drop,
        // PrepareDragged readies them for the slice (false when there is nothing to run).
        virtual void TakeDragged(PendingDrop&) {}
        virtual bool PrepareDragged(PendingDrop&, const Recipe&) { return true; }

        BatchPosts m_posts;                  // set before the first drop
        Settings m_settings;
        Preferences m_preferences;           // the Settings window's choices besides the slices
        Features m_features;                 // what Settings turned off
        std::vector<Ring> m_sections;        // the sections on the wheel, in order (BuildRings)
        // Members are destroyed in reverse order: the job queues (declared after the runner and the
        // history they use) go first, so no worker outlives what it points at.
        ActionRegistry m_registry;
        RecipeStore m_recipes;
        std::shared_ptr<const ImageCodecs> m_codecs;
        std::unique_ptr<HistoryStore> m_history;
        std::shared_ptr<const FfmpegEngine> m_media;
        std::unique_ptr<PipelineRunner> m_runner;
        std::unique_ptr<JobLanes> m_lanes;
        uint64_t m_nextBatch = 1;
        uint64_t m_islandBatch = 0;          // the batch whose progress the top panel shows
        std::deque<PendingDrop> m_pendingDrops;
        std::vector<std::wstring> m_lastOutputs;
    };
}
