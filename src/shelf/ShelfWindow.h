#pragma once
#include "DropTarget.h"
#include "EditorFrame.h"
#include "Island.h"
#include "JobQueue.h"
#include "PanelWindow.h"
#include "Settings.h"
#include "Theme.h"
#include "shelf/ShelfGeometry.h"
#include "shelf/ShelfStore.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <oleidl.h>
#include <wil/resource.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sd
{
    // The Float shelf: a small always-on-top panel that holds files until you drag them somewhere.
    //
    // Files arrive from the Float slice on the File-actions wheel, from a job's result in the top
    // panel, or by dropping them on the shelf itself (from Explorer, the desktop or a browser). Each
    // shows its thumbnail and name; drag one, a selection or all of them out into any app. Drop it
    // near a screen edge and it pins there, folding into a slim tab until the mouse (or a drag) comes
    // back. It stays on screen while it is switched on, empty or not (an empty shelf is a drop
    // target); its close button and the tray's "Show Float shelf" switch it off and on
    // (shelf::Visibility). It remembers its files, its place and whether it is on across restarts
    // (shelf.json next to settings.ini), and drops files that disappear.
    //
    // Its title is a drop-down: Pinned (items pinned from the shelf or from the list, kept across
    // restarts) and Recent conversions (the latest outputs in History, HistoryStore::RecentOutputs).
    // Their items are dragged out, opened and shown in their folder like the shelf's; × takes one off
    // its list only (never the file, never its History entry).
    //
    // Like the wheel and the top panel it is a layered window drawn with Direct2D (Canvas): pixels
    // with alpha 0 let clicks through, so the folded tab takes no more room than it shows. Unlike
    // them it can be activated by a click, for the keyboard (arrows, Delete, Ctrl+A, Ctrl+C, Enter).
    // Thumbnails, existence checks and clipboard pictures are made on its own worker thread.
    //
    // Created, used and destroyed on the UI thread, before OleUninitialize.
    class Shelf final : private PanelWindow, private IDropSink
    {
    public:
        Shelf(HINSTANCE instance, std::wstring storePath);
        ~Shelf();
        Shelf(const Shelf&) = delete;
        Shelf& operator=(const Shelf&) = delete;

        // Registers the "file.float" action and loads the saved shelf (shown if it was on).
        bool Create();
        void SetAppearance(const Appearance& appearance);

        // Puts the files at the top of the shelf and shows it (switching it on if it was off).
        void Add(const std::vector<std::wstring>& files);
        // The tray's "Show Float shelf" (ticked while it is on). On, it opens where it was, empty or
        // not; off, it hides and keeps its files. Saved, so it lasts across restarts.
        bool IsOn() const { return m_shown.On(); }
        void SwitchOn(bool on);

        // Convert-and-carry for a finished job's outputs in the top panel: drag them out, put them on
        // the shelf, copy them. The actions do nothing once the shelf is gone.
        Island::ResultActions CarryActions(std::vector<std::wstring> outputs);

        // Where Recent conversions come from: called on the shelf's worker thread with how many it
        // wants, newest first (the app reads History). Set once, after Create().
        using RecentSource = std::function<std::vector<std::wstring>(size_t limit)>;
        void SetRecentSource(RecentSource source) { m_recentSource = std::move(source); }

        // Puts the files on the clipboard; a single image also as a picture, a moment later.
        // Returns the line to show ("Copied ...").
        std::wstring Copy(const std::vector<std::wstring>& files);

    private:
        friend struct ShelfPictures;   // the tests of how it looks set its state and draw it
        // IDropSink, from the app's drop target (DropTarget.h; OLE, UI thread). A drop only puts the
        // files on the shelf: copy, never move, and no wheel.
        bool OnDragEnter(const std::vector<std::wstring>& files, POINT pt) override;
        DWORD OnDragOver(POINT pt, DWORD allowed) override;
        void OnDragLeave() override;
        void OnDrop(const std::vector<std::wstring>& files, POINT pt) override;
        const wchar_t* DropLabel() const override { return L"Add to the Float shelf"; }

        struct Item
        {
            std::wstring path;
            std::wstring name, detail;
            bool folder = false;
            bool requested = false;        // a thumbnail is on its way (or arrived)
            theme::Pixels thumb;           // CPU copy, so a lost device can rebuild the bitmap
            Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
            unsigned bitmapGeneration = 0;
        };
        struct ThumbResult;
        struct CheckResult;
        struct ClipboardJob;
        struct KeepJob;
        struct RecentResult;

        // What the list shows: the shelf's items, or (the header's drop-down) the Pinned items and the
        // Recent conversions under their headings. A row of the list is an Entry; in the shelf's own
        // list entry i is item i.
        enum class List { Shelf, Pinned, Recent };
        struct Entry
        {
            List list = List::Shelf;
            size_t index = 0;
            bool label = false;   // the heading over `list`'s items
        };
        std::vector<Entry> Entries() const;
        shelf::ListShape Shape(const std::vector<Entry>& entries) const;
        shelf::Layout CurrentLayout() const;
        float DropDownWidth() const;   // the header's drop-down button, from the title's start
        std::vector<Item>& ItemsOf(List list);
        const std::vector<Item>& ItemsOf(List list) const;
        const Item* ItemAt(const std::vector<Entry>& entries, size_t entry) const;
        bool IsPinned(const std::wstring& path) const;
        void SetPinned(const std::wstring& path, bool pin);
        void RunButton(shelf::Part part, size_t entry);   // a row's pin, Open, Show in folder or ×
        void ToggleDropDown();
        void RefreshRecent();
        void OnRecent(std::unique_ptr<RecentResult> result);

        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT Handle(UINT msg, WPARAM wParam, LPARAM lParam);

        // Items and saving.
        void Restore();
        void Save() const;
        void RememberPlace();          // the user finished moving or pinning it: keep where it is now
        HMONITOR SavedMonitor() const; // the monitor m_place goes back to (or the nearest one)
        void RemoveAt(std::vector<size_t> indices);
        void Clear();
        std::vector<std::wstring> PathsOf(const std::vector<size_t>& indices) const;
        void RequestThumbnails();
        void CheckFiles();
        // Always on top, from start to end, full-screen apps included: back above any other app's
        // window that has covered it (another always-on-top window, or one that raised itself). Not
        // while a drag is under way: the wheel and the top panel sit above it then.
        void StayOnTop();
        static void CALLBACK OnForeground(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time);
        void OnThumb(std::unique_ptr<ThumbResult> result);
        void OnCheck(std::unique_ptr<CheckResult> result);
        void OnKeep(std::unique_ptr<KeepJob> job);
        void ShowNote(std::wstring note);

        // Showing, hiding, folding.
        void Show(bool peek);
        void Hide();
        void UseMonitor(HMONITOR monitor);
        void Refresh();                         // monitor work area, DPI scale and theme
        shelf::Box Expanded() const;            // the open panel at rest
        shelf::Box Shown() const;               // what is drawn now (folding, sliding, appearing)
        shelf::Box Content() const;             // where the open panel's content is drawn now
        void Appearing(float& dx, float& dy) const;   // offset while showing or hiding
        bool Folded() const { return m_edge != shelf::Edge::None && m_open < 0.98f; }
        void WantOpen(bool open);
        void ScheduleFold(UINT delayMs);
        void Animate();
        void OnFrame();

        // Mouse and keyboard.
        POINT ToScreen(LPARAM lParam) const;
        shelf::Hit HitAt(POINT screen) const;
        void OnMouseMove(POINT pt);
        void OnButtonDown(POINT pt, WPARAM keys);
        void OnButtonUp(POINT pt, WPARAM keys);
        void OnDoubleClick(POINT pt);
        void OnContextMenu(POINT pt, bool fromKeyboard);
        void OnKey(UINT vk);
        void OnWheel(int delta);
        void StartDragOut(const std::vector<std::wstring>& files);
        void EndMove();
        void TogglePin();
        void Press(shelf::Part part);           // a header button, by click or keyboard
        void MoveButtonFocus(bool back);        // Tab and Shift+Tab: the list, then the header buttons
        void Open(const std::vector<std::wstring>& files);
        void MoveFocus(int delta, bool extend);
        void ScrollIntoView(size_t index);

        // Drawing.
        bool EnsureTextFormats();
        using PanelWindow::Text;
        void Text(const std::wstring& text, IDWriteTextFormat* format, const shelf::Box& box, const D2D1_COLOR_F& color, float alpha = 1.f);
        void Glyph(wchar_t glyph, IDWriteTextFormat* format, const shelf::Box& box, const D2D1_COLOR_F& color, float alpha = 1.f);
        // The shared control kit's icon and push buttons (EditorFrame.h), drawn at the shelf's scale.
        ControlKit::ControlState StateOf(shelf::Part part, bool focused) const;
        void IconButton(const shelf::Box& box, wchar_t glyph, ControlKit::ControlState state);
        void PushButton(const shelf::Box& box, const std::wstring& text, ControlKit::ControlState state);
        void DrawThumb(Item& item, const shelf::Box& box, float alpha);
        void DrawPanel(const shelf::Layout& layout, float alpha);
        void DrawDropZone(const shelf::Box& box, float alpha);
        void DrawTab(const shelf::Box& tab, float alpha);
        void Measure();     // the window's place and size, around what is shown
        void DrawShelf();   // between Canvas::Begin and End
        void Render();
        void PlaceTips(const shelf::Layout* layout);   // the header buttons' tooltips follow them

        HINSTANCE m_instance;
        std::wstring m_storePath;
        Appearance m_appearance;
        std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);   // carry actions check it

        wil::unique_hwnd m_hwnd;
        Microsoft::WRL::ComPtr<IDropTarget> m_dropTarget;
        bool m_registered = false;
        HWND m_tips = nullptr;   // tooltips for the header buttons; owned by m_hwnd, destroyed with it
        HWINEVENTHOOK m_foregroundHook = nullptr;   // another app came forward: StayOnTop
        Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_dashes;   // the empty shelf's drop outline
        ControlKit m_kit;                                     // its buttons; on m_rt while drawing
        Microsoft::WRL::ComPtr<IDWriteTextFormat> m_titleFont, m_nameFont, m_detailFont, m_iconFont, m_countFont, m_footerFont,
            m_hintFont, m_badgeFont;

        // Content.
        shelf::Visibility m_shown;   // switched on (on screen) or off
        std::vector<Item> m_items;   // newest first
        std::vector<Item> m_pinned, m_recent;   // the drop-down's lists, newest first
        std::vector<std::wstring> m_hidden;     // recent conversions taken off its list
        bool m_dropDown = false;                // the list shows the drop-down's lists
        int m_rowButton = -1;                   // Left and Right: the focused row's button (shelf::kRowButtons), or -1
        RecentSource m_recentSource;
        bool m_recentBusy = false, m_recentAgain = false;
        shelf::Selection m_selection;
        size_t m_focus = 0;          // the keyboard's current item
        unsigned m_thumbPx = 0;      // thumbnail size requested, in pixels
        bool m_checking = false;     // an existence check is running
        std::wstring m_note;         // shown in the footer for a moment ("Copied")
        ULONGLONG m_noteUntil = 0;

        // Place.
        HMONITOR m_monitor = nullptr;
        shelf::Box m_work, m_screen;   // the monitor's work area and whole area, pixels
        shelf::Metrics m_metrics{ 1.f };
        theme::Palette m_palette{};
        shelf::Edge m_edge = shelf::Edge::Right;
        float m_x = 0.f, m_y = 0.f;    // the open panel's top-left corner at rest
        bool m_placed = false;         // m_x/m_y mean something (saved, or shown before)
        std::optional<shelf::Place> m_place;   // where the user left it (saved); none until first shown
        std::wstring m_device;         // m_monitor's device name
        POINT m_origin{};              // window position, pixels
        SIZE m_size{};

        // Animation.
        bool m_visible = false, m_hiding = false, m_motion = true;
        FrameClock m_frames;
        float m_presence = 0.f;        // 0 hidden .. 1 shown
        float m_open = 1.f;            // 0 folded into the tab .. 1 open
        bool m_wantOpen = true;
        float m_h = 0.f;               // panel height, easing toward the content's
        float m_slideX = 0.f, m_slideY = 0.f;   // snapping to an edge glides there
        float m_scroll = 0.f, m_scrollTarget = 0.f;

        // Interaction.
        shelf::Hit m_hover, m_press;
        bool m_pressed = false, m_moving = false, m_tracking = false, m_mouseInside = false;
        bool m_active = false;         // has the keyboard
        shelf::Part m_keyPart = shelf::Part::None;   // Tab focus: None = the list, else a header button
        bool m_menu = false;           // a context menu is open
        bool m_dropHover = false;      // files are being dragged over the shelf
        bool m_draggingOut = false;    // our own drag: never accept it back
        POINT m_pressPt{};
        float m_grabX = 0.f, m_grabY = 0.f;   // where in the panel the move started

        std::unique_ptr<JobQueue> m_worker;   // last: stopped and joined first
    };
}
