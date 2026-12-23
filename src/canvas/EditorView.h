#pragma once
#include "Painter.h"
#include "Palette.h"
#include "canvas/Editor.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

// The picture editor, on every platform: the picture, fit to the window, with zoom and pan; the tool's
// overlay; a side panel with the tool's options; Apply and Cancel; undo and redo. It draws with the
// kit (KitDrawing.h) in DIPs and is given the mouse and the keys; the window around it is the
// platform's (EditorWindow.cpp on Windows).
namespace sd::canvas
{
    struct Modifiers
    {
        bool shift = false, ctrl = false, alt = false;
    };

    // What a window does for the view in it. UI thread only, but for what Post() gives.
    class ViewHost
    {
    public:
        virtual ~ViewHost() = default;
        virtual Painter& ViewPainter() = 0;   // measures text at any time, and draws while the view paints
        virtual const theme::EditorPalette& Colours() const = 0;
        virtual float Scale() const = 0;      // the screen's pixels in a DIP
        virtual void SetTitle(const std::wstring& title) = 0;
        virtual void Redraw() = 0;
        // Runs what it is given on the UI thread, soon, if the window is still there then. Can be kept
        // and called by any thread.
        using Poster = std::function<void(std::function<void()>)>;
        virtual Poster Post() = 0;
        virtual void Close() = 0;             // destroys the window and the view
        virtual void Capture(bool on) = 0;    // the mouse is the view's until the button is up
        virtual bool PickImage(std::wstring& path) = 0;
    };

    // And for the picture editor besides.
    class EditorHost : public ViewHost
    {
    public:
        virtual void Grow() = 0;              // from the small window of a tool's check to the editor's size
        virtual void Blink(bool on) = 0;      // redraws now and then while a caret shows
        virtual bool PickColour(uint32_t& rgb) = 0;
        virtual bool CopyText(const std::wstring& text) = 0;
        virtual bool PasteText(std::wstring& text) = 0;
        virtual bool NewSignature(bool fromPicture, std::function<void(std::shared_ptr<const Raster> ink, bool remember)> done) = 0;

        // A tool's own result (IPreview), drawn at about `needed` of the screen's pixels for each of its
        // own and shown where `placed` says, given how many of its pixels one of the drawing's is.
        // False: it can't be, and the plain picture is shown.
        struct Placed
        {
            Painter::Matrix lies;
            bool sharp = false;
        };
        virtual bool DrawPreview(IPreview& preview, double needed, const std::function<Placed(double perPixel)>& placed) = 0;
    };

    // How large to draw a tool's own result, of its full size, when one of its pixels takes `needed` of the
    // screen's: rounded up to a power of two, so zooming doesn't draw it again on every notch; never more
    // than itself, nor than `limit` pixels along an edge.
    double PreviewScale(double needed, SizeD size, double limit);

    // All there is in a window: it lays itself out and draws in DIPs, and is given the mouse and the keys.
    class HostedView
    {
    public:
        virtual ~HostedView() = default;

        virtual std::wstring Title() const = 0;   // the window's, as it is made
        virtual void Start() = 0;                 // once the window is there
        virtual void Closing() = 0;               // it is about to go

        virtual void Layout(D2D1_SIZE_F size) = 0;
        virtual void Paint(D2D1_SIZE_F size) = 0;

        enum class Press { Main, Middle };
        virtual void Down(D2D1_POINT_2F at, Press button, int clicks, Modifiers modifiers) = 0;
        virtual void Move(D2D1_POINT_2F at, Modifiers modifiers) = 0;
        virtual void Up(D2D1_POINT_2F at, Press button, Modifiers modifiers) = 0;
        virtual void RightDown(D2D1_POINT_2F, Modifiers) {}
        // A right click, once the button is up, or the menu key (no place). False: there is no menu there.
        virtual bool ContextMenu(std::optional<D2D1_POINT_2F>) { return false; }
        virtual void Leave() = 0;
        virtual void CaptureLost(bool toUs) = 0;   // `toUs`: by taking it again
        static constexpr int kNotch = 120;         // of a mouse wheel; a precise one sends less at a time
        virtual void Wheel(D2D1_POINT_2F, int /*delta*/, Modifiers) {}
        virtual void WheelAcross(D2D1_POINT_2F, int /*delta*/, Modifiers) {}   // turned sideways; to the right is more
        virtual CursorShape CursorAt(D2D1_POINT_2F at, Modifiers modifiers) = 0;
        virtual void Key(unsigned vk, Modifiers modifiers) = 0;
        virtual bool SysKey(unsigned, Modifiers) { return false; }   // with Alt, or F10; false: it is the window's own
        virtual void KeyUp(unsigned) {}
        virtual void Char(wchar_t, Modifiers) {}
        virtual void Deactivated() {}    // another window has the keys now
        virtual void ScaleChanged() {}   // ViewHost::Scale(), after Layout() at the new size
    };

    class EditorView : public HostedView
    {
    public:
        virtual bool ChecksFirst() const = 0;   // it opens small, while the tool looks at the files
    };
    // `request` has a tool and at least one file.
    std::unique_ptr<EditorView> MakeEditorView(EditorRequest request, EditorHost& host);
}
