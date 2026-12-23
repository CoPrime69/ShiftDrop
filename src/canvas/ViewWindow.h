#pragma once
#include "EditorFrame.h"
#include "canvas/EditorView.h"
#include "canvas/SignaturePad.h"

#include <windowsx.h>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

// A window on the editors' frame (EditorFrame.h) with a shared view in it (HostedView): the picture editor's,
// the signature pad's, the PDF editors' and the video and audio editor's. It gives the view the mouse and the
// keys, and does what every view asks of its window; `Host` is what the view in it takes one for.
namespace sd::canvas
{
    inline LPCWSTR CursorId(CursorShape shape)
    {
        switch (shape)
        {
        case CursorShape::Move: return IDC_SIZEALL;
        case CursorShape::SizeNS: return IDC_SIZENS;
        case CursorShape::SizeWE: return IDC_SIZEWE;
        case CursorShape::SizeNWSE: return IDC_SIZENWSE;
        case CursorShape::SizeNESW: return IDC_SIZENESW;
        case CursorShape::Cross: return IDC_CROSS;
        case CursorShape::Hand: return IDC_HAND;
        case CursorShape::Busy: return IDC_APPSTARTING;
        case CursorShape::Text: return IDC_IBEAM;
        case CursorShape::Arrow: break;
        }
        return IDC_ARROW;
    }

    template <class Host>
    class ViewWindow : public EditorFrame, public Host
    {
    protected:
        explicit ViewWindow(bool opaque = false) : EditorFrame(opaque) {}

        std::unique_ptr<HostedView> m_view;   // the window's own constructor makes it

        // ---- ViewHost -----------------------------------------------------------------------------
        Painter& ViewPainter() override { return *KitPainter(); }   // Create() fails without one
        const theme::EditorPalette& Colours() const override { return Theme(); }
        float Scale() const override { return EditorFrame::Scale(); }
        void SetTitle(const std::wstring& title) override
        {
            if (Hwnd())
                SetWindowTextW(Hwnd(), title.c_str());
        }
        void Redraw() override { Invalidate(); }
        ViewHost::Poster Post() override
        {
            return [hwnd = Hwnd(), open = m_open](std::function<void()> run) {
                auto* posted = new Posted{ open, std::move(run) };
                if (!PostMessageW(hwnd, kPosted, 0, reinterpret_cast<LPARAM>(posted)))
                    delete posted;
            };
        }
        void Close() override { EditorFrame::Close(); }
        void Capture(bool on) override
        {
            if (on)
                SetCapture(Hwnd());
            else if (GetCapture() == Hwnd())
                ReleaseCapture();
        }
        bool PickImage(std::wstring& path) override { return PickPictureFile(Hwnd(), path); }

        // ---- EditorFrame --------------------------------------------------------------------------
        void Layout(D2D1_SIZE_F size) override { m_view->Layout(size); }
        void Paint(ID2D1RenderTarget*, D2D1_SIZE_F size) override { m_view->Paint(size); }
        void OnDpiChanged() override { m_view->ScaleChanged(); }
        void OnClosing() override
        {
            *m_open = false;
            m_view->Closing();
        }

        static Modifiers Held() { return { Shift(), Ctrl(), Alt() }; }
        // Volume, play and the browser's keys: not for an editor, and Windows passes them on (WM_APPCOMMAND).
        static bool IsMediaKey(WPARAM vk) { return vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2; }
        D2D1_POINT_2F FromScreen(POINT p) const
        {
            ScreenToClient(Hwnd(), &p);
            return D2D1::Point2F(p.x / Scale(), p.y / Scale());
        }

        bool OnMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& result) override
        {
            switch (msg)
            {
            case kPosted:
            {
                // Not one from a window that is gone, whose handle this one got.
                if (const std::unique_ptr<Posted> posted(reinterpret_cast<Posted*>(lParam)); *posted->open)
                    posted->run();   // may close the window: nothing after this touches members
                return true;
            }
            case WM_TIMER:
                Invalidate();   // a caret's blink
                return true;
            case WM_SETCURSOR:
                if (LOWORD(lParam) == HTCLIENT)
                {
                    POINT pt{};
                    GetCursorPos(&pt);
                    SetCursor(LoadCursorW(nullptr, CursorId(m_view->CursorAt(FromScreen(pt), Held()))));
                    result = TRUE;
                    return true;
                }
                return false;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            {
                SetFocus(Hwnd());
                const auto p = DipFromLParam(lParam);
                // A double click, and a third click soon after it on the same spot.
                int clicks = 1;
                if (msg == WM_LBUTTONDBLCLK)
                {
                    clicks = 2;
                    m_doubleAt = GetMessageTime();
                    m_doublePoint = p;
                }
                else if (msg == WM_LBUTTONDOWN && m_doubleAt && static_cast<UINT>(GetMessageTime() - m_doubleAt) <= GetDoubleClickTime() &&
                         std::abs(p.x - m_doublePoint.x) <= 4 && std::abs(p.y - m_doublePoint.y) <= 4)
                    clicks = 3;
                if (clicks != 2)
                    m_doubleAt = 0;
                m_view->Down(p, msg == WM_MBUTTONDOWN ? HostedView::Press::Middle : HostedView::Press::Main, clicks, Held());
                return true;
            }
            case WM_MOUSEMOVE:
            {
                m_view->Move(DipFromLParam(lParam), Held());
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, Hwnd(), 0 };
                TrackMouseEvent(&track);
                return true;
            }
            case WM_MOUSELEAVE:
                m_view->Leave();
                return true;
            case WM_LBUTTONUP:
            case WM_MBUTTONUP:
                m_view->Up(DipFromLParam(lParam), msg == WM_MBUTTONUP ? HostedView::Press::Middle : HostedView::Press::Main, Held());   // may close the window
                return true;
            case WM_CAPTURECHANGED:
                m_view->CaptureLost(reinterpret_cast<HWND>(lParam) == Hwnd());
                return true;
            case WM_MOUSEWHEEL:
                m_view->Wheel(FromScreen({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }), GET_WHEEL_DELTA_WPARAM(wParam), Held());
                return true;
            case WM_MOUSEHWHEEL:
                m_view->WheelAcross(FromScreen({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }), GET_WHEEL_DELTA_WPARAM(wParam), Held());
                return true;
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE)
                    m_view->Deactivated();
                return false;
            case WM_CHAR:
                m_view->Char(static_cast<wchar_t>(wParam), Held());
                return true;
            case WM_KEYDOWN:
                if (IsMediaKey(wParam))
                    return false;
                m_view->Key(static_cast<UINT>(wParam), Held());   // may close the window
                return true;
            case WM_SYSKEYDOWN:
                return m_view->SysKey(static_cast<UINT>(wParam), Held());   // may close the window
            case WM_RBUTTONDOWN:
                m_view->RightDown(DipFromLParam(lParam), Held());
                return false;   // DefWindowProc turns the button-up into WM_CONTEXTMENU
            case WM_CONTEXTMENU:
                if (lParam == -1)
                    return m_view->ContextMenu(std::nullopt);
                return m_view->ContextMenu(FromScreen({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }));
            case WM_KEYUP:
                if (IsMediaKey(wParam))
                    return false;
                m_view->KeyUp(static_cast<UINT>(wParam));
                return true;
            default:
                return false;
            }
        }

    private:
        struct Posted
        {
            std::shared_ptr<bool> open;   // of the window it is for; UI thread only
            std::function<void()> run;
        };
        static constexpr UINT kPosted = WM_APP + 40;   // lParam: Posted*, ours to delete
        std::shared_ptr<bool> m_open = std::make_shared<bool>(true);
        LONG m_doubleAt = 0;   // the message time of the last double click
        D2D1_POINT_2F m_doublePoint{};
    };
}
