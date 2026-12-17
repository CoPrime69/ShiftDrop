#pragma once
#include "FileActionResult.h"
#include "JobQueue.h"
#include "Painter.h"
#include "Palette.h"
#include "Settings.h"
#include "TopPanel.h"
#include "platform/WinTypes.h"
#include "shelf/ShelfDrawing.h"
#include "shelf/ShelfGeometry.h"
#include "shelf/ShelfStore.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace sd
{
    // The Float shelf's logic, the same on every platform: what it holds and keeps between runs, its lists,
    // what its buttons, keys and menu do, what is selected, and how far it has folded, slid or faded. Each
    // platform's shelf (Windows': ShelfWindow.h) is one of these, with its window around it.
    //
    // Files arrive from the Float slice on the File-actions wheel, from a job's result in the top
    // panel, or by dropping them on the shelf itself. It stays on screen while it is switched on, empty or
    // not; its close button and the tray's "Show Float shelf" switch it off and on (shelf::Visibility). It
    // remembers its files, its place and whether it is on across restarts (shelf.json next to
    // settings.ini), and drops files that disappear.
    //
    // UI thread only, but for what is marked as the worker's.
    class ShelfCore
    {
    public:
        // Puts the files at the top of the shelf and shows it (switching it on if it was off).
        void Add(const std::vector<std::wstring>& files);
        // The Float slice: the same, with the line to show.
        FileActionResult Float(const std::vector<std::wstring>& files);
        // The tray's "Show Float shelf" (ticked while it is on). On, it opens where it was, empty or
        // not; off, it hides and keeps its files. Saved, so it lasts across restarts.
        bool IsOn() const { return m_shown.On(); }
        void SwitchOn(bool on);

        // Convert-and-carry for a finished job's outputs in the top panel: drag them out, put them on
        // the shelf, copy them. The actions do nothing once the shelf is gone.
        TopPanel::ResultActions CarryActions(std::vector<std::wstring> outputs);

        // Where Recent conversions come from: called on the shelf's worker thread with how many it
        // wants, newest first (the app reads History). Set once, after Create().
        using RecentSource = std::function<std::vector<std::wstring>(size_t limit)>;
        void SetRecentSource(RecentSource source) { m_recentSource = std::move(source); }

        // Puts the files on the clipboard; a single image also as a picture, a moment later.
        // Returns the line to show ("Copied ...").
        std::wstring Copy(const std::vector<std::wstring>& files);

    protected:
        // `pins`: the desktop lets it sit at the screen's edge. Where it can't (Wayland), it floats, has no
        // pin button, and isn't opened with nothing on it when the app starts.
        explicit ShelfCore(std::wstring storePath, bool pins = true) : m_storePath(std::move(storePath)), m_pins(pins) {}
        // The platform's shelf ends the worker first (m_worker): it calls what that one does.
        ~ShelfCore() = default;
        ShelfCore(const ShelfCore&) = delete;
        ShelfCore& operator=(const ShelfCore&) = delete;

        using Item = shelf::Item;
        using List = shelf::List;
        using Entry = shelf::Entry;

        // ---- What the platform's shelf does ------------------------------------------------------------

        virtual bool Ready() const = 0;          // the window could be made
        virtual Painter& Paint() = 0;            // what it is measured and drawn with
        // Its place on the screen, its scale and its colours, as they are now: m_work, m_metrics, m_palette,
        // m_controls, m_motion, m_h when it has none, and m_x and m_y unless it is placed.
        virtual void Refresh() = 0;
        virtual void Appear() = 0;               // the window comes on screen, without taking the keyboard
        virtual void Leave() = 0;                // Hide() began: Advance() sees it out
        // Something changed: draws it now, and goes on as time goes by until nothing moves (Advance).
        virtual void Animate() = 0;
        virtual void StayOnTop() {}              // above the other windows again
        virtual void FoldLater(unsigned ms) { (void)ms; }   // folds it then, unless the mouse is on it
        virtual void Post(std::function<void()> run) = 0;   // the worker: runs it on the UI thread
        struct FileLook
        {
            bool exists = true;                  // false only when it is definitely gone
            bool folder = false;
            unsigned long long size = 0;
            theme::Pixels pixels;                // its thumbnail, or icon; empty when there is none
        };
        // The worker: what is at `path`, with its thumbnail at most `px` pixels on its longer side.
        virtual FileLook LookAt(const std::wstring& path, unsigned px, std::stop_token stop) const = 0;
        // The worker. Only a definite "not there"; an unplugged network drive or a locked file keeps it.
        virtual bool IsGone(const std::wstring& path) const = 0;
        // As the top panel's Open: the file, the first of a few, or the folder of many (shelf::ChooseOpen).
        virtual void Open(const std::vector<std::wstring>& files) = 0;
        virtual void ShowInFolder(const std::vector<std::wstring>& files) = 0;
        virtual void DragOut(const std::vector<std::wstring>& files) = 0;   // from the top panel's result
        virtual bool ToClipboard(const std::vector<std::wstring>& files) = 0;
        // The picture follows the file a moment later (decoding can take a while for a big photo), unless
        // something else was copied by then.
        virtual void PictureToClipboard(const std::wstring& file) = 0;

        // ---- For the platform's shelf ------------------------------------------------------------------

        void Restore();                          // once its window is made: the saved shelf, shown if it was on
        void Save() const;
        void RememberPlace();                    // the user finished moving or pinning it: keep where it is now
        void CheckFiles();                       // drops what was moved or deleted; every few seconds while shown
        void RequestThumbnails();
        void ShowNote(std::wstring note);
        // `ms` went by. False once nothing moves any more: it is settled, or gone (m_visible).
        bool Advance(float ms);
        void Draw();                             // with Paint(), in the screen's pixels

        // The list, and where everything is.
        std::vector<Entry> Entries() const;
        shelf::ListShape Shape(const std::vector<Entry>& entries);
        shelf::Layout CurrentLayout();
        const Item* ItemAt(const std::vector<Entry>& entries, size_t entry) const;
        shelf::Box Expanded() const;             // the open panel at rest
        shelf::Box Shown() const;                // what is drawn now (folding, sliding, appearing)
        shelf::Box Content() const;              // where the open panel's content is drawn now
        bool Folded() const { return m_edge != shelf::Edge::None && m_open < 0.98f; }
        void WantOpen(bool open);
        static constexpr unsigned kFoldMs = 450;   // after the mouse leaves
        void ScheduleFold(unsigned delayMs);

        // The mouse, the keyboard and a drag over it.
        shelf::Hit HitAt(float x, float y);
        void PointerLeft();
        void Click(const shelf::Hit& hit, bool ctrl, bool shift);
        void RunButton(shelf::Part part, size_t entry);   // a row's pin, Open, Show in folder or ×
        std::vector<std::wstring> Dragged() const;        // what a drag of the pressed row or the handle carries
        void Scroll(float rows);                          // up
        void OnKey(UINT vk, bool ctrl, bool shift);
        void FilesOver(bool over);                        // files are being dragged over it
        std::wstring Tip(shelf::Part part) const;         // a button's tooltip; a row's are the hovered one's

        // Its menu, for a row or for the shelf itself.
        struct MenuEntry
        {
            UINT id = 0;                         // 0: a line between two groups
            std::wstring text;                   // "&" before the letter that picks it, its key after a tab
            bool enabled = true;
        };
        struct Menu
        {
            shelf::Hit hit;
            std::vector<size_t> targets;         // the shelf's items it is for
            std::vector<std::wstring> files;
            std::vector<MenuEntry> entries;
        };
        Menu MenuFor(shelf::Hit hit);            // Hit{}: the shelf's own
        shelf::Hit KeyHit() const;               // what the keyboard's menu key is for
        shelf::Box KeySpot(shelf::Hit hit);      // and the place that menu hangs from
        void RunMenu(const Menu& menu, UINT id);

        std::wstring m_storePath;
        const bool m_pins;
        Appearance m_appearance;

        // Content.
        shelf::Visibility m_shown;   // switched on (on screen) or off
        std::vector<Item> m_items;   // newest first
        std::vector<Item> m_pinned, m_recent;   // the drop-down's lists, newest first
        std::vector<std::wstring> m_hidden;     // recent conversions taken off its list
        bool m_dropDown = false;                // the list shows the drop-down's lists
        int m_rowButton = -1;                   // Left and Right: the focused row's button (shelf::kRowButtons), or -1
        shelf::Selection m_selection;
        size_t m_focus = 0;          // the keyboard's current item
        unsigned m_thumbPx = 0;      // thumbnail size requested, in pixels
        std::wstring m_note;         // shown in the footer for a moment ("Copied")

        // Place.
        shelf::Box m_work;             // the screen's work area, pixels
        shelf::Metrics m_metrics{ 1.f };
        theme::Palette m_palette{};
        theme::EditorPalette m_controls{};   // its buttons' colours
        shelf::Edge m_edge = shelf::Edge::Right;
        float m_x = 0.f, m_y = 0.f;    // the open panel's top-left corner at rest
        bool m_placed = false;         // m_x/m_y mean something (saved, or shown before)
        std::optional<shelf::Place> m_place;   // where the user left it (saved); none until first shown
        std::wstring m_device;         // the screen's name

        // Animation.
        bool m_visible = false, m_hiding = false, m_motion = true;
        float m_presence = 0.f;        // 0 hidden .. 1 shown
        float m_open = 1.f;            // 0 folded into the tab .. 1 open
        bool m_wantOpen = true;
        float m_h = 0.f;               // panel height, easing toward the content's
        float m_slideX = 0.f, m_slideY = 0.f;   // snapping to an edge glides there
        float m_scroll = 0.f, m_scrollTarget = 0.f;

        // Interaction.
        shelf::Hit m_hover, m_press;
        bool m_pressed = false, m_moving = false, m_mouseInside = false;
        bool m_active = false;         // has the keyboard
        shelf::Part m_keyPart = shelf::Part::None;   // Tab focus: None = the list, else a header button
        bool m_menu = false;           // a context menu is open
        bool m_dropHover = false;      // files are being dragged over the shelf

        std::unique_ptr<JobQueue> m_worker;   // thumbnails, existence checks and clipboard pictures

    private:
        std::vector<Item>& ItemsOf(List list);
        const std::vector<Item>& ItemsOf(List list) const;
        bool IsPinned(const std::wstring& path) const;
        void SetPinned(const std::wstring& path, bool pin);
        void ToggleDropDown();
        void RefreshRecent();
        void OnRecent(std::vector<std::wstring> outputs);
        void RemoveAt(std::vector<size_t> indices);
        void Clear();
        std::vector<std::wstring> PathsOf(const std::vector<size_t>& indices) const;
        void OnThumb(const std::wstring& path, FileLook look);
        void OnCheck(const std::vector<std::wstring>& goneFiles);
        void Show(bool peek);
        void Hide();
        void Appearing(float& dx, float& dy) const;   // offset while showing or hiding
        void TogglePin();
        void Press(shelf::Part part);           // a header button, by click or keyboard
        void MoveButtonFocus(bool back);        // Tab and Shift+Tab: the list, then the header buttons
        void MoveFocus(int delta, bool extend);
        void ScrollIntoView(size_t index);

        std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);   // carry actions check it
        RecentSource m_recentSource;
        bool m_recentBusy = false, m_recentAgain = false;
        bool m_checking = false;     // an existence check is running
        uint64_t m_noteUntil = 0;
    };
}
