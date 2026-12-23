#include "PanelModel.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>

namespace sd::panel
{
    namespace
    {
        // Windows' (Island.cpp).
        constexpr float kLeaveMs = 220.f;
        constexpr float kSizeTauMs = 60.f;
        constexpr float kContentMs = 180.f;
        constexpr float kBarTauMs = 120.f;
        constexpr float kSuccessMs = 2000.f;    // a success goes after this long
        constexpr float kCarryMs = 5000.f;      // one whose files can be carried on stays a little longer
        constexpr float kFailureMs = 12000.f;   // a failure longer still (or until clicked)

        bool Inside(const D2D1_RECT_F& r, D2D1_POINT_2F at)
        {
            return at.x >= r.left && at.x < r.right && at.y >= r.top && at.y < r.bottom;
        }
    }

    void PanelModel::SetLook(const Look& look)
    {
        m_look = look;
        m_room = RoomFor(look.scale, look.workWidth);
    }

    PanelState PanelModel::State() const
    {
        return PanelState{
            .palette = m_look.palette,
            .style = m_look.style,
            .scale = m_look.scale,
            .maxContent = m_room.maxContent,
            .view = m_view,
            .rings = m_rings,
            .title = m_title,
            .subtitle = m_subtitle,
            .total = m_total,
            .done = m_done,
            .bar = m_bar,
            .spin = m_spin,
            .canCancel = static_cast<bool>(m_onCancel),
            .cancelled = m_cancelled,
            .overCancel = m_overCancel,
            .outcome = m_outcome,
            .actions = m_actions,
            .buttons = m_buttons,
            .buttonDone = m_buttonDone,
            .overButton = m_overButton,
            .over = m_over,
            .centreX = m_room.width / 2.f,
            .pad = m_room.pad,
            .width = m_w,
            .height = m_h,
            .contentT = m_contentT,
        };
    }

    D2D1_RECT_F PanelModel::Pill() const
    {
        const auto state = State();
        const float w = ContentWidth(m_painter, state), h = ContentHeight(state), x = state.centreX - w / 2.f;
        return { x, m_room.pad, x + w, m_room.pad + h };
    }

    void PanelModel::Present(View view)
    {
        const bool fresh = m_view == View::Hidden;
        m_view = view;
        m_leaving = false;
        m_spots = {};
        m_contentT = m_look.motion ? 0.f : 1.f;
        const auto state = State();
        const float w = ContentWidth(m_painter, state), h = ContentHeight(state);
        if (fresh)
        {
            // It starts as a small pill and grows to its content's size.
            m_openT = 0.f;
            m_w = 2.f * h;
            m_h = h;
        }
        if (!m_look.motion)
        {
            m_openT = 1.f;
            m_w = w;
            m_h = h;
        }
    }

    void PanelModel::ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel)
    {
        m_title = title;
        m_total = total;
        m_done = 0.0;
        m_bar = 0.f;
        m_onCancel = std::move(onCancel);
        m_cancelled = m_overCancel = m_dragging = false;
        Present(View::Progress);
    }

    void PanelModel::SetProgress(double done)
    {
        m_done = std::clamp(done, 0.0, static_cast<double>(m_total));
        if (!m_look.motion)
            m_bar = m_total ? static_cast<float>(m_done / static_cast<double>(m_total)) : 0.f;
    }

    void PanelModel::ShowResult(TopPanel::Outcome outcome, const std::wstring& title, const std::wstring& subtitle, TopPanel::ResultActions actions)
    {
        m_outcome = outcome;
        m_title = title;
        m_subtitle = subtitle;
        m_actions = std::move(actions);
        m_buttons = ButtonsFor(m_actions);
        std::fill(std::begin(m_buttonDone), std::end(m_buttonDone), false);
        m_overButton = -1;
        m_over = m_dragging = false;
        m_onCancel = nullptr;   // the job is over
        m_cancelled = m_overCancel = false;
        m_shownMs = 0.f;
        Present(View::Result);
    }

    void PanelModel::Retract()
    {
        if (m_view == View::Hidden || m_leaving)
            return;
        m_leaving = true;
        m_leaveT = 0.f;
        if (!m_look.motion)
        {
            m_view = View::Hidden;
            m_leaving = false;
        }
    }

    int PanelModel::ButtonAt(D2D1_POINT_2F at) const
    {
        for (size_t i = 0; i < m_spots.buttons.size(); ++i)
            if (Inside(m_spots.buttons[i], at))
                return static_cast<int>(i);
        return -1;
    }

    void PanelModel::PointerAt(std::optional<D2D1_POINT_2F> at)
    {
        const bool on = at && !m_leaving && Inside(Pill(), *at);
        m_overCancel = on && m_view == View::Progress && m_onCancel && m_spots.cancel && Inside(*m_spots.cancel, *at);
        m_over = on && m_view == View::Result;
        m_overButton = m_over ? ButtonAt(*at) : -1;
    }

    void PanelModel::Click(D2D1_POINT_2F at)
    {
        PointerAt(at);
        if (m_overCancel)
        {
            // Stop the job; its result (what was finished before) replaces this when it arrives.
            m_cancelled = true;
            m_overCancel = false;
            const auto cancel = std::exchange(m_onCancel, nullptr);
            cancel();
            return;
        }
        if (!m_over)
            return;
        if (m_overButton >= 0)
        {
            Run(static_cast<size_t>(m_overButton));
            return;
        }
        // A failure only goes away ("Click to dismiss"); anything else shows its files.
        const auto reveal = m_outcome != TopPanel::Outcome::Failure ? m_actions.reveal : nullptr;   // a copy: it may show another result
        Retract();
        if (reveal)
            reveal();
    }

    void PanelModel::Run(size_t i)
    {
        if (i >= m_buttons.size() || m_buttonDone[i])
            return;
        switch (m_buttons[i])
        {
        case Button::Open:
        case Button::Reveal:
        {
            const auto run = m_buttons[i] == Button::Open ? m_actions.open : m_actions.reveal;
            Retract();
            run();
            return;
        }
        case Button::Float:
        case Button::Copy:
            m_subtitle = (m_buttons[i] == Button::Float ? m_actions.toShelf : m_actions.copy)();
            m_buttonDone[i] = true;
            m_shownMs = 0.f;
            return;
        case Button::Dismiss:
            Retract();
            return;
        }
    }

    bool PanelModel::CanDragFrom(D2D1_POINT_2F at) const
    {
        return m_view == View::Result && !m_leaving && m_actions.drag && Inside(Pill(), at) && ButtonAt(at) < 0;
    }

    void PanelModel::Dragging(bool on)
    {
        if (m_dragging && !on)
            Retract();
        m_dragging = on;
    }

    bool PanelModel::Tick(float ms)
    {
        if (m_view == View::Hidden)
            return false;
        if (m_leaving)
        {
            m_leaveT = std::min(1.f, m_leaveT + ms / kLeaveMs);
            if (m_leaveT >= 1.f)
            {
                m_leaving = false;
                m_view = View::Hidden;
                return false;
            }
        }
        if (m_look.motion)
        {
            const auto approach = [ms](float& value, float target, float tau) { Approach(value, target, ms, tau, 0.002f * std::max(1.f, std::abs(target))); };
            const auto state = State();
            m_openT = std::min(1.f, m_openT + ms / kContentMs);
            m_contentT = std::min(1.f, m_contentT + ms / kContentMs);
            approach(m_w, ContentWidth(m_painter, state), kSizeTauMs);
            approach(m_h, ContentHeight(state), kSizeTauMs);
            approach(m_bar, m_total ? static_cast<float>(m_done / static_cast<double>(m_total)) : 0.f, kBarTauMs);
            m_spin = std::fmod(m_spin + ms * 0.36f, 360.f);   // one turn a second
        }
        if (m_view == View::Result && !m_leaving)
        {
            // Never from under the mouse.
            m_shownMs = m_over || m_dragging ? 0.f : m_shownMs + ms;
            if (m_shownMs >= (m_outcome != TopPanel::Outcome::Success ? kFailureMs : m_actions.Any() ? kCarryMs : kSuccessMs))
                Retract();
        }
        return m_view != View::Hidden;
    }

    float PanelModel::Opacity() const
    {
        return theme::EaseOutCubic(m_openT) * (m_leaving ? 1.f - theme::EaseInOutCubic(m_leaveT) : 1.f);
    }

    void PanelModel::Draw()
    {
        if (m_view != View::Hidden)
            m_spots = DrawPanel(m_painter, State());
    }

    std::wstring PanelModel::Spoken() const
    {
        switch (m_view)
        {
        case View::Progress: return m_cancelled ? std::format(L"{}, cancelling", m_title) : m_title;
        case View::Result: return m_subtitle.empty() ? m_title : std::format(L"{}. {}", m_title, m_subtitle);
        default: return {};
        }
    }
}
