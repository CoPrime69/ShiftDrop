#include "WheelModel.h"
#include "Log.h"
#include "PanelLayout.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace sd::wheel
{
    namespace
    {
        // Animation lengths, ms, as Windows' wheel has them.
        constexpr float kOpenMs = 420.f;       // spring; it looks settled after about half of this
        constexpr float kFadeInMs = 120.f;
        constexpr float kSwitchMs = 260.f;
        constexpr float kCloseMs = 200.f;
        constexpr float kHotTauMs = 42.f;      // exponential approach for hover highlights
        constexpr float kKeyHoldPx = 2.f;      // a slice picked by key stays lit until the pointer moves more than this
        constexpr wchar_t kMoreIcon = 0xE712;  // "More" (three dots)
    }

    WheelModel::WheelModel(Painter& painter, std::vector<WheelRing> rings, Provider provider)
        : m_painter(painter), m_rings(std::move(rings)), m_provider(std::move(provider))
    {
    }

    float WheelModel::SideAt(float scale)
    {
        return 2.f * std::ceil(std::round(kOuterOutDip * scale) + kMarginDip * scale);
    }

    void WheelModel::Open(const Look& look, std::vector<std::wstring> files, int ring)
    {
        m_look = look;
        m_drawing.Forget();
        const float half = SideAt(look.scale) / 2.f;
        m_centre = { half, half };
        m_files = std::move(files);
        m_chosen.clear();
        m_closing = m_ran = false;
        m_closeT = 0.f;
        m_prevShown.clear();
        m_prevFits.clear();
        m_prevLayout = {};
        m_ring = std::clamp(ring, 0, std::max(0, static_cast<int>(m_rings.size()) - 1));
        if (!m_rings.empty() && m_rings[static_cast<size_t>(m_ring)].fallThrough && !HasActions(m_ring))
            for (int r = 0; r < static_cast<int>(m_rings.size()); ++r)
                if (r != m_ring && HasActions(r))
                {
                    log::Info(L"wheel: nothing on {} applies; opening {}", m_rings[static_cast<size_t>(m_ring)].title, m_rings[static_cast<size_t>(r)].title);
                    m_ring = r;
                    break;
                }
        m_content = m_provider(m_files, m_ring);
        Arrange(0);
        m_pointer = m_centre;
        m_keyHot = false;
        m_hot = kCentre;
        m_detail = m_why = -1;
        m_whyT = 0.f;
        m_switchT = 1.f;
        m_openT = look.motion ? 0.f : 1.f;
    }

    void WheelModel::Arrange(int page)
    {
        m_layout = wheel::Arrange(m_content.slices.size(), page);
        m_shown.clear();
        for (int i = 0; i < static_cast<int>(m_layout.slots.size()); ++i)
        {
            if (m_layout.IsMore(i))
                m_shown.push_back(WheelSlice{ L"More", L"", true, kMoreIcon, false, std::format(L"Page {} of {}", m_layout.page + 1, m_layout.pages) });
            else
                m_shown.push_back(m_content.slices[static_cast<size_t>(m_layout.ContentIndex(i))]);
        }
        m_hotT.assign(m_shown.size(), 0.f);
        std::vector<LabelSpec> labels;
        for (const auto& slice : m_shown)
            labels.push_back(LabelSpec{ slice.label, slice.icon ? LabelStyle::Icon : LabelStyle::Name });
        m_fits = FitLabels(m_layout, labels, [this](const std::wstring& text) { return m_painter.TextWidth(text, kLabelFont) / m_look.scale; });
        for (size_t i = 0; i < m_fits.size(); ++i)
            if (!m_fits[i].fits)
                log::Warn(L"wheel: label '{}' does not fit its tile on two lines; its recipe needs a shorter label", labels[i].text);
    }

    int WheelModel::SlotAt(D2D1_POINT_2F at) const
    {
        const float x = at.x - m_centre.x, y = at.y - m_centre.y, s = m_look.scale;
        const float degrees = std::atan2(x, -y) * 180.f / std::numbers::pi_v<float>;
        return HitSlot(m_layout, std::hypot(x, y) / s, degrees < 0.f ? degrees + 360.f : degrees, kLiftDip);
    }

    void WheelModel::SetHot(int slot)
    {
        if (slot == m_hot)
            return;
        m_hot = slot;
        if (Selectable(m_shown, slot))
            m_detail = slot;
        else if (Explains(m_shown, slot))
            m_why = slot;
        Settle();
    }

    void WheelModel::PointerAt(D2D1_POINT_2F at)
    {
        m_pointer = at;
        if (m_closing || (m_keyHot && std::abs(at.x - m_keyAnchor.x) <= kKeyHoldPx && std::abs(at.y - m_keyAnchor.y) <= kKeyHoldPx))
            return;
        m_keyHot = false;
        SetHot(SlotAt(at));
    }

    int WheelModel::NextRing(int step) const
    {
        const int n = static_cast<int>(m_rings.size());
        return n < 2 ? m_ring : (m_ring + (step > 0 ? 1 : n - 1)) % n;
    }

    bool WheelModel::HasActions(int ring) const
    {
        const auto content = m_provider(m_files, ring);
        return content.explains || std::any_of(content.slices.begin(), content.slices.end(), [](const WheelSlice& s) { return s.enabled; });
    }

    void WheelModel::Scroll(int step)
    {
        if (m_closing || step == 0)
            return;
        if (const int ring = NextRing(step); ring != m_ring)
            SwitchTo(ring, step);
    }

    void WheelModel::Turn(int direction)
    {
        m_detail = m_why = -1;
        m_whyT = 0.f;
        m_switchDir = direction;
        m_switchT = m_look.motion ? 0.f : 1.f;
    }

    void WheelModel::SwitchTo(int ring, int direction)
    {
        m_ring = ring;
        m_prevLayout = m_layout;
        m_prevShown = m_shown;
        m_prevFits = m_fits;
        m_content = m_provider(m_files, m_ring);
        Arrange(0);
        Turn(direction);
        // A keyboard user lands on the new section's first slice; a mouse user on whatever is under the pointer.
        std::vector<bool> selectable;
        for (const auto& slice : m_shown)
            selectable.push_back(slice.enabled);
        const int first = keynav::FirstSelectable(m_layout, selectable);
        const int to = m_keyHot ? (first >= 0 ? first : kCentre) : SlotAt(m_pointer);
        m_hot = kOutside;   // so it is picked anew even in the same place
        SetHot(to);
    }

    void WheelModel::NextPage()
    {
        if (m_layout.pages < 2)
            return;
        m_prevLayout = m_layout;
        m_prevShown = m_shown;
        m_prevFits = m_fits;
        Arrange(m_layout.page + 1);
        Turn(1);
        // Enter on "More" keeps the highlight on "More", so Enter again turns the next page.
        int more = -1;
        for (int i = 0; i < static_cast<int>(m_shown.size()); ++i)
            if (m_layout.IsMore(i))
                more = i;
        const int to = m_keyHot ? more : SlotAt(m_pointer);
        m_hot = kOutside;
        SetHot(to);
    }

    void WheelModel::Press(keynav::Key key)
    {
        if (m_closing)
            return;
        std::vector<bool> selectable;
        for (const auto& slice : m_shown)
            selectable.push_back(slice.enabled);
        const auto move = keynav::Navigate(m_layout, selectable, m_hot >= 0 ? m_hot : -1, key);
        if (move.wheel == 0 && move.slot < 0)
            return;
        m_keyHot = true;
        m_keyAnchor = m_pointer;
        if (move.wheel != 0)
            Scroll(move.wheel);
        else
            SetHot(move.slot);
    }

    WheelModel::Outcome WheelModel::Pick(int slot)
    {
        if (!Selectable(m_shown, slot))
            return Outcome::Stays;   // a dimmed slice
        if (m_layout.IsMore(slot))
        {
            NextPage();
            return Outcome::Stays;
        }
        SetHot(slot);
        m_chosen = m_shown[static_cast<size_t>(slot)].actionId;
        BeginClose(true);   // fades out with the chosen slice still lit
        return Outcome::Runs;
    }

    WheelModel::Outcome WheelModel::Click(D2D1_POINT_2F at)
    {
        if (m_closing)
            return Outcome::Stays;
        PointerAt(at);
        if (m_hot < 0)
        {
            Cancel();
            return Outcome::Cancelled;
        }
        return Pick(m_hot);
    }

    WheelModel::Outcome WheelModel::Enter()
    {
        if (m_closing || m_hot < 0)
            return Outcome::Stays;
        m_keyHot = true;
        m_keyAnchor = m_pointer;
        return Pick(m_hot);
    }

    void WheelModel::Cancel()
    {
        if (!m_closing)
            BeginClose(false);
    }

    void WheelModel::BeginClose(bool ran)
    {
        m_closing = true;
        m_ran = ran;
        m_closeT = m_look.motion ? 0.f : 1.f;
    }

    void WheelModel::Settle()
    {
        if (m_look.motion)
            return;
        for (size_t i = 0; i < m_hotT.size(); ++i)
            m_hotT[i] = static_cast<int>(i) == m_hot && Selectable(m_shown, m_hot) ? 1.f : 0.f;
        m_whyT = m_hot == m_why && Explains(m_shown, m_hot) ? 1.f : 0.f;
    }

    bool WheelModel::Tick(float ms)
    {
        if (!m_look.motion)
            return false;
        m_openT = std::min(1.f, m_openT + ms / kOpenMs);
        m_switchT = std::min(1.f, m_switchT + ms / kSwitchMs);
        bool moving = m_openT < 1.f || m_switchT < 1.f;
        for (size_t i = 0; i < m_hotT.size(); ++i)
        {
            const float target = static_cast<int>(i) == m_hot && Selectable(m_shown, m_hot) ? 1.f : 0.f;
            panel::Approach(m_hotT[i], target, ms, kHotTauMs, 0.004f);
            moving |= m_hotT[i] != target;
        }
        const float why = m_hot == m_why && Explains(m_shown, m_hot) ? 1.f : 0.f;
        panel::Approach(m_whyT, why, ms, kHotTauMs, 0.004f);
        moving |= m_whyT != why;
        if (m_closing)
        {
            m_closeT = std::min(1.f, m_closeT + ms / kCloseMs);
            return m_closeT < 1.f;
        }
        return moving;
    }

    float WheelModel::Opacity() const
    {
        if (m_closing)
            return 1.f - theme::EaseOutCubic(m_closeT);
        return m_look.motion ? std::max(0.1f, theme::EaseOutCubic(m_openT * kOpenMs / kFadeInMs)) : 1.f;
    }

    WheelState WheelModel::State() const
    {
        return WheelState{
            .palette = m_look.palette,
            .style = m_look.style,
            .scale = m_look.scale,
            .centre = m_centre,
            .inner = std::round(kCentreDip * m_look.scale),
            .tileIn = std::round(kInnerInDip * m_look.scale),
            .tileOut = std::round(m_layout.OuterEdge() * m_look.scale),
            .rings = m_rings,
            .ring = m_ring,
            .centerText = m_content.centerText,
            .layout = m_layout,
            .shown = m_shown,
            .fits = m_fits,
            .hotT = m_hotT,
            .prevLayout = m_prevLayout,
            .prevShown = m_prevShown,
            .prevFits = m_prevFits,
            .switchT = m_switchT,
            .switchDir = m_switchDir,
            .hot = m_hot,
            .detail = m_detail,
            .why = m_why,
            .whyT = m_whyT,
            .motion = m_look.motion,
            .openT = m_openT,
            .closing = m_closing,
            .closeT = m_closeT,
            .dropped = m_ran,
        };
    }

    void WheelModel::Draw()
    {
        m_drawing.Draw(m_painter, State());
    }

    std::wstring WheelModel::Title() const
    {
        std::wstring title = static_cast<size_t>(m_ring) < m_rings.size() ? m_rings[static_cast<size_t>(m_ring)].title : std::wstring();
        if (m_layout.pages > 1)
            title += std::format(L"{}page {} of {}", title.empty() ? L"" : L", ", m_layout.page + 1, m_layout.pages);
        return title;
    }

    std::wstring WheelModel::Spoken() const
    {
        if (m_hot < 0 || static_cast<size_t>(m_hot) >= m_shown.size())
            return m_content.centerText;
        const auto& s = m_shown[static_cast<size_t>(m_hot)];
        if (!s.enabled)
            return s.label + (s.detail.empty() ? std::wstring(L", not available") : L", not available: " + s.detail);
        // The label, then what the centre shows for it; a detail that starts with the label stands alone.
        std::wstring out = s.label;
        for (const auto* part : { &s.headline, &s.detail })
            if (!part->empty())
                out = part->starts_with(out) ? *part : out + L", " + *part;
        return out;
    }
}
