// The picture editor's window on Windows: the editors' frame (EditorFrame.h), with the shared view
// (EditorView.h) in it. Here are the mouse, the keyboard, the clipboard, the dialogs, and the photo
// tools' own drawing, which is Direct2D's (src/photo).
#include "canvas/EditorWindow.h"
#include "Clipboard.h"
#include "DialogWindow.h"
#include "ErrorText.h"
#include "Log.h"
#include "Theme.h"
#include "UiThread.h"
#include "canvas/EditorView.h"
#include "canvas/SignaturePad.h"
#include "EditorFrame.h"
#include "platform/win/D2DPainter.h"

#include <d2d1_1.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace sd::canvas
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        constexpr UINT kPosted = WM_APP + 40;   // lParam: std::function<void()>*, ours to delete
        constexpr UINT kPreviewEdge = 4096;     // of a tool's own result on screen (D2D's safe bitmap size)

        LPCWSTR CursorId(CursorShape shape)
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

        class CanvasWindow final : public EditorFrame, public EditorHost
        {
        public:
            explicit CanvasWindow(EditorRequest request) : m_view(MakeEditorView(std::move(request), *this)) {}

            bool Open()
            {
                const bool made = m_view->ChecksFirst() ? Create(m_view->Title(), 440, 150, 360, 140) : Create(m_view->Title(), 1180, 760, 760, 480);
                if (made)
                    m_view->Start();
                return made;
            }

        private:
            // ---- EditorHost -------------------------------------------------------------------------
            Painter& ViewPainter() override { return *KitPainter(); }   // Create() fails without one
            const theme::EditorPalette& Colours() const override { return Theme(); }
            float Scale() const override { return EditorFrame::Scale(); }
            void Redraw() override { Invalidate(); }
            Poster Post() override
            {
                return [hwnd = Hwnd()](std::function<void()> run) {
                    auto* posted = new std::function<void()>(std::move(run));
                    if (!PostMessageW(hwnd, kPosted, 0, reinterpret_cast<LPARAM>(posted)))
                        delete posted;
                };
            }
            void SetTitle(const std::wstring& title) override
            {
                if (Hwnd())
                    SetWindowTextW(Hwnd(), title.c_str());
            }
            void Grow() override
            {
                // On the same monitor.
                MONITORINFO monitor{ sizeof(monitor) };
                GetMonitorInfoW(MonitorFromWindow(Hwnd(), MONITOR_DEFAULTTONEAREST), &monitor);
                const RECT work = monitor.rcWork;
                const UINT dpi = GetDpiForWindow(Hwnd());
                RECT r{ 0, 0, MulDiv(1180, static_cast<int>(dpi), 96), MulDiv(760, static_cast<int>(dpi), 96) };
                AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
                const int w = std::min<int>(r.right - r.left, work.right - work.left);
                const int h = std::min<int>(r.bottom - r.top, work.bottom - work.top);
                SetWindowPos(Hwnd(), nullptr, work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
                             SWP_NOZORDER);
                BringToFront(Hwnd());
            }
            void Close() override { EditorFrame::Close(); }
            void Blink(bool on) override
            {
                if (on)
                    SetTimer(Hwnd(), 1, 530, nullptr);
                else
                    KillTimer(Hwnd(), 1);
            }
            void Capture(bool on) override
            {
                if (on)
                    SetCapture(Hwnd());
                else
                    ReleaseCapture();
            }
            bool PickImage(std::wstring& path) override { return PickPictureFile(Hwnd(), path); }
            bool PickColour(uint32_t& rgb) override { return sd::PickColour(Hwnd(), rgb); }
            bool CopyText(const std::wstring& text) override { return clipboard::SetText(Hwnd(), text); }
            bool PasteText(std::wstring& text) override { return clipboard::GetText(Hwnd(), text); }
            bool NewSignature(bool fromPicture, std::function<void(std::shared_ptr<const Raster>, bool)> done) override
            {
                return OpenSignaturePad(Hwnd(), fromPicture, std::move(done));
            }

            // Rendered into a bitmap on a second device context of the window's Direct2D device
            // (resources are shared between a device's contexts), at about the screen's resolution for
            // the current zoom, and redrawn only when the tool's revision or that resolution changes.
            bool DrawPreview(IPreview& preview, double needed, const std::function<Placed(double perPixel)>& placed) override
            {
                ComPtr<ID2D1DeviceContext> windowDc;
                if (FAILED(Target()->QueryInterface(IID_PPV_ARGS(&windowDc))))
                    return false;
                if (!m_previewDc || m_previewGeneration != DeviceGeneration())
                {
                    m_previewDc.Reset();
                    m_previewTarget.Reset();
                    ComPtr<ID2D1Device> device;
                    windowDc->GetDevice(&device);
                    if (!device || FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_previewDc)))
                        return false;
                    m_previewDc->SetDpi(96.f, 96.f);
                    m_previewGeneration = DeviceGeneration();
                    m_previewFailed = false;
                }
                if (m_previewFailed)
                    return false;
                const SizeD size = preview.Size();
                if (size.w < 1 || size.h < 1)
                    return false;
                // Screen pixels per result pixel, rounded up to a power of two so zooming doesn't
                // re-render on every notch; never more than the result itself or the bitmap limit.
                double scale = std::min(1.0, std::exp2(std::ceil(std::log2(std::max(needed, 1.0 / 64)))));
                const double limit = std::min<double>(kPreviewEdge, m_previewDc->GetMaximumBitmapSize());
                scale = std::min(scale, limit / std::max(size.w, size.h));
                const UINT w = std::max(1u, static_cast<UINT>(std::ceil(size.w * scale)));
                const UINT h = std::max(1u, static_cast<UINT>(std::ceil(size.h * scale)));
                if (!m_previewTarget || m_previewRevision != preview.Revision() || m_previewScale != scale)
                {
                    const auto px = m_previewTarget ? m_previewTarget->GetPixelSize() : D2D1_SIZE_U{};
                    if (px.width != w || px.height != h)
                    {
                        m_previewTarget.Reset();
                        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                                                   D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
                        if (FAILED(m_previewDc->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0, props, &m_previewTarget)))
                            return false;
                    }
                    m_previewDc->SetTarget(m_previewTarget.Get());
                    m_previewDc->BeginDraw();
                    m_previewDc->SetTransform(D2D1::Matrix3x2F::Identity());
                    m_previewDc->Clear(D2D1::ColorF(0, 0, 0, 0));
                    m_previewPainter.Begin(m_previewDc.Get(), DeviceGeneration());
                    const bool drawn = preview.Render(m_previewPainter, scale, DeviceGeneration());
                    const HRESULT hr = m_previewDc->EndDraw();
                    m_previewDc->SetTarget(nullptr);   // a bitmap can't be drawn while it is a target
                    if (FAILED(hr) || !drawn)
                    {
                        if (FAILED(hr))
                            log::Warn(L"editor: the preview could not be drawn ({})", HexCode(hr));
                        m_previewFailed = FAILED(hr);
                        m_previewTarget.Reset();
                        return false;
                    }
                    m_previewRevision = preview.Revision();
                    m_previewScale = scale;
                }
                // Sharp pixels once each is bigger than two screen pixels; smooth (cubic) below that.
                const auto at = placed(1.0 / scale);
                const auto& m = at.lies;
                Target()->SetTransform(D2D1::Matrix3x2F(m.xx, m.xy, m.yx, m.yy, m.x0, m.y0));
                windowDc->DrawBitmap(m_previewTarget.Get(), D2D1::RectF(0, 0, float(w), float(h)), 1.f,
                                     at.sharp ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                Target()->SetTransform(D2D1::Matrix3x2F::Identity());
                return true;
            }

            // ---- EditorFrame ------------------------------------------------------------------------
            void Layout(D2D1_SIZE_F size) override { m_view->Layout(size); }
            void Paint(ID2D1RenderTarget*, D2D1_SIZE_F size) override { m_view->Paint(size); }
            void OnClosing() override { m_view->Closing(); }

            static Modifiers Held() { return { Shift(), Ctrl(), Alt() }; }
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
                    const std::unique_ptr<std::function<void()>> run(reinterpret_cast<std::function<void()>*>(lParam));
                    (*run)();   // may close the window: nothing after this touches members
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
                    m_view->Down(p, msg == WM_MBUTTONDOWN ? EditorView::Press::Middle : EditorView::Press::Main, clicks, Held());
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
                    m_view->Up(DipFromLParam(lParam), Held());   // may close the window
                    return true;
                case WM_CAPTURECHANGED:
                    m_view->CaptureLost(reinterpret_cast<HWND>(lParam) == Hwnd());
                    return true;
                case WM_MOUSEWHEEL:
                    m_view->Wheel(FromScreen({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }), GET_WHEEL_DELTA_WPARAM(wParam), Held());
                    return true;
                case WM_CHAR:
                    m_view->Char(static_cast<wchar_t>(wParam), Held());
                    return true;
                case WM_KEYDOWN:
                    m_view->Key(static_cast<UINT>(wParam), Held());   // may close the window
                    return true;
                case WM_KEYUP:
                    m_view->KeyUp(static_cast<UINT>(wParam));
                    return true;
                default:
                    return false;
                }
            }

            std::unique_ptr<EditorView> m_view;
            ComPtr<ID2D1DeviceContext> m_previewDc;   // IPreview rendering
            D2DPainter m_previewPainter{ nullptr, DWrite(), L"", L"" };   // on it
            ComPtr<ID2D1Bitmap1> m_previewTarget;
            unsigned m_previewGeneration = 0;
            uint64_t m_previewRevision = 0;
            double m_previewScale = 0;
            bool m_previewFailed = false;
            LONG m_doubleAt = 0;   // the message time of the last double click
            D2D1_POINT_2F m_doublePoint{};
        };
    }

    bool OpenPictureEditor(EditorRequest request)
    {
        if (!request.tool || request.files.empty())
            return false;
        auto* window = new CanvasWindow(std::move(request));
        if (!window->Open())
        {
            log::Error(L"editor: the window could not be created");
            delete window;
            return false;
        }
        return true;   // the window deletes itself when it closes
    }
}
