#include "EditorFrame.h"
#include "Brand.h"
#include "UiThread.h"
#include "resource.h"
#include "platform/win/D2DPainter.h"

#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace sd
{
    namespace
    {
        constexpr wchar_t kClass[] = L"" SD_NAME L".Editor";

        bool Same(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }
    }

    ControlKit::ControlKit() : m_colors(theme::EditorColors())
    {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
        if (m_dwrite)
        {
            m_textFamily = theme::TextFamily(m_dwrite.Get());
            m_iconFamily = theme::IconFamily(m_dwrite.Get());
            m_painter = std::make_unique<D2DPainter>(nullptr, m_dwrite.Get(), m_textFamily, m_iconFamily);   // the target's own factory
        }
    }

    ControlKit::~ControlKit() = default;

    void ControlKit::SetTarget(ID2D1RenderTarget* target)
    {
        if (target != m_target)
            m_brushes.clear();
        m_target = target;
        if (m_painter)
            m_painter->Begin(target, 0);
    }

    EditorFrame::EditorFrame(bool opaque) : m_opaque(opaque)
    {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    }

    EditorFrame::~EditorFrame() = default;

    void EditorFrame::LoadColors()
    {
        SetPalette(theme::EditorColors());
        if (m_hwnd)
            theme::ApplyDarkCaption(m_hwnd, Theme().dark, theme::ToColorRef(Theme().window));
    }

    EditorFrame::Monitor EditorFrame::CursorMonitor()
    {
        POINT cursor{};
        GetCursorPos(&cursor);
        const HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(monitor, &info);
        UINT dpiX = 96, dpiY = 96;
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
        return { info.rcWork, dpiX };
    }

    bool EditorFrame::Create(const std::wstring& title, int widthDip, int heightDip, int minWidthDip, int minHeightDip, bool show, HWND owner)
    {
        static const bool registered = [] {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.style = CS_DBLCLKS;
            wc.lpfnWndProc = WndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APPICON));
            wc.lpszClassName = kClass;
            return RegisterClassExW(&wc) != 0;
        }();
        if (!registered || !m_d2d || !DWrite())
            return false;
        m_minDip = { minWidthDip, minHeightDip };

        // Open on the monitor the user is working on (where the drop happened), centred.
        auto monitor = CursorMonitor();
        RECT around = monitor.work;
        if (owner)
        {
            // Over its owner, on the owner's monitor.
            MONITORINFO info{ sizeof(info) };
            GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &info);
            monitor = { info.rcWork, GetDpiForWindow(owner) };
            GetWindowRect(owner, &around);
        }
        const RECT work = monitor.work;
        const int dpi = static_cast<int>(monitor.dpi);
        const DWORD exStyle = owner ? 0 : WS_EX_APPWINDOW;
        RECT r{ 0, 0, MulDiv(widthDip, dpi, 96), MulDiv(heightDip, dpi, 96) };
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, exStyle, monitor.dpi);
        const int w = std::min<int>(r.right - r.left, work.right - work.left);
        const int h = std::min<int>(r.bottom - r.top, work.bottom - work.top);
        const int x = std::clamp<int>(around.left + (around.right - around.left - w) / 2, work.left, std::max<int>(work.left, work.right - w));
        const int y = std::clamp<int>(around.top + (around.bottom - around.top - h) / 2, work.top, std::max<int>(work.top, work.bottom - h));
        // WM_NCCREATE stores the handle in m_hwnd (messages arrive before CreateWindowEx returns).
        if (!CreateWindowExW(exStyle, kClass, title.c_str(), WS_OVERLAPPEDWINDOW, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), this) || !m_hwnd)
            return false;
        m_dpi = GetDpiForWindow(m_hwnd);
        LoadColors();   // the title bar needs the window
        if (show)
            Present();
        return true;
    }

    void EditorFrame::Present()
    {
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
        BringToFront(m_hwnd);   // we are answering the user's drop
    }

    void EditorFrame::Close()
    {
        if (m_hwnd)
        {
            OnClosing();
            DestroyWindow(m_hwnd);   // WM_NCDESTROY deletes this
        }
    }

    D2D1_SIZE_F EditorFrame::ClientDip() const
    {
        RECT r{};
        GetClientRect(m_hwnd, &r);
        return D2D1::SizeF(static_cast<float>(r.right) / Scale(), static_cast<float>(r.bottom) / Scale());
    }

    D2D1_POINT_2F EditorFrame::DipFromLParam(LPARAM lParam) const
    {
        return D2D1::Point2F(static_cast<float>(GET_X_LPARAM(lParam)) / Scale(), static_cast<float>(GET_Y_LPARAM(lParam)) / Scale());
    }

    void EditorFrame::Invalidate() const
    {
        if (m_hwnd)
            InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    ID2D1SolidColorBrush* ControlKit::Brush(const D2D1_COLOR_F& color)
    {
        for (const auto& b : m_brushes)
            if (Same(b.color, color))
                return b.brush.Get();
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        if (!m_target || FAILED(m_target->CreateSolidColorBrush(color, &brush)))
            return nullptr;
        if (m_brushes.size() > 64)
            m_brushes.clear();
        m_brushes.push_back({ color, brush });
        return brush.Get();
    }

    IDWriteTextFormat* ControlKit::TextFormat(float sizeDip, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align)
    {
        for (const auto& f : m_formats)
            if (!f.icon && !f.wrap && f.size == sizeDip && f.weight == weight && f.align == align)
                return f.format.Get();
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        if (FAILED(m_dwrite->CreateTextFormat(m_textFamily.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                              sizeDip, L"", &format)))
            return nullptr;
        format->SetTextAlignment(align);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        // Long file names end in "..." instead of running off.
        DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        m_dwrite->CreateEllipsisTrimmingSign(format.Get(), &ellipsis);
        format->SetTrimming(&trimming, ellipsis.Get());
        m_formats.push_back({ sizeDip, static_cast<int>(weight), static_cast<int>(align), false, format });
        return format.Get();
    }

    IDWriteTextFormat* ControlKit::IconFormat(float sizeDip)
    {
        for (const auto& f : m_formats)
            if (f.icon && f.size == sizeDip)
                return f.format.Get();
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        if (FAILED(m_dwrite->CreateTextFormat(m_iconFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, sizeDip, L"", &format)))
            return nullptr;
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_formats.push_back({ sizeDip, 0, 0, true, format });
        return format.Get();
    }

    void ControlKit::DrawText(std::wstring_view text, IDWriteTextFormat* format, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color)
    {
        if (format && m_target && !text.empty())
            if (auto* brush = Brush(color))
                m_target->DrawText(text.data(), static_cast<UINT32>(text.size()), format, rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    float ControlKit::TextWidth(std::wstring_view text, float sizeDip, DWRITE_FONT_WEIGHT weight)
    {
        return theme::TextWidth(m_dwrite.Get(), text, TextFormat(sizeDip, weight));
    }

    void EditorFrame::DrawButtons()
    {
        for (size_t i = 0; i < m_buttons.size(); ++i)
        {
            const auto& b = m_buttons[i];
            const bool hot = static_cast<int>(i) == m_hot;
            const ControlState state{ b.enabled, hot, hot && static_cast<int>(i) == m_pressed, false };
            if (b.visible && b.flat)
                DrawIconButton(b.rect, b.icon, false, state);
            else if (b.visible)
                DrawButton(b.rect, b.text, b.icon, b.primary, state);
        }
    }

    // ---- Controls ------------------------------------------------------------------------------------

    void ControlKit::FillRound(const D2D1_RECT_F& r, const D2D1_COLOR_F& color, float radius)
    {
        if (m_target && m_painter)
            kit::FillRound(*m_painter, r, color, radius);
    }

    void ControlKit::StrokeRound(const D2D1_RECT_F& r, const D2D1_COLOR_F& color, float width, float radius)
    {
        if (m_target && m_painter)
            kit::StrokeRound(*m_painter, r, color, width, radius);
    }

    void ControlKit::DrawFocusRing(const D2D1_RECT_F& r, float radius)
    {
        if (m_target && m_painter)
            kit::DrawFocusRing(*m_painter, m_colors, r, radius);
    }

    // ---- The editors' frame -------------------------------------------------------------------------

    void ControlKit::DrawToolBar(const D2D1_RECT_F& r)
    {
        if (m_target && m_painter)
            kit::DrawToolBar(*m_painter, m_colors, r);
    }

    void ControlKit::DrawToolTab(const D2D1_RECT_F& r, wchar_t icon, std::wstring_view label, bool selected, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawToolTab(*m_painter, m_colors, r, icon, std::wstring(label), selected, s);
    }

    void ControlKit::DrawToolBarDivider(const D2D1_RECT_F& r)
    {
        if (m_target && m_painter)
            kit::DrawToolBarDivider(*m_painter, m_colors, r);
    }

    void ControlKit::DrawSidePanel(const D2D1_RECT_F& r, std::wstring_view title)
    {
        if (m_target && m_painter)
            kit::DrawSidePanel(*m_painter, m_colors, r, std::wstring(title));
    }

    void ControlKit::DrawSectionLabel(const D2D1_RECT_F& r, std::wstring_view text)
    {
        if (m_target && m_painter)
            kit::DrawSectionLabel(*m_painter, m_colors, r, std::wstring(text));
    }

    void ControlKit::DrawFooterBar(const D2D1_RECT_F& r, std::wstring_view status, float textRight, float textLeft)
    {
        if (m_target && m_painter)
            kit::DrawFooterBar(*m_painter, m_colors, r, std::wstring(status), textRight, textLeft);
    }

    void ControlKit::DrawToolTile(const D2D1_RECT_F& r, wchar_t icon, std::wstring_view label, bool chosen, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawToolTile(*m_painter, m_colors, r, icon, std::wstring(label), chosen, s);
    }

    void ControlKit::DrawButton(const D2D1_RECT_F& r, std::wstring_view text, wchar_t icon, bool primary, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawButton(*m_painter, m_colors, r, std::wstring(text), icon, primary, s);
    }

    void ControlKit::DrawIconButton(const D2D1_RECT_F& r, wchar_t icon, bool on, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawIconButton(*m_painter, m_colors, r, icon, on, s);
    }

    void ControlKit::DrawSwitch(const D2D1_RECT_F& r, bool on, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawSwitch(*m_painter, m_colors, r, on, s);
    }

    void ControlKit::DrawSlider(const D2D1_RECT_F& track, float value, float from, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawSlider(*m_painter, m_colors, track, value, from, s);
    }

    void ControlKit::DrawField(const D2D1_RECT_F& r, bool editing, bool invalid, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawField(*m_painter, m_colors, r, editing, invalid, s);
    }

    void ControlKit::DrawSwatch(const D2D1_RECT_F& r, const D2D1_COLOR_F& colour, wchar_t glyph, const D2D1_COLOR_F& ink, bool selected, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawSwatch(*m_painter, m_colors, r, colour, glyph, ink, selected, s);
    }

    // ---- The windows' pieces ------------------------------------------------------------------------

    IDWriteTextFormat* ControlKit::WrapFormat(float sizeDip, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align)
    {
        for (const auto& f : m_formats)
            if (f.wrap && f.size == sizeDip && f.weight == weight && f.align == align)
                return f.format.Get();
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        if (!m_dwrite || FAILED(m_dwrite->CreateTextFormat(m_textFamily.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                           sizeDip, L"", &format)))
            return nullptr;
        format->SetTextAlignment(align);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        CachedFormat cached{ sizeDip, static_cast<int>(weight), static_cast<int>(align), false, format };
        cached.wrap = true;
        m_formats.push_back(cached);
        return format.Get();
    }

    void ControlKit::DrawGlyph(wchar_t glyph, float sizeDip, const D2D1_RECT_F& r, const D2D1_COLOR_F& color)
    {
        if (!glyph)
            return;
        const wchar_t text[2] = { glyph, 0 };
        DrawText(text, IconFormat(sizeDip), r, color);
    }

    void ControlKit::DrawParagraph(std::wstring_view text, float sizeDip, DWRITE_FONT_WEIGHT weight, const D2D1_RECT_F& r, const D2D1_COLOR_F& color,
                                   DWRITE_TEXT_ALIGNMENT align)
    {
        auto* format = WrapFormat(sizeDip, weight, align);
        if (format && m_target && !text.empty())
            if (auto* brush = Brush(color))
                m_target->DrawText(text.data(), static_cast<UINT32>(text.size()), format, r, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    float ControlKit::TextHeight(std::wstring_view text, float sizeDip, DWRITE_FONT_WEIGHT weight, float width)
    {
        auto* format = WrapFormat(sizeDip, weight, DWRITE_TEXT_ALIGNMENT_LEADING);
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS metrics{};
        if (!format || text.empty() ||
            FAILED(m_dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, std::max(1.f, width), 10000.f, &layout)) ||
            FAILED(layout->GetMetrics(&metrics)))
            return text.empty() ? 0.f : sizeDip * 1.4f;
        return std::ceil(metrics.height);
    }

    void ControlKit::DrawCard(const D2D1_RECT_F& r)
    {
        if (m_target && m_painter)
            kit::DrawCard(*m_painter, m_colors, r);
    }

    void ControlKit::DrawNavItem(const D2D1_RECT_F& r, wchar_t icon, std::wstring_view text, bool selected, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawNavItem(*m_painter, m_colors, r, icon, std::wstring(text), selected, s);
    }

    void ControlKit::DrawListItem(const D2D1_RECT_F& r, bool selected, bool hot, bool focused, bool active)
    {
        if (m_target && m_painter)
            kit::DrawListItem(*m_painter, m_colors, r, selected, hot, focused, active);
    }

    void ControlKit::DrawPill(const D2D1_RECT_F& r, std::wstring_view text, const D2D1_COLOR_F& ink)
    {
        if (m_target && m_painter)
            kit::DrawPill(*m_painter, r, std::wstring(text), ink);
    }

    float ControlKit::PillWidth(std::wstring_view text)
    {
        return m_painter ? kit::PillWidth(*m_painter, std::wstring(text)) : 0.f;
    }

    void ControlKit::DrawToggle(const D2D1_RECT_F& r, bool on, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawToggle(*m_painter, m_colors, r, on, s);
    }

    float ControlKit::SegmentWidth(std::wstring_view text)
    {
        return m_painter ? kit::SegmentWidth(*m_painter, std::wstring(text)) : 0.f;
    }

    void ControlKit::DrawSegment(const D2D1_RECT_F& r, std::wstring_view text, bool selected, Part part, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawSegment(*m_painter, m_colors, r, std::wstring(text), selected, part, s);
    }

    void ControlKit::DrawRadio(const D2D1_RECT_F& r, std::wstring_view text, std::wstring_view detail, bool selected, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawRadio(*m_painter, m_colors, r, std::wstring(text), std::wstring(detail), selected, s);
    }

    float ControlKit::TabWidth(std::wstring_view text)
    {
        return m_painter ? kit::TabWidth(*m_painter, std::wstring(text)) : 0.f;
    }

    void ControlKit::DrawTab(const D2D1_RECT_F& r, std::wstring_view text, bool selected, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawTab(*m_painter, m_colors, r, std::wstring(text), selected, s);
    }

    float ControlKit::ChipWidth(std::wstring_view text)
    {
        return m_painter ? kit::ChipWidth(*m_painter, std::wstring(text)) : 0.f;
    }

    void ControlKit::DrawChip(const D2D1_RECT_F& r, std::wstring_view text, bool on, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawChip(*m_painter, m_colors, r, std::wstring(text), on, s);
    }

    void ControlKit::DrawDropDown(const D2D1_RECT_F& r, std::wstring_view text, bool open, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawDropDown(*m_painter, m_colors, r, std::wstring(text), open, s);
    }

    void ControlKit::DrawListRow(const D2D1_RECT_F& r, std::wstring_view text, bool current, bool hot)
    {
        if (m_target && m_painter)
            kit::DrawListRow(*m_painter, m_colors, r, std::wstring(text), current, hot);
    }

    void ControlKit::FillInside(const D2D1_RECT_F& shape, float radius, const D2D1_RECT_F& r, const D2D1_COLOR_F& color)
    {
        if (m_target && m_painter)
            kit::FillInside(*m_painter, shape, radius, r, color);
    }

    void ControlKit::DrawTextBox(const D2D1_RECT_F& r, bool focused, bool invalid, bool enabled)
    {
        if (m_target && m_painter)
            kit::DrawTextBox(*m_painter, m_colors, r, focused, invalid, enabled);
    }

    void ControlKit::DrawExpander(const D2D1_RECT_F& r, wchar_t icon, std::wstring_view title, std::wstring_view detail, std::wstring_view trailing,
                                  bool open, ControlState s)
    {
        if (m_target && m_painter)
            kit::DrawExpander(*m_painter, m_colors, r, icon, std::wstring(title), std::wstring(detail), std::wstring(trailing), open, s);
    }

    void ControlKit::DrawMiniWheel(D2D1_POINT_2F centre, float radius, const std::vector<MiniTile>& tiles, int hot, const theme::Palette& p,
                                   std::wstring_view centreText, std::wstring_view detail)
    {
        if (m_target && m_painter)
            kit::DrawMiniWheel(*m_painter, centre, radius, tiles, hot, p, std::wstring(centreText), std::wstring(detail));
    }

    int EditorFrame::ButtonAt(D2D1_POINT_2F p) const
    {
        for (size_t i = 0; i < m_buttons.size(); ++i)
        {
            const auto& r = m_buttons[i].rect;
            if (m_buttons[i].visible && p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool EditorFrame::EnsureTarget()
    {
        if (m_rt)
            return true;
        RECT r{};
        GetClientRect(m_hwnd, &r);
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, m_opaque ? D2D1_ALPHA_MODE_IGNORE : D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                        static_cast<float>(m_dpi), static_cast<float>(m_dpi));
        const auto hwndProps = D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(static_cast<UINT32>(r.right), static_cast<UINT32>(r.bottom)));
        if (FAILED(m_d2d->CreateHwndRenderTarget(props, hwndProps, &m_rt)))
            return false;
        SetTarget(m_rt.Get());
        if (!m_opaque)
            m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);   // no ClearType on a transparent target
        ++m_generation;
        return true;
    }

    void EditorFrame::Render()
    {
        if (!EnsureTarget())
            return;
        m_rt->BeginDraw();
        m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
        m_rt->Clear(Theme().window);
        Paint(m_rt.Get(), m_rt->GetSize());
        if (m_rt->EndDraw() == static_cast<HRESULT>(D2DERR_RECREATE_TARGET))
        {
            SetTarget(nullptr);
            m_rt.Reset();
            Invalidate();
        }
    }

    LRESULT CALLBACK EditorFrame::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            auto* self = static_cast<EditorFrame*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            self->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<EditorFrame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        if (msg == WM_NCDESTROY)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->m_hwnd = nullptr;
            delete self;
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        return self->Handle(msg, wParam, lParam);
    }

    LRESULT EditorFrame::Handle(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            BeginPaint(m_hwnd, &ps);
            Render();
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            if (m_rt)
                m_rt->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
            Layout(ClientDip());
            Invalidate();
            break;
        case WM_DPICHANGED:
        {
            m_dpi = HIWORD(wParam);
            if (m_rt)
                m_rt->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
            const auto* r = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Layout(ClientDip());
            OnDpiChanged();
            Invalidate();
            return 0;
        }
        case WM_GETMINMAXINFO:
        {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            RECT r{ 0, 0, MulDiv(m_minDip.cx, static_cast<int>(m_dpi), 96), MulDiv(m_minDip.cy, static_cast<int>(m_dpi), 96) };
            AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, m_dpi);
            info->ptMinTrackSize = { r.right - r.left, r.bottom - r.top };
            return 0;
        }
        case WM_SETTINGCHANGE:   // light or dark ("ImmersiveColorSet")
        case WM_THEMECHANGED:
        case WM_DWMCOLORIZATIONCOLORCHANGED:   // the accent colour
            LoadColors();
            Invalidate();
            break;
        case WM_MOUSEMOVE:
        {
            const int hot = ButtonAt(DipFromLParam(lParam));
            if (hot != m_hot)
            {
                m_hot = hot;
                Invalidate();
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hwnd, 0 };
                TrackMouseEvent(&track);
            }
            if (m_pressed >= 0)
                return 0;
            break;
        }
        case WM_MOUSELEAVE:
            if (m_hot >= 0)
            {
                m_hot = -1;
                Invalidate();
            }
            break;
        case WM_LBUTTONDOWN:
        {
            const int at = ButtonAt(DipFromLParam(lParam));
            if (at >= 0)
            {
                if (m_buttons[static_cast<size_t>(at)].enabled)
                {
                    m_pressed = at;
                    SetCapture(m_hwnd);
                    Invalidate();
                }
                return 0;
            }
            break;
        }
        case WM_LBUTTONUP:
            if (m_pressed >= 0)
            {
                const int pressed = m_pressed;
                m_pressed = -1;
                ReleaseCapture();
                Invalidate();
                if (ButtonAt(DipFromLParam(lParam)) == pressed && m_buttons[static_cast<size_t>(pressed)].enabled)
                    if (auto action = m_buttons[static_cast<size_t>(pressed)].action)
                        action();   // may close the window: nothing after this touches members
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            if (m_pressed >= 0)
            {
                m_pressed = -1;
                Invalidate();
            }
            break;
        case WM_CLOSE:
            RequestClose();   // may delete this
            return 0;
        default:
            break;
        }
        LRESULT result = 0;
        if (OnMessage(msg, wParam, lParam, result))
            return result;
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}
