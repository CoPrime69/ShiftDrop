#include "Brand.h"
#include "Island.h"
#include "Log.h"
#include "PanelDrawing.h"
#include "PanelLayout.h"

#include <algorithm>
#include <cmath>
#include <format>

#include <windowsx.h>

using Microsoft::WRL::ComPtr;
using namespace sd::theme;

namespace sd
{
    namespace
    {
        constexpr wchar_t kClassName[] = L"" SD_NAME L".Island";

        constexpr float kPresenceMs = 520.f;    // spring down; settled well before the end
        constexpr float kRetractMs = 220.f;
        constexpr float kSizeTauMs = 60.f;
        constexpr float kContentMs = 180.f;
        constexpr float kTabTauMs = 55.f;
        constexpr float kBarTauMs = 120.f;
        constexpr ULONGLONG kSuccessMs = 2000;   // a success tucks away after this long
        constexpr ULONGLONG kFailureMs = 12000;  // a failure stays longer (or until clicked)
        constexpr UINT_PTR kTimerFrame = 1;

        // Carry (a result with output files): a handle to drag the file out, then Float and Copy.
        constexpr ULONGLONG kCarryMs = 5000;        // a success that can be carried stays a little longer
    }

    Island::Island(HINSTANCE instance, std::vector<WheelRing> rings, std::function<void()> onClick)
        : m_instance(instance), m_rings(std::move(rings)), m_onClick(std::move(onClick))
    {
    }

    Island::~Island() = default;

    bool Island::Create()
    {
        m_hwnd.reset(CreatePanel(m_instance, kClassName, WndProc, WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                                 SD_NAME, this, IDC_HAND));
        if (!m_hwnd || !InitGraphics())
        {
            log::Error(L"island: could not create the top panel");
            return false;
        }
        m_painter = std::make_unique<D2DPainter>(m_d2d.Get(), m_dwrite.Get(), m_textFamily, m_iconFamily);
        m_a11y = std::make_unique<a11y::TextElement>(m_hwnd.get());
        return true;
    }

    LRESULT CALLBACK Island::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Island*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg)
        {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST:
            return HTCLIENT;   // transparent pixels around the panel are already click-through
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            if (self && self->m_state == State::Result && !self->m_retracting)
                self->OnResultMouse(msg, POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            else if (self && msg != WM_LBUTTONDOWN)
                self->OnMouse(msg, POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            return 0;
        case WM_CAPTURECHANGED:
            if (self)
                self->m_pressed = false;
            return 0;
        case WM_SETCURSOR:
            // A hand over the result (it opens Explorer) and over the ×; an arrow on the rest of the progress pill.
            if (self && self->m_state == State::Progress && !self->m_cancelHover)
            {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        case WM_TIMER:
            if (self && wParam == kTimerFrame)
                self->OnFrame();
            return 0;
        case WM_GETOBJECT:
            if (LRESULT result = 0; self && self->m_a11y && self->m_a11y->OnGetObject(wParam, lParam, result))
                return result;
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    // ---- State changes ---------------------------------------------------------------------------

    void Island::Layout(HMONITOR monitor)
    {
        m_monitor = monitor;
        // The tray's Size setting and the monitor's DPI and height, as for the wheel, then larger,
        // then the Top panel size: as much of it as fits this monitor (never cut below 100%).
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(monitor, &mi);
        const float wheel = ScaleFor(monitor, m_appearance.size);
        m_scale = panel::Scale(wheel, m_panelSize);
        m_painter->SetScale(m_scale);
        const float fit = panel::FitScale(m_scale, panel::Scale(wheel), panel::NameWidths(*m_painter, m_rings, m_scale), static_cast<float>(mi.rcWork.right - mi.rcWork.left),
                                          static_cast<float>(mi.rcWork.bottom - mi.rcWork.top));
        if (fit != m_scale)
        {
            if (fit != m_fittedScale)
                log::Info(L"island: top panel size {}% does not fit this screen; drawn at {}%", panel::SizePercent(m_panelSize),
                          static_cast<int>(std::lround(100.f * fit / panel::Scale(wheel))));
            m_scale = fit;
            m_painter->SetScale(m_scale);
        }
        m_fittedScale = fit;
        Measure(static_cast<float>(mi.rcWork.right - mi.rcWork.left));
        const LONG cx = (mi.rcWork.left + mi.rcWork.right) / 2;
        m_origin = POINT{ cx - m_size.cx / 2, mi.rcWork.top + static_cast<LONG>(std::round(panel::kTopGapDip * m_scale) - m_pad) };
    }

    void Island::Measure(float workWidth)
    {
        const auto room = panel::RoomFor(m_scale, workWidth);
        m_pad = room.pad;
        m_maxContent = room.maxContent;
        m_size = SIZE{ static_cast<LONG>(room.width), static_cast<LONG>(room.height) };
    }

    void Island::SetClickThrough(bool through)
    {
        const LONG_PTR ex = GetWindowLongPtrW(m_hwnd.get(), GWL_EXSTYLE);
        SetWindowLongPtrW(m_hwnd.get(), GWL_EXSTYLE, through ? (ex | WS_EX_TRANSPARENT) : (ex & ~WS_EX_TRANSPARENT));
    }

    void Island::Present(State state, HMONITOR monitor)
    {
        if (!m_hwnd)
            return;
        const bool visible = m_state != State::Hidden;
        const bool appearing = !visible || m_retracting;
        if (appearing || monitor != m_monitor)
        {
            Layout(monitor);
            m_palette = Current(m_appearance.style);
            m_motion = AnimationsOn();
            const RECT area{ m_origin.x, m_origin.y, m_origin.x + m_size.cx, m_origin.y + m_size.cy };
            if (m_appearance.style == Style::Glass && (!visible || !EqualRect(&area, &m_backdropRect)))
            {
                // Snapshot before our window covers the area.
                if (visible)
                    ShowWindow(m_hwnd.get(), SW_HIDE);
                const int step = std::max(4, static_cast<int>(std::lround(6.f * ScaleFor(monitor, m_appearance.size))));   // as blurred as the wheel's
                m_backdropPx = CaptureBlurred(area, step);
                m_backdropStep = static_cast<float>(step);
                m_backdropRect = area;
                m_painter->SetBackdrop(nullptr, 1.f, {});   // the new one is made from these pixels
            }
            if (m_retracting)
            {
                m_presenceT = 0.15f;   // caught while tucking away: drop back down from where it is
            }
            else if (appearing)
            {
                m_presence = 0.f;
                m_presenceT = 0.f;
                m_w = 0.f;
                m_h = 0.f;
            }
        }
        m_retracting = false;
        m_state = state;
        m_contentT = 0.f;
        if (m_w == 0.f)
        {
            // Start as a small pill and grow into the content's size while it drops down.
            m_w = panel::ContentHeight(Now()) * 2.f;
            m_h = panel::ContentHeight(Now());
        }
        if (!m_motion)
        {
            m_presence = m_presenceT = m_contentT = 1.f;
            m_w = panel::ContentWidth(*m_painter, Now());
            m_h = panel::ContentHeight(Now());
        }
        // Clickable only when there is something to click: a result, or a job's ×.
        SetClickThrough(!(state == State::Result || (state == State::Progress && m_onCancel)));
        Render();
        SetWindowPos(m_hwnd.get(), HWND_TOPMOST, m_origin.x, m_origin.y, m_size.cx, m_size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        Animate();
    }

    void Island::Retract()
    {
        if (m_state == State::Hidden || m_retracting)
            return;
        SetClickThrough(true);
        if (!m_motion)
        {
            ShowWindow(m_hwnd.get(), SW_HIDE);
            m_state = State::Hidden;
            return;
        }
        m_retracting = true;
        m_presenceT = 0.f;
        Animate();
    }

    void Island::ShowSwitcher(int ring, HMONITOR monitor)
    {
        if (m_rings.empty())
            return;   // the placeholder build has a single unnamed wheel
        m_ring = ring;
        if (m_state != State::Switcher || m_retracting)
            m_tabPos = static_cast<float>(ring);
        // A finished job's result gives way to the new gesture; a job still running keeps its progress.
        if (m_state == State::Progress && !m_retracting)
            return;
        Present(State::Switcher, monitor);
    }

    void Island::SetRings(std::vector<WheelRing> rings)
    {
        m_rings = std::move(rings);
        m_ring = std::clamp(m_ring, 0, std::max(0, static_cast<int>(m_rings.size()) - 1));
        m_tabPos = static_cast<float>(m_ring);
        if (m_state == State::Switcher)
            Animate();
    }

    void Island::SetRing(int ring)
    {
        m_ring = ring;
        if (m_state == State::Switcher)
            Animate();
    }

    void Island::HideSwitcher()
    {
        if (m_state == State::Switcher)
            Retract();
    }

    void Island::ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel)
    {
        m_title = title;
        m_total = total;
        m_done = 0.0;
        m_fractional = false;
        m_onCancel = std::move(onCancel);
        m_cancelHover = false;
        m_cancelled = false;
        m_bar = 0.f;
        if (m_a11y)
            m_a11y->Announce(title, L"ShiftDrop.Progress");
        POINT pt{};
        GetCursorPos(&pt);
        Present(State::Progress, m_monitor ? m_monitor : MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
    }

    void Island::SetProgress(double done)
    {
        m_done = std::clamp(done, 0.0, static_cast<double>(m_total));
        m_fractional |= done != std::floor(done);
        if (m_state == State::Progress)
            Animate();
    }

    void Island::Pump()
    {
        // Only this window's WM_TIMER: nothing else gets to run (and re-enter) in the meantime.
        MSG m{};
        while (m_hwnd && PeekMessageW(&m, m_hwnd.get(), WM_TIMER, WM_TIMER, PM_REMOVE))
            DispatchMessageW(&m);
    }

    void Island::OnMouse(UINT msg, POINT pt)
    {
        if (m_state != State::Progress || !m_onCancel || m_cancelled)
            return;
        const auto& r = m_cancelRect;
        const bool over = msg != WM_MOUSELEAVE && pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
        if (msg == WM_MOUSELEAVE)
            m_tracking = false;
        else if (!m_tracking)
        {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd.get(), 0 };
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        if (msg == WM_LBUTTONUP && over)
        {
            // Stop the job; its result (what was finished before) replaces this panel when it arrives.
            m_cancelled = true;
            m_cancelHover = false;
            auto cancel = std::move(m_onCancel);
            m_onCancel = nullptr;
            SetClickThrough(true);
            log::Info(L"island: cancel clicked");
            cancel();
            Animate();
            return;
        }
        if (over != m_cancelHover)
        {
            m_cancelHover = over;
            Animate();
        }
    }

    // ---- Carry: drag the result out, Float, Copy -----------------------------------------------

    int Island::ActionAt(POINT pt) const
    {
        for (size_t i = 0; i < ActionCount(); ++i)
        {
            const auto& r = m_actionRects[i];
            if (pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom)
                return static_cast<int>(i);
        }
        return -1;
    }

    void Island::Run(size_t i)
    {
        if (i >= m_buttons.size() || m_actionDone[i])
            return;
        switch (m_buttons[i])
        {
        case Button::Open:
        case Button::Reveal:
        {
            // Copies: the callback may show a new result.
            const auto fn = m_buttons[i] == Button::Open ? m_actions.open : m_actions.reveal;
            Retract();
            fn();
            return;
        }
        case Button::Float:
        case Button::Copy:
            m_subtitle = (m_buttons[i] == Button::Float ? m_actions.toShelf : m_actions.copy)();
            m_actionDone[i] = true;
            m_resultSince = GetTickCount64();
            Animate();
            return;
        case Button::Dismiss:
            Retract();
            return;
        }
    }

    void Island::OnResultMouse(UINT msg, POINT pt)
    {
        if (msg == WM_MOUSELEAVE)
        {
            m_tracking = false;
            m_resultHover = false;
            m_actionHover = -1;
            Animate();
            return;
        }
        if (!m_tracking)
        {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd.get(), 0 };
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const int over = ActionAt(pt);
        if (!m_resultHover || over != m_actionHover)
        {
            m_resultHover = true;
            m_actionHover = over;
            Animate();
        }

        switch (msg)
        {
        case WM_LBUTTONDOWN:
            m_pressed = true;
            m_pressPt = pt;
            m_pressAction = over;
            SetCapture(m_hwnd.get());
            break;
        case WM_MOUSEMOVE:
            // Past the system drag distance on the chip itself: carry the outputs into another app.
            if (m_pressed && m_pressAction < 0 && m_actions.drag &&
                (std::abs(pt.x - m_pressPt.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(pt.y - m_pressPt.y) > GetSystemMetrics(SM_CYDRAG)))
            {
                m_pressed = false;
                ReleaseCapture();
                m_carrying = true;
                const auto drag = m_actions.drag;   // a copy: the callback may show a new result
                drag();
                m_carrying = false;
                Retract();
            }
            break;
        case WM_LBUTTONUP:
        {
            const bool pressed = m_pressed;
            m_pressed = false;
            ReleaseCapture();
            if (!pressed)
                break;
            if (m_pressAction >= 0)
            {
                // A button: run it if the mouse is still on it.
                if (over == m_pressAction)
                    Run(static_cast<size_t>(over));
                break;
            }
            // A failure only goes away ("Click to dismiss"); anything else shows its files.
            if (m_onClick && m_outcome != Outcome::Failure)
                m_onClick();
            Retract();
            break;
        }
        default:
            break;
        }
    }

    void Island::ShowResult(Outcome outcome, const std::wstring& title, const std::wstring& subtitle, ResultActions actions)
    {
        m_actions = std::move(actions);
        m_buttons = panel::ButtonsFor(m_actions);
        std::fill(std::begin(m_actionDone), std::end(m_actionDone), false);
        m_actionHover = m_pressAction = -1;
        m_pressed = false;
        m_resultHover = false;
        m_outcome = outcome;
        m_onCancel = nullptr;   // the job is over
        m_cancelled = false;
        m_cancelHover = false;
        m_title = title;
        m_subtitle = subtitle;
        m_resultSince = GetTickCount64();
        if (m_a11y)
            m_a11y->Announce(subtitle.empty() ? title : std::format(L"{}. {}", title, subtitle), L"ShiftDrop.Result", true);
        POINT pt{};
        GetCursorPos(&pt);
        Present(State::Result, m_monitor ? m_monitor : MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
    }

    // ---- Animation -------------------------------------------------------------------------------

    void Island::Animate()
    {
        if (!m_hwnd)
            return;
        m_frames.Start(m_hwnd.get(), kTimerFrame);   // the result timeout also runs on it
        Render();
    }

    void Island::OnFrame()
    {
        const ULONGLONG now = GetTickCount64();
        const float dt = m_frames.Tick(now);
        const auto approach = [dt](float& value, float target, float tau) {
            panel::Approach(value, target, dt, tau, 0.002f * std::max(1.f, std::abs(target)));
        };

        if (m_retracting)
        {
            m_presenceT = std::min(1.f, m_presenceT + dt / kRetractMs);
            m_presence = 1.f - EaseInOutCubic(m_presenceT);
            if (m_presenceT >= 1.f)
            {
                m_retracting = false;
                m_state = State::Hidden;
                ShowWindow(m_hwnd.get(), SW_HIDE);
                m_frames.Stop(m_hwnd.get(), kTimerFrame);
                return;
            }
        }
        else if (m_motion)
        {
            m_presenceT = std::min(1.f, m_presenceT + dt / kPresenceMs);
            m_presence = Spring(m_presenceT);
        }
        if (m_motion)
        {
            approach(m_w, panel::ContentWidth(*m_painter, Now()), kSizeTauMs);
            approach(m_h, panel::ContentHeight(Now()), kSizeTauMs);
            m_contentT = std::min(1.f, m_contentT + dt / kContentMs);
            approach(m_tabPos, static_cast<float>(m_ring), kTabTauMs);
            approach(m_bar, m_total ? static_cast<float>(m_done / static_cast<double>(m_total)) : 0.f, kBarTauMs);
            m_spin = std::fmod(m_spin + dt * 0.36f, 360.f);   // one turn a second
        }
        else
        {
            m_tabPos = static_cast<float>(m_ring);
            m_bar = m_total ? static_cast<float>(m_done / static_cast<double>(m_total)) : 0.f;
        }

        if (m_state == State::Result && !m_retracting)
        {
            if (m_resultHover || m_carrying)
                m_resultSince = now;   // never tucks away from under the mouse
            const ULONGLONG limit = m_outcome != Outcome::Success ? kFailureMs : m_actions.Any() ? kCarryMs : kSuccessMs;
            if (now - m_resultSince >= limit)
            {
                Retract();
                return;
            }
        }
        Render();

        // Keep ticking while something moves, a spinner spins, or a result waits to tuck away.
        const bool moving = m_presenceT < 1.f || m_contentT < 1.f || m_w != panel::ContentWidth(*m_painter, Now()) || m_h != panel::ContentHeight(Now()) ||
                            m_tabPos != static_cast<float>(m_ring);
        if (!moving && m_state != State::Progress && m_state != State::Result)
            m_frames.Stop(m_hwnd.get(), kTimerFrame);
    }

    // ---- Drawing ---------------------------------------------------------------------------------

    panel::PanelState Island::Now() const
    {
        return panel::PanelState{
            .palette = m_palette,
            .style = m_appearance.style,
            .scale = m_scale,
            .maxContent = m_maxContent,
            .view = m_state,
            .rings = m_rings,
            .tabPos = m_tabPos,
            .title = m_title,
            .subtitle = m_subtitle,
            .total = m_total,
            .done = m_done,
            .bar = m_bar,
            .spin = m_spin,
            .canCancel = static_cast<bool>(m_onCancel),
            .cancelled = m_cancelled,
            .overCancel = m_cancelHover,
            .outcome = m_outcome,
            .actions = m_actions,
            .buttons = m_buttons,
            .buttonDone = m_actionDone,
            .overButton = m_actionHover,
            .over = m_resultHover,
            .centreX = static_cast<float>(m_size.cx) / 2.f,
            .pad = m_pad,
            .width = m_w,
            .height = m_h,
            .presence = m_presence,
            .contentT = m_contentT,
        };
    }

    void Island::DrawPanel()
    {
        m_painter->Begin(m_rt, m_canvas->DeviceGeneration());
        if (m_appearance.style == Style::Glass)
            m_painter->SetBackdrop(&m_backdropPx, m_backdropStep, {});
        const auto spots = panel::DrawPanel(*m_painter, Now());
        if (spots.cancel)
            m_cancelRect = *spots.cancel;
        std::copy_n(spots.buttons.begin(), std::min(spots.buttons.size(), kMaxButtons), m_actionRects);
    }

    void Island::Render()
    {
        if (!m_hwnd || !m_canvas || !m_painter)
            return;
        m_rt = m_canvas->Begin(m_size);
        if (!m_rt)
            return;
        DrawPanel();
        const float opacity = m_retracting ? std::min(1.f, m_presence * 1.5f) : std::min(1.f, 0.35f + m_presenceT * 4.f);
        m_canvas->End(m_hwnd.get(), m_origin, opacity);
        m_rt = nullptr;
    }
}
