// The picture editor's window on Windows: a window (ViewWindow.h) with the shared view (EditorView.h) in
// it. Here are the clipboard, the dialogs, and the photo tools' own drawing, which is Direct2D's
// (src/photo).
#include "canvas/EditorWindow.h"
#include "Clipboard.h"
#include "DialogWindow.h"
#include "ErrorText.h"
#include "Log.h"
#include "Theme.h"
#include "UiThread.h"
#include "canvas/EditorView.h"
#include "canvas/SignaturePad.h"
#include "canvas/ViewWindow.h"
#include "platform/win/D2DPainter.h"

#include <d2d1_1.h>

#include <algorithm>
#include <cmath>

namespace sd::canvas
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        constexpr UINT kPreviewEdge = 4096;     // of a tool's own result on screen (D2D's safe bitmap size)

        class CanvasWindow final : public ViewWindow<EditorHost>
        {
        public:
            explicit CanvasWindow(EditorRequest request)
            {
                auto view = MakeEditorView(std::move(request), *this);
                m_small = view->ChecksFirst();
                m_view = std::move(view);
            }

            bool Open()
            {
                const bool made = m_small ? Create(m_view->Title(), 440, 150, 360, 140) : Create(m_view->Title(), 1180, 760, 760, 480);
                if (made)
                    m_view->Start();
                return made;
            }

        private:
            // ---- EditorHost -------------------------------------------------------------------------
            float Scale() const override { return EditorFrame::Scale(); }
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
            void Blink(bool on) override
            {
                if (on)
                    SetTimer(Hwnd(), 1, 530, nullptr);
                else
                    KillTimer(Hwnd(), 1);
            }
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
                const double scale = PreviewScale(needed, size, std::min<double>(kPreviewEdge, m_previewDc->GetMaximumBitmapSize()));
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

            bool m_small = false;   // it opens with a tool's check
            ComPtr<ID2D1DeviceContext> m_previewDc;   // IPreview rendering
            D2DPainter m_previewPainter{ nullptr, DWrite(), L"", L"" };   // on it
            ComPtr<ID2D1Bitmap1> m_previewTarget;
            unsigned m_previewGeneration = 0;
            uint64_t m_previewRevision = 0;
            double m_previewScale = 0;
            bool m_previewFailed = false;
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
