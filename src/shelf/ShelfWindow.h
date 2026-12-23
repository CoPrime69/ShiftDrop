#pragma once
#include "DropTarget.h"
#include "PanelWindow.h"
#include "Settings.h"
#include "Theme.h"
#include "platform/win/D2DPainter.h"
#include "shelf/ShelfCore.h"

#include <windows.h>
#include <oleidl.h>
#include <wil/resource.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace sd
{
    // The Float shelf's window (what it holds and does is ShelfCore's): a small always-on-top panel that
    // holds files until you drag them somewhere.
    //
    // Files can be dropped on it from Explorer, the desktop or a browser, and dragged out of it, one, a
    // selection or all of them, into any app. Drop it near a screen edge and it pins there, folding into a
    // slim tab until the mouse (or a drag) comes back.
    //
    // Like the wheel and the top panel it is a layered window drawn with Direct2D (Canvas): pixels
    // with alpha 0 let clicks through, so the folded tab takes no more room than it shows. Unlike
    // them it can be activated by a click, for the keyboard (arrows, Delete, Ctrl+A, Ctrl+C, Enter).
    // Thumbnails, existence checks and clipboard pictures are made on its own worker thread.
    //
    // Created, used and destroyed on the UI thread, before OleUninitialize.
    class Shelf final : private PanelWindow, public ShelfCore, private IDropSink
    {
    public:
        Shelf(HINSTANCE instance, std::wstring storePath);
        ~Shelf();

        // Registers the "file.float" action and loads the saved shelf (shown if it was on).
        bool Create();
        void SetAppearance(const Appearance& appearance);

    private:
        friend struct ShelfPictures;   // the tests of how it looks set its state and draw it

        // IDropSink, from the app's drop target (DropTarget.h; OLE, UI thread). A drop only puts the
        // files on the shelf: copy, never move, and no wheel.
        bool OnDragEnter(const std::vector<std::wstring>& files, POINT pt) override;
        DWORD OnDragOver(POINT pt, DWORD allowed) override;
        void OnDragLeave() override;
        void OnDrop(const std::vector<std::wstring>& files, POINT pt) override;
        const wchar_t* DropLabel() const override { return L"Add to the Float shelf"; }

        // ShelfCore's.
        bool Ready() const override { return m_hwnd && m_painter; }
        Painter& Paint() override { return *m_painter; }
        void Refresh() override;                // monitor work area, DPI scale and theme
        void Appear() override;
        void Leave() override;
        void Animate() override;
        // Always on top, from start to end, full-screen apps included: back above any other app's
        // window that has covered it (another always-on-top window, or one that raised itself). Not
        // while a drag is under way: the wheel and the top panel sit above it then.
        void StayOnTop() override;
        void FoldLater(unsigned ms) override;
        void Post(std::function<void()> run) override;
        FileLook LookAt(const std::wstring& path, unsigned px, std::stop_token stop) const override;
        bool IsGone(const std::wstring& path) const override;
        void Open(const std::vector<std::wstring>& files) override;
        void ShowInFolder(const std::vector<std::wstring>& files) override;
        void DragOut(const std::vector<std::wstring>& files) override;
        bool ToClipboard(const std::vector<std::wstring>& files) override;
        void PictureToClipboard(const std::wstring& file) override;

        struct ClipboardJob;
        struct KeepJob;

        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT Handle(UINT msg, WPARAM wParam, LPARAM lParam);

        HMONITOR SavedMonitor() const;   // the monitor m_place goes back to (or the nearest one)
        static void CALLBACK OnForeground(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time);
        void OnKeep(std::unique_ptr<KeepJob> job);
        void UseMonitor(HMONITOR monitor);
        void OnFrame();

        // Mouse.
        POINT ToScreen(LPARAM lParam) const;
        shelf::Hit HitAt(POINT screen);
        void OnMouseMove(POINT pt);
        void OnButtonDown(POINT pt, WPARAM keys);
        void OnButtonUp(POINT pt, WPARAM keys);
        void OnDoubleClick(POINT pt);
        void OnContextMenu(POINT pt, bool fromKeyboard);
        void StartDragOut(const std::vector<std::wstring>& files);
        void EndMove();

        // Drawing.
        void Measure();     // the window's place and size, around what is shown
        void DrawShelf();   // between Canvas::Begin and End
        void Render();
        void PlaceTips(const shelf::Layout* layout);   // the header buttons' tooltips follow them

        HINSTANCE m_instance;
        wil::unique_hwnd m_hwnd;
        Microsoft::WRL::ComPtr<IDropTarget> m_dropTarget;
        bool m_registered = false;
        HWND m_tips = nullptr;   // tooltips for the header buttons; owned by m_hwnd, destroyed with it
        std::wstring m_tip;      // the one that shows
        HWINEVENTHOOK m_foregroundHook = nullptr;   // another app came forward: StayOnTop
        std::unique_ptr<D2DPainter> m_painter;

        // Place.
        HMONITOR m_monitor = nullptr;
        shelf::Box m_screen;           // the monitor's whole area, pixels
        POINT m_origin{};              // window position, pixels
        SIZE m_size{};
        FrameClock m_frames;

        // Interaction.
        bool m_tracking = false;
        bool m_draggingOut = false;    // our own drag: never accept it back
        POINT m_pressPt{};
        float m_grabX = 0.f, m_grabY = 0.f;   // where in the panel the move started
    };
}
