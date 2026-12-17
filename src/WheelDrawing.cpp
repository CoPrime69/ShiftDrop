#include "WheelDrawing.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace sd::theme;

namespace sd::wheel
{
    namespace
    {
        constexpr float kGapDip = kTileGapDip;   // straight gap between tiles
        constexpr float kCornerDip = 6.f;      // tile corner rounding
        constexpr float kPushDip = 3.f;        // a hovered tile also moves out along its centre line by this much
        constexpr float kInnerLiftDip = 2.f;   // on two rings the inner ring lifts less, so it stays off the outer one
        constexpr float kInnerPushDip = 1.f;

        // The badge: the centre's two styles (kCentreMainDip and kCentreDetailDip), in a pill.
        constexpr float kBadgeLineDip = 26.f;
        constexpr float kBadgePadDip = 9.f, kBadgeVPadDip = 3.f;
        constexpr float kBadgeMaxDip = 210.f;

        constexpr Painter::Font kIconFont{ .face = Painter::Font::Face::Icon, .dip = kIconDip, .ellipsis = true };
        constexpr Painter::Font kMainTwoLines{ .dip = kCentreMainDip, .semibold = true, .wraps = true };
        constexpr Painter::Font kNameFont{ .dip = kLabelDip, .semibold = true, .ellipsis = true };   // the placeholder's

        constexpr D2D1_COLOR_F kBlack{ 0.f, 0.f, 0.f, 1.f }, kClear{ 0.f, 0.f, 0.f, 0.f };

        // The highlighted slice's detail, or a dimmed one's reason.
        std::wstring BadgeDetail(const WheelState& w)
        {
            if (Selectable(w.shown, w.hot))
            {
                const auto& slice = w.shown[static_cast<size_t>(w.hot)];
                return slice.detail.empty() ? slice.label : slice.detail;
            }
            if (Explains(w.shown, w.hot))
                return w.shown[static_cast<size_t>(w.hot)].detail;
            return {};
        }
    }

    bool Selectable(const std::vector<WheelSlice>& shown, int slot)
    {
        return slot >= 0 && slot < static_cast<int>(shown.size()) && shown[static_cast<size_t>(slot)].enabled;
    }

    bool Explains(const std::vector<WheelSlice>& shown, int slot)
    {
        return slot >= 0 && slot < static_cast<int>(shown.size()) && !shown[static_cast<size_t>(slot)].enabled &&
               !shown[static_cast<size_t>(slot)].detail.empty();
    }

    D2D1_SIZE_F BadgeSize(Painter& painter, const WheelState& state)
    {
        const float s = state.scale;
        float w = std::ceil(painter.TextWidth(state.centerText, kMainFont)) / s;
        if (Selectable(state.shown, state.hot) && !state.shown[static_cast<size_t>(state.hot)].headline.empty())
            w = std::max(w, std::ceil(painter.TextWidth(state.shown[static_cast<size_t>(state.hot)].headline, kMainFont)) / s);
        const float inner = kBadgeMaxDip - 2.f * kBadgePadDip;
        w = std::min(w, inner);
        float h = kBadgeLineDip;
        if (const auto detail = BadgeDetail(state); !detail.empty())
        {
            const auto size = painter.TextSize(detail, kDetailFont, inner * s);
            w = std::max(w, std::min(inner, size.width / s));
            h += size.height / s;
        }
        return { w + 2.f * kBadgePadDip, h + 2.f * kBadgeVPadDip };
    }

    D2D1_POINT_2F WheelDrawing::Polar(float radius, float degrees) const
    {
        const float rad = degrees * std::numbers::pi_v<float> / 180.f;
        return { m_state->centre.x + radius * std::sin(rad), m_state->centre.y - radius * std::cos(rad) };
    }

    std::shared_ptr<Painter::Shape> WheelDrawing::Keep(uint64_t key, std::shared_ptr<Painter::Shape> shape)
    {
        if (shape)   // one that could not be made is tried again on the next frame
            m_tiles[key] = shape;
        return shape;
    }

    // One tile: an annular sector with a constant-width gap to its neighbours and rounded corners.
    // Cached, because only the hovered tile changes size from frame to frame.
    std::shared_ptr<Painter::Shape> WheelDrawing::Tile(size_t count, size_t index, float inner, float outer)
    {
        const uint64_t key = (static_cast<uint64_t>(count) << 56) | (static_cast<uint64_t>(index) << 48) |
                             (static_cast<uint64_t>(std::lround(inner * 4.f)) << 24) | static_cast<uint64_t>(std::lround(outer * 4.f));
        if (auto it = m_tiles.find(key); it != m_tiles.end())
            return it->second;

        const float corner = kCornerDip * m_state->scale;
        if (count == 1)
        {
            // A single slice is the whole ring: two circles, the inner one a hole.
            std::vector<Painter::Figure> circles;
            for (const float r : { outer, inner })
                circles.push_back({ Polar(r, 0.f), { { Polar(r, 180.f), r }, { Polar(r, 360.f), r } } });
            return Keep(key, m_painter->MakeShape(circles));
        }
        // Each side is a line kGap/2 from the radial line (not a radius), so the gap has the same width
        // all along. Every corner is a circle of radius `corner` tangent to both edges it joins.
        const float span = 360.f / static_cast<float>(count);
        const float a0 = static_cast<float>(index) * span - span / 2.f, a1 = a0 + span;
        const float g = kGapDip * m_state->scale / 2.f;
        const float c = std::min(corner, (outer - inner) / 2.f - 0.5f);
        constexpr float kDeg = 180.f / std::numbers::pi_v<float>;
        if (c <= 0.f || inner + c <= g + c)
            return nullptr;
        // A point `along` the radial line at angle a, `side` across it (positive = toward larger angles).
        const auto at = [&](float a, float along, float side) {
            const float rad = a / kDeg;
            return D2D1_POINT_2F{ m_state->centre.x + along * std::sin(rad) + side * std::cos(rad),
                                  m_state->centre.y - along * std::cos(rad) + side * std::sin(rad) };
        };
        // Corner circles: tangent to the outer arc from inside (centre at outer - c) or to the inner arc
        // from outside (centre at inner + c), and to the side line (centre g + c away from the radial).
        const float outerC = outer - c, innerC = inner + c;
        const float dOut = std::asin((g + c) / outerC) * kDeg, dIn = std::asin((g + c) / innerC) * kDeg;
        const float lOut = std::sqrt(outerC * outerC - (g + c) * (g + c));   // tangent point along the side
        const float lIn = std::sqrt(innerC * innerC - (g + c) * (g + c));
        const bool outerLarge = (span - 2.f * dOut) > 180.f, innerLarge = (span - 2.f * dIn) > 180.f;

        const Painter::Figure tile{ Polar(outer, a0 + dOut),
                                    {
                                        { Polar(outer, a1 - dOut), outer, true, outerLarge },
                                        { at(a1, lOut, -g), c },
                                        { at(a1, lIn, -g) },
                                        { Polar(inner, a1 - dIn), c },
                                        { Polar(inner, a0 + dIn), inner, false, innerLarge },
                                        { at(a0, lIn, g), c },
                                        { at(a0, lOut, g) },
                                        { Polar(outer, a0 + dOut), c },
                                    } };
        return Keep(key, m_painter->MakeShape({ &tile, 1 }));
    }

    void WheelDrawing::Slices(const std::vector<WheelSlice>& slices, const std::vector<FittedLabel>& fits, const Layout& layout,
                              const std::vector<float>& hotT, float alpha, float rotation)
    {
        const auto& w = *m_state;
        auto& p = *m_painter;
        const size_t n = std::min({ slices.size(), fits.size(), layout.slots.size() });
        if (n == 0 || alpha <= 0.f)
            return;
        p.Save();
        p.Turn(rotation, w.centre);

        const float s = w.scale;
        // Draw the hovered tile last so its lift overlaps its neighbours cleanly.
        std::vector<size_t> order(n);
        for (size_t i = 0; i < n; ++i)
            order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return (a < hotT.size() ? hotT[a] : 0.f) < (b < hotT.size() ? hotT[b] : 0.f);
        });
        for (const size_t i : order)
        {
            const auto& slice = slices[i];
            const auto& slot = layout.slots[i];
            const int si = static_cast<int>(i);
            const float t = i < hotT.size() && slice.enabled ? hotT[i] : 0.f;
            const float e = EaseOutCubic(t);
            const float mid = layout.MidDeg(si);
            const auto band = layout.BandOf(si);
            const float tileIn = std::round(band.inner * s), tileOut = std::round(band.outer * s);
            // The hovered tile lifts: it grows outward and moves out along its centre line (less on
            // the inner of two rings, which would otherwise touch the outer one).
            const bool innerOfTwo = layout.rings == 2 && slot.ring == 0;
            const float push = (innerOfTwo ? kInnerPushDip : kPushDip) * s * e;
            const float rad = mid * std::numbers::pi_v<float> / 180.f;
            const float outer = tileOut + (innerOfTwo ? kInnerLiftDip : kLiftDip) * s * e;
            const auto tile = Tile(static_cast<size_t>(slot.count), static_cast<size_t>(slot.index), tileIn, outer);
            if (!tile)
                continue;
            p.Save();
            p.Move(push * std::sin(rad), -push * std::cos(rad));
            p.FillShape(*tile, w.palette.tile, alpha);
            if (t > 0.001f)
                // Accent fill, a little lighter toward the rim.
                p.FillShape(*tile, { 0.f, w.palette.accentHi }, { 1.f, w.palette.accent }, Polar(outer, mid), Polar(tileIn, mid), t * alpha);
            p.OutlineShape(*tile, w.palette.tileLine, alpha * (1.f - t), 1.f);

            // Icon above the label, or the label alone (format names, sizes), where FitLabels found
            // room for it in this tile: one style everywhere, on one line or two. The hovered tile's
            // label moves along its tile out from under the drag picture.
            const auto& fit = fits[i];
            float radius = fit.radius;
            if (t > 0.f && &slices == &w.shown && w.picture)
                radius += (ClearOfPicture(layout, si, fit, *w.picture) - fit.radius) * e;
            const auto at = Polar(radius * s + 2.f * s * e, mid);
            const auto colour = slice.enabled ? Mix(w.palette.text, w.palette.textOnAccent, t) : w.palette.textDim;
            if (slice.icon)
            {
                const float iy = at.y + fit.iconDy * s, ih = 0.75f * kIconDip * s;
                const D2D1_RECT_F box{ at.x - ih, iy - ih, at.x + ih, iy + ih };
                p.Save();
                if (slice.mirrorIcon)
                    p.Scale(-1.f, 1.f, { at.x, iy });
                p.Text(std::wstring(1, slice.icon), kIconFont, box, colour, alpha);
                p.Restore();
            }
            // The lines were measured to fit; the wide box only keeps them from wrapping.
            const float half = tileOut, lineHalf = 0.75f * kLabelDip * s;
            for (size_t k = 0; k < fit.lines.size() && k < fit.lineDy.size(); ++k)
            {
                const float ly = at.y + fit.lineDy[k] * s;
                p.Text(fit.lines[k], kLabelFont, { at.x - half, ly - lineHalf, at.x + half, ly + lineHalf }, colour, alpha);
            }
            p.Restore();
        }
        p.Restore();
    }

    void WheelDrawing::Centre()
    {
        const auto& w = *m_state;
        auto& p = *m_painter;
        const float s = w.scale;
        const auto c = w.centre;
        p.FillCircle(c, w.inner, w.palette.centre);
        p.OutlineCircle(c, w.inner - 0.5f, w.palette.centreLine, 1.f);

        const float width = 2.f * w.inner - 8.f * s;
        float detailT = 0.f;
        if (w.detail >= 0 && static_cast<size_t>(w.detail) < w.hotT.size())
            detailT = w.hotT[static_cast<size_t>(w.detail)];

        // With the drag picture over the middle, the text is in the badge beside it instead (Badge).
        const float shown = 1.f - w.badgeT;

        // The main line: the count (or a size), crossfading to the hovered slice's headline when it has one.
        const D2D1_RECT_F upper{ c.x - width / 2, c.y + kMainTopDip * s, c.x + width / 2, c.y + kMainBottomDip * s };
        const std::wstring* headline = nullptr;
        if (w.detail >= 0 && static_cast<size_t>(w.detail) < w.shown.size() && !w.shown[static_cast<size_t>(w.detail)].headline.empty())
            headline = &w.shown[static_cast<size_t>(w.detail)].headline;
        CentreLine(w.centerText, upper, (headline ? 1.f - detailT : 1.f) * shown);
        if (headline && detailT > 0.f)
            CentreLine(*headline, upper, detailT * shown);

        // Under it the detail: the wheel's name, crossfading to the hovered slice's detail, or to why a
        // dimmed slice can't be used ("Needs HEIF Image Extensions").
        const D2D1_RECT_F lower{ c.x - width / 2, c.y + kDetailTopDip * s, c.x + width / 2, c.y + kDetailBottomDip * s };
        if (!w.rings.empty())
            p.Text(w.rings[static_cast<size_t>(w.ring)].title, kDetailFont, lower, w.palette.subtleText, (1.f - std::max(detailT, w.whyT)) * shown);
        if (w.whyT > 0.f && w.why >= 0 && static_cast<size_t>(w.why) < w.shown.size())
            p.Text(w.shown[static_cast<size_t>(w.why)].detail, kDetailFont, lower, w.palette.subtleText, w.whyT * shown);
        if (detailT > 0.f && w.detail >= 0 && static_cast<size_t>(w.detail) < w.shown.size())
        {
            const auto& slice = w.shown[static_cast<size_t>(w.detail)];
            p.Text(slice.detail.empty() ? slice.label : slice.detail, kDetailFont, lower, w.palette.subtleText, detailT * shown);
        }

        // Dots: one per wheel, the current one in the accent colour (scroll to move between them).
        const size_t n = w.rings.size();
        if (n > 1)
        {
            const float gap = 9.f * s, dotY = c.y + w.inner - 9.f * s;
            const float x0 = c.x - gap * static_cast<float>(n - 1) / 2.f;
            for (size_t i = 0; i < n; ++i)
            {
                const bool on = static_cast<int>(i) == w.ring;
                const float r = (on ? 2.6f : 2.1f) * s;
                p.FillCircle({ x0 + gap * static_cast<float>(i), dotY }, r, on ? w.palette.accentMark : w.palette.dot);
            }
        }
        Badge();
    }

    // The main line: on one line if it fits the disc, else on two (growing upward) at the same size.
    // Never smaller, never trimmed.
    void WheelDrawing::CentreLine(const std::wstring& text, const D2D1_RECT_F& line, float alpha)
    {
        if (text.empty() || alpha <= 0.f)
            return;
        const auto& colour = m_state->palette.text;
        if (std::ceil(m_painter->TextWidth(text, kMainFont)) <= line.right - line.left)
        {
            m_painter->Text(text, kMainFont, line, colour, alpha);
            return;
        }
        const float extra = kCentreMainDip * 1.25f * m_state->scale;
        m_painter->Text(text, kMainTwoLines, { line.left, line.top - extra, line.right, line.bottom }, colour, alpha);
    }

    void WheelDrawing::Badge()
    {
        const auto& state = *m_state;
        auto& p = *m_painter;
        if (state.badgeT <= 0.f)
            return;
        const float s = state.scale, a = state.badgeT;
        const auto size = BadgeSize(p, state);
        const float w = size.width * s, h = size.height * s;
        const auto at = state.badgeAt;
        const D2D1_RECT_F box{ at.x - w / 2.f, at.y - h / 2.f, at.x + w / 2.f, at.y + h / 2.f };
        const float corner = std::min(h / 2.f, 10.f * s);
        p.FillRounded(box, corner, state.palette.centre, a);
        p.OutlineRounded(box, corner, state.palette.centreLine, a, 1.f);

        float detailT = 0.f;
        if (state.detail >= 0 && static_cast<size_t>(state.detail) < state.hotT.size())
            detailT = state.hotT[static_cast<size_t>(state.detail)];
        const std::wstring* headline = nullptr;
        if (state.detail >= 0 && static_cast<size_t>(state.detail) < state.shown.size() && !state.shown[static_cast<size_t>(state.detail)].headline.empty())
            headline = &state.shown[static_cast<size_t>(state.detail)].headline;
        const float top = box.top + kBadgeVPadDip * s;
        const D2D1_RECT_F line{ box.left, top, box.right, top + kBadgeLineDip * s };
        p.Text(state.centerText, kMainFont, line, state.palette.text, a * (headline ? 1.f - detailT : 1.f));
        if (headline && detailT > 0.f)
            p.Text(*headline, kMainFont, line, state.palette.text, a * detailT);
        if (const auto detail = BadgeDetail(state); !detail.empty())
            p.Text(detail, kDetailFont, { box.left + kBadgePadDip * s, line.bottom, box.right - kBadgePadDip * s, box.bottom - kBadgeVPadDip * s },
                   state.palette.subtleText, a * std::max(detailT, state.whyT));
    }

    void WheelDrawing::Draw(Painter& painter, const WheelState& state)
    {
        m_painter = &painter;
        m_state = &state;
        auto& p = painter;
        const auto& w = state;
        const float s = w.scale;
        const auto c = w.centre;
        // Opening springs from 86% with a slight overshoot; closing shrinks a little while it fades.
        float zoom = w.motion ? 0.86f + 0.14f * Spring(w.openT) : 1.f;
        zoom *= 1.f - 0.03f * w.away;
        if (w.closing)
            // After a drop it settles in place; when the cursor left, it shrinks away a bit more.
            zoom *= 1.f - (w.dropped ? 0.04f : 0.1f) * EaseOutCubic(w.closeT);
        p.Save();
        p.Scale(zoom, zoom, c);

        // An almost invisible disc under everything keeps the gaps between tiles hit-testable, so the
        // cursor never "leaves" the wheel while crossing a gap.
        p.FillCircle(c, w.tileOut + kLiftDip * s, kBlack, 0.02f);

        // Soft shadow under the ring, slightly lower than the wheel as if lit from above.
        const float shadowR = w.tileOut + 26.f * s;
        const Painter::Stop shadow[] = {
            { 0.f, kClear },
            { (w.tileIn - 4.f * s) / shadowR, kClear },
            { (w.tileIn + 10.f * s) / shadowR, WithAlpha(w.palette.shadow, 0.55f) },
            { w.tileOut / shadowR, w.palette.shadow },
            { (w.tileOut + 9.f * s) / shadowR, WithAlpha(w.palette.shadow, 0.35f) },
            { 1.f, kClear },
        };
        p.FillCircle({ c.x, c.y + 5.f * s }, shadowR, shadow);

        const float r = w.tileOut + 4.f * s;
        if (w.style == Style::Glass)
        {
            // Frosted disc: the blurred snapshot, then the tint, then a hairline.
            const bool glass = p.FillCircleWithBackdrop(c, r);
            p.FillCircle(c, r, w.palette.glassTint, glass ? 1.f : 1.3f);
            p.OutlineCircle(c, r - 0.5f, w.palette.discLine, 1.f);
        }
        else
        {
            // Solid: the tiles sit on a plate of the theme's surface, as in the brand kit.
            p.FillCircle(c, r, w.palette.disc);
            p.OutlineCircle(c, r - 0.5f, w.palette.discLine, 1.f);
        }

        if (w.placeholder)
        {
            // Placeholder build: one plain ring and the product name; any drop on it is logged.
            if (const auto ring = Tile(1, 0, w.tileIn, w.tileOut))
                p.FillShape(*ring, w.palette.tile, 1.f);
            Centre();
            p.Text(w.placeholder, kNameFont, { c.x - w.tileOut, c.y - w.tileOut, c.x + w.tileOut, c.y - w.tileIn }, w.palette.text);
        }
        else
        {
            if (w.shown.empty())
                // Nothing applies to these files on this wheel: an empty ring keeps the shape.
                if (const auto ring = Tile(1, 0, w.tileIn, w.tileOut))
                    p.FillShape(*ring, w.palette.tile, 0.6f);
            // Switching wheels: the old tiles turn away and fade while the new ones turn in.
            if (w.switchT < 1.f)
            {
                const float e = EaseOutCubic(w.switchT);
                const float turn = 24.f * static_cast<float>(w.switchDir);
                Slices(w.prevShown, w.prevFits, w.prevLayout, {}, 1.f - e, -turn * e);
                Slices(w.shown, w.fits, w.layout, w.hotT, e, turn * (1.f - e));
            }
            else
            {
                Slices(w.shown, w.fits, w.layout, w.hotT, 1.f, 0.f);
            }
            Centre();
        }
        p.Restore();
        m_painter = nullptr;
        m_state = nullptr;
    }
}
