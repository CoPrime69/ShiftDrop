#include "PanelDrawing.h"
#include "Accent.h"

#include <algorithm>
#include <cmath>
#include <format>

using namespace sd::theme;

namespace sd::panel
{
    namespace
    {
        constexpr wchar_t kGlyphCheck = 0xE73E;     // CheckMark
        constexpr wchar_t kGlyphWarning = 0xE7BA;   // Warning
        constexpr wchar_t kGlyphError = 0xE783;     // Error (a circled !)
        constexpr wchar_t kGlyphClose = 0xE8BB;     // ChromeClose (the cancel ×)

        // The pills' insides, as the brand kit's App UI page draws them (DIPs; the content box is
        // kInsetDip inside the pill).
        constexpr float kLeadDip = 9.f;             // content box to the spinner or the status icon
        constexpr float kMarkDip = 17.f;            // the spinner and the status icon
        constexpr float kMarkGapDip = 9.f;          // after them
        constexpr float kTailDip = 4.f;             // the last text to the content box's end
        constexpr float kCancelDip = 26.f;          // the × button's diameter
        constexpr float kButtonEndDip = 2.7f;       // the last round button to the content box's end
        constexpr float kBarDip = 2.3f;             // the progress bar, along the pill's bottom edge
        constexpr float kBarBottomDip = 3.f;
        constexpr float kFailLineDip = 1.5f;        // a failure's red outline

        // Carry (a result with output files): a handle to drag the file out, then its buttons.
        constexpr float kChipLeadDip = 2.7f;
        constexpr float kChipWDip = 36.f, kChipHDip = 28.f;
        constexpr float kChipGapDip = 7.6f;
        constexpr float kActionDip = 26.f;          // the result's round buttons
        constexpr float kActionGapDip = 6.f;
        constexpr wchar_t kGlyphOpenFile = 0xE8E5;  // OpenFile
        constexpr wchar_t kGlyphFolderOpen = 0xE838; // FolderOpen
        constexpr wchar_t kGlyphPin = 0xE718;       // Pin (Float shelf)
        constexpr wchar_t kGlyphCopy = 0xE8C8;      // Copy
        constexpr const wchar_t* kHintShow = L"Click to show in folder";
        constexpr const wchar_t* kHintDismiss = L"Click to dismiss";

        constexpr Painter::Font TextFont(float dip, bool semibold) { return { .dip = dip, .semibold = semibold, .left = true, .ellipsis = true }; }
        constexpr Painter::Font IconFont(float dip) { return { .face = Painter::Font::Face::Icon, .dip = dip, .ellipsis = true }; }
        constexpr auto kTabFont = TextFont(kTabFontDip, true);
        constexpr auto kTabIconFont = IconFont(15.f);
        constexpr auto kHintFont = TextFont(kHintFontDip, false);
        // The kit's sizes: a one-line pill's text as the section names; a two-line result a step
        // smaller over a small line.
        constexpr auto kTitleFont = TextFont(kTabFontDip, true);
        constexpr auto kCountFont = TextFont(kTabFontDip, false);
        constexpr auto kDoneFont = TextFont(12.25f, true);
        constexpr auto kSubFont = TextFont(9.5f, false);
        constexpr auto kStatusIconFont = IconFont(16.f);
        constexpr auto kCancelFont = IconFont(9.5f);
        constexpr auto kActionFont = IconFont(12.f);

        // Numbers as far as there are sections ("Shift+1-4"), for anyone without a mouse wheel.
        std::wstring SwitchHint(size_t sections)
        {
            return sections > 1 ? std::format(L"Scroll or Shift+1–{}", sections) : std::wstring(L"Scroll to switch");
        }

        // Each button's icon and its name, which the line under the title shows while it is hovered.
        struct ButtonLook
        {
            wchar_t glyph;
            const wchar_t* hint;
        };
        ButtonLook LookOf(Button b, size_t files)
        {
            switch (b)
            {
            case Button::Open: return { kGlyphOpenFile, files > 1 ? L"Open the first file" : L"Open the file" };
            case Button::Reveal: return { kGlyphFolderOpen, L"Show in folder" };
            case Button::Float: return { kGlyphPin, L"Keep on the Float shelf" };
            case Button::Copy: return { kGlyphCopy, L"Copy to the clipboard" };
            default: return { kGlyphClose, L"Close" };
            }
        }

        std::wstring DragHint(const PanelState& p)
        {
            return std::format(L"{} · drag the {} out", kHintShow, p.actions.files > 1 ? L"files" : L"file");
        }

        // The subtitle, or a hint while hovered.
        std::wstring ResultLine(const PanelState& p)
        {
            if (p.overButton >= 0 && static_cast<size_t>(p.overButton) < p.buttons.size() && !p.buttonDone[static_cast<size_t>(p.overButton)])
                return LookOf(p.buttons[static_cast<size_t>(p.overButton)], p.actions.files).hint;
            if (p.over && p.outcome != TopPanel::Outcome::Failure && std::none_of(p.buttonDone.begin(), p.buttonDone.end(), [](bool d) { return d; }))
                return p.actions.drag ? DragHint(p) : std::wstring(kHintShow);
            return p.subtitle;
        }

        // The result has a second line (or a hint for one).
        bool TwoLines(const PanelState& p)
        {
            return !p.subtitle.empty() || p.actions.Any();
        }

        float Width(Painter& painter, const std::wstring& text, const Painter::Font& font)
        {
            return std::ceil(painter.TextWidth(text, font));
        }

        // The tabs measured and fitted to the screen.
        Switcher Fit(Painter& painter, const PanelState& p)
        {
            std::vector<float> names;
            for (const auto& ring : p.rings)
                names.push_back(Width(painter, ring.title, kTabFont));
            const float hint = Width(painter, SwitchHint(p.rings.size()), kHintFont);
            return FitSwitcher(names, hint, p.scale, p.maxContent - 2.f * kInsetDip * p.scale);
        }

        void DrawSwitcher(Painter& painter, const PanelState& p, const D2D1_RECT_F& box, float alpha)
        {
            const float s = p.scale;
            // Tabs left to right, laid out as ContentWidth() measured them. Names only, no Shift / Ctrl /
            // Alt keycaps: scrolling reaches every wheel, and a key per wheel stops scaling as wheels are added.
            const auto fit = Fit(painter, p);
            std::vector<D2D1_RECT_F> tabs;
            float x = box.left;
            for (const float w : fit.tabs)
            {
                tabs.push_back({ x, box.top, x + w, box.bottom });
                x += w;
            }
            if (tabs.empty())
                return;

            // The accent highlight slides between tabs.
            const int lo = std::clamp(static_cast<int>(std::floor(p.tabPos)), 0, static_cast<int>(tabs.size()) - 1);
            const int hi = std::min(lo + 1, static_cast<int>(tabs.size()) - 1);
            const float f = p.tabPos - static_cast<float>(lo);
            const auto& a = tabs[static_cast<size_t>(lo)];
            const auto& b = tabs[static_cast<size_t>(hi)];
            const D2D1_RECT_F sel{ a.left + (b.left - a.left) * f, a.top, a.right + (b.right - a.right) * f, a.bottom };
            const float r = (sel.bottom - sel.top) / 2.f;
            painter.FillRounded(sel, r, p.palette.panelAccent, alpha);

            for (size_t i = 0; i < tabs.size(); ++i)
            {
                const auto& t = tabs[i];
                const auto& ring = p.rings[i];
                const float on = std::max(0.f, 1.f - std::abs(p.tabPos - static_cast<float>(i)));
                const auto colour = Mix(p.palette.panelTextDim, p.palette.panelTextOnAccent, on);
                const float cy = (t.top + t.bottom) / 2.f;
                float tx = t.left + fit.pad;
                painter.Text(std::wstring(1, ring.icon), kTabIconFont, { tx, cy - 11.f * s, tx + kIconDip * s, cy + 11.f * s }, colour, alpha);
                tx += kIconDip * s + fit.iconGap;
                // Shortened names (a very narrow screen) end in "...": the text format trims.
                const float tw = fit.nameScale < 1.f ? t.right - fit.pad - tx : Width(painter, ring.title, kTabFont) + 1.f;
                painter.Text(ring.title, kTabFont, { tx, t.top, tx + tw, t.bottom }, colour, alpha);
            }
            if (fit.hint)
                painter.Text(SwitchHint(tabs.size()), kHintFont, { x + fit.hintGap, box.top, box.right, box.bottom }, p.palette.panelTextDim, alpha);
        }

        void DrawProgress(Painter& painter, const PanelState& p, const D2D1_RECT_F& box, float alpha, Spots& spots)
        {
            // "(spinner) Converting 3 files · 40%  (×)", the bar along the pill's bottom edge.
            const float s = p.scale;
            const float cy = (box.top + box.bottom) / 2.f;
            const D2D1_POINT_2F c{ box.left + (kLeadDip + kMarkDip / 2.f) * s, cy };
            const float r = (kMarkDip / 2.f - 1.f) * s, stroke = 1.8f * s;
            painter.OutlineCircle(c, r, p.palette.track, stroke, alpha);
            const auto at = [&](float deg) {
                const float rad = deg * 3.14159265f / 180.f;
                return D2D1_POINT_2F{ c.x + r * std::sin(rad), c.y - r * std::cos(rad) };
            };
            const Painter::Figure quarter{ at(p.spin), { { at(p.spin + 90.f), r } }, true };
            if (const auto arc = painter.MakeShape({ &quarter, 1 }))
                painter.OutlineShape(*arc, p.palette.accentMark, alpha, stroke, true);

            // The × at the right end, on a faint disc; red under the mouse.
            float right = box.right - kLeadDip * s, barRight = box.right - kLeadDip * s;
            if (p.canCancel || p.cancelled)
            {
                const float d = kCancelDip * s;
                const D2D1_POINT_2F c2{ box.right - kButtonEndDip * s - d / 2.f, cy };
                const D2D1_RECT_F spot{ c2.x - d / 2.f, c2.y - d / 2.f, c2.x + d / 2.f, c2.y + d / 2.f };
                spots.cancel = spot;
                painter.FillCircle(c2, d / 2.f, p.overCancel ? p.palette.error : p.palette.keycap, alpha);
                const auto ink = p.overCancel ? Rgb(accent::TextOn(RgbOf(p.palette.error))) : p.palette.panelText;
                painter.Text(std::wstring(1, kGlyphClose), kCancelFont, spot, ink, (p.cancelled ? 0.4f : 1.f) * alpha);
                right = spot.left - 4.6f * s;
                barRight = spot.left - 8.f * s;
            }

            // A single video or audio file moves within itself; a batch by the files done.
            const auto count = p.cancelled ? std::wstring(L"· Cancelling…")
                                           : std::format(L"· {}%", p.total ? static_cast<int>(100.0 * p.done / static_cast<double>(p.total)) : 0);
            const float tx = box.left + (kLeadDip + kMarkDip + kMarkGapDip) * s;
            const float cw = Width(painter, count, kCountFont);
            const float titleRight = std::max(tx, std::min(tx + Width(painter, p.title, kTitleFont) + 1.f, right - cw - kMarkGapDip * s));
            painter.Text(p.title, kTitleFont, { tx, box.top, titleRight, box.bottom }, p.palette.panelText, alpha);
            painter.Text(count, kCountFont, { titleRight + kMarkGapDip * s, box.top, right, box.bottom }, p.palette.panelTextDim, alpha);

            // The bar, thin, along the bottom of the pill (the box is kInsetDip inside it).
            const float bottom = box.bottom + (kInsetDip - kBarBottomDip) * s;
            const D2D1_RECT_F track{ box.left + kLeadDip * s, bottom - kBarDip * s, barRight, bottom };
            const float br = kBarDip * s / 2.f;
            painter.FillRounded(track, br, p.palette.track, alpha);
            if (p.bar > 0.f)
                painter.FillRounded({ track.left, track.top, track.left + (track.right - track.left) * p.bar, track.bottom }, br, p.palette.accentMark, alpha);
        }

        void DrawResult(Painter& painter, const PanelState& p, const D2D1_RECT_F& box, float alpha, Spots& spots)
        {
            using enum TopPanel::Outcome;
            const float s = p.scale;
            const float cy = (box.top + box.bottom) / 2.f;
            const bool failed = p.outcome == Failure;
            float tx = 0.f;
            if (p.actions.drag)
            {
                // The handle: grip dots and the file, on a faint chip; drag it (or the pill) into an app.
                const D2D1_RECT_F chip{ box.left + kChipLeadDip * s, cy - kChipHDip * s / 2.f, box.left + (kChipLeadDip + kChipWDip) * s,
                                        cy + kChipHDip * s / 2.f };
                painter.FillRounded(chip, 4.6f * s, p.palette.keycap, alpha);
                for (int col = 0; col < 2; ++col)
                    for (int row = -1; row <= 1; ++row)
                        painter.FillCircle({ chip.left + (6.f + 2.9f * static_cast<float>(col)) * s, cy + 2.9f * s * static_cast<float>(row) }, 0.95f * s,
                                           p.palette.panelTextDim, alpha);
                DrawFileMark(painter, { chip.left + 14.f * s, chip.top + 2.5f * s, chip.right - 2.5f * s, chip.bottom - 2.5f * s }, p.palette, true, alpha);
                tx = chip.right + kChipGapDip * s;
            }
            else
            {
                // The status icon, popping in with the content.
                const auto& tone = p.outcome == Success ? p.palette.ok : p.outcome == Partial ? p.palette.warn : p.palette.error;
                const wchar_t glyph = p.outcome == Success ? kGlyphCheck : p.outcome == Partial ? kGlyphWarning : kGlyphError;
                const float pop = 0.7f + 0.3f * Spring(p.contentT);
                const D2D1_POINT_2F c{ box.left + (kLeadDip + kMarkDip / 2.f) * s, cy };
                const float r = kMarkDip / 2.f * s * pop + 2.f * s;
                painter.Text(std::wstring(1, glyph), kStatusIconFont, { c.x - r, c.y - r, c.x + r, c.y + r }, tone, alpha);
                tx = box.left + (kLeadDip + kMarkDip + kMarkGapDip) * s;
            }

            // The buttons at the right end.
            float textRight = box.right - kTailDip * s;
            if (const size_t n = p.buttons.size())
            {
                const float d = kActionDip * s, gap = kActionGapDip * s;
                float x = box.right - kButtonEndDip * s - static_cast<float>(n) * d - static_cast<float>(n - 1) * gap;
                textRight = x - 6.f * s;
                for (size_t i = 0; i < n; ++i, x += d + gap)
                {
                    const D2D1_RECT_F spot{ x, cy - d / 2.f, x + d, cy + d / 2.f };
                    spots.buttons.push_back(spot);
                    const bool hover = p.overButton == static_cast<int>(i), done = p.buttonDone[i];
                    const bool dismiss = p.buttons[i] == Button::Dismiss;
                    // The × is quieter: only a hover fill, as the progress pill's cancel.
                    if (!dismiss || hover)
                        painter.FillCircle({ x + d / 2.f, cy }, d / 2.f, done ? WithAlpha(p.palette.ok, 0.22f) : hover ? p.palette.panelAccent : p.palette.keycap, alpha);
                    painter.Text(std::wstring(1, done ? kGlyphCheck : LookOf(p.buttons[i], p.actions.files).glyph), kActionFont, spot,
                                 done ? p.palette.ok : hover ? p.palette.panelTextOnAccent : p.palette.panelText, alpha);
                }
            }

            // The title, and a failure's "Click to dismiss" beside it; the line under it.
            const bool two = TwoLines(p);
            const auto& titleFont = two ? kDoneFont : kTitleFont;
            const float top = two ? cy - 13.f * s : box.top, bottom = two ? cy + 1.5f * s : box.bottom;
            float titleRight = textRight;
            if (failed)
            {
                const float hw = Width(painter, kHintDismiss, kHintFont);
                titleRight = std::max(tx, std::min(tx + Width(painter, p.title, titleFont) + 1.f, textRight - hw - kMarkGapDip * s));
                painter.Text(kHintDismiss, kHintFont, { titleRight + kMarkGapDip * s, top, textRight, bottom }, p.palette.panelTextDim, alpha);
            }
            painter.Text(p.title, titleFont, { tx, top, titleRight, bottom }, p.palette.panelText, alpha);
            if (two)
                painter.Text(ResultLine(p), kSubFont, { tx, cy + 1.5f * s, textRight, cy + 13.f * s }, p.palette.panelTextDim, alpha);
        }
    }

    std::vector<Button> ButtonsFor(const TopPanel::ResultActions& a)
    {
        std::vector<Button> buttons;
        if (a.open)
            buttons.push_back(Button::Open);
        if (a.reveal)
            buttons.push_back(Button::Reveal);
        if (a.toShelf)
            buttons.push_back(Button::Float);
        if (a.copy)
            buttons.push_back(Button::Copy);
        if (!buttons.empty())
            buttons.push_back(Button::Dismiss);
        return buttons;
    }

    std::vector<float> NameWidths(Painter& painter, const std::vector<WheelRing>& rings, float scale)
    {
        std::vector<float> names;
        for (const auto& ring : rings)
            names.push_back(Width(painter, ring.title, kTabFont) / scale);
        return names;
    }

    float ContentHeight(const PanelState& p)
    {
        const float s = p.scale;
        switch (p.view)
        {
        case View::Switcher: return std::round(kSwitcherHeightDip * s);
        case View::Progress: return std::round(kProgressHeightDip * s);
        default: return std::round(kResultHeightDip * s);
        }
    }

    float ContentWidth(Painter& painter, const PanelState& p)
    {
        const float s = p.scale, inset = kInsetDip * s;
        float w = 0.f;
        switch (p.view)
        {
        case View::Switcher:
            w = Fit(painter, p).width;
            break;
        case View::Progress:
            // As DrawProgress lays it out; the percentage measured at its widest so the pill keeps its size.
            w = (kLeadDip + kMarkDip + kMarkGapDip) * s + Width(painter, p.title, kTitleFont) + kMarkGapDip * s +
                std::max(Width(painter, L"· 100%", kCountFont), p.cancelled ? Width(painter, L"· Cancelling…", kCountFont) : 0.f);
            w += p.canCancel || p.cancelled ? (4.6f + kCancelDip + kButtonEndDip) * s : kLeadDip * s;
            break;
        default:
        {
            // As DrawResult: the lead (the carry handle or the status icon), the text, the buttons.
            const bool two = TwoLines(p);
            const bool failed = p.outcome == TopPanel::Outcome::Failure;
            float text = Width(painter, p.title, two ? kDoneFont : kTitleFont);
            if (failed)
                text += kMarkGapDip * s + Width(painter, kHintDismiss, kHintFont);
            text = std::max(text, Width(painter, p.subtitle, kSubFont));
            if (!failed)
            {
                // Room for the hints too, so the pill does not jump when the mouse arrives.
                text = std::max(text, Width(painter, p.actions.drag ? DragHint(p) : std::wstring(kHintShow), kSubFont));
                for (const auto b : p.buttons)
                    text = std::max(text, Width(painter, LookOf(b, p.actions.files).hint, kSubFont));
            }
            w = (p.actions.drag ? (kChipLeadDip + kChipWDip + kChipGapDip) : (kLeadDip + kMarkDip + kMarkGapDip)) * s + text;
            if (const size_t n = p.buttons.size())
                w += 6.f * s + static_cast<float>(n) * kActionDip * s + static_cast<float>(n - 1) * kActionGapDip * s + kButtonEndDip * s;
            else
                w += kTailDip * s;
            break;
        }
        }
        return std::min(std::round(w + 2.f * inset + 2.f * s), p.maxContent);   // +2 so text never trims
    }

    Spots DrawPanel(Painter& painter, const PanelState& p)
    {
        Spots spots;
        const float s = p.scale;
        const float w = std::max(p.width, 1.f), h = std::max(p.height, 1.f);
        const float cx = p.centreX;
        // Slide down from above the window's top edge (which sits just above the work area).
        const float top = p.pad - (1.f - p.presence) * (h + p.pad + kTopGapDip * s);
        const D2D1_RECT_F rect{ std::round(cx - w / 2.f), top, std::round(cx + w / 2.f), top + h };
        const float radius = std::min(h / 2.f, 24.f * s);

        // Soft shadow: a few growing, fading copies.
        for (int k = 6; k >= 1; --k)
        {
            const float g = 2.6f * s * static_cast<float>(k);
            painter.FillRounded({ rect.left - g, rect.top - g + 4.f * s, rect.right + g, rect.bottom + g + 4.f * s }, radius + g, p.palette.shadow, 0.045f);
        }
        if (p.style == Style::Glass)
            painter.FillRoundedWithBackdrop(rect, radius);
        painter.FillRounded(rect, radius, p.palette.panel, 1.f);
        painter.OutlineRounded({ rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f }, radius - 0.5f, p.palette.panelLine, 1.f, 1.f);
        if (p.view == View::Result && p.outcome == TopPanel::Outcome::Failure)
        {
            // A failure is outlined in the error colour; it stays until clicked.
            const float lw = kFailLineDip * s, e = lw / 2.f;
            painter.OutlineRounded({ rect.left + e, rect.top + e, rect.right - e, rect.bottom - e }, radius - e, p.palette.error, EaseOutCubic(p.contentT), lw);
        }

        // Content is laid out for the target size and clipped to the morphing pill, so it never
        // reflows while the pill grows; it fades in after a state change.
        const float tw = ContentWidth(painter, p), th = ContentHeight(p), inset = kInsetDip * s;
        const D2D1_RECT_F box{ std::round(cx - tw / 2.f) + inset, top + (h - th) / 2.f + inset,
                               std::round(cx + tw / 2.f) - inset, top + (h + th) / 2.f - inset };
        painter.Clip(rect, radius);
        const float alpha = EaseOutCubic(p.contentT);
        switch (p.view)
        {
        case View::Switcher: DrawSwitcher(painter, p, box, alpha); break;
        case View::Progress: DrawProgress(painter, p, box, alpha, spots); break;
        case View::Result: DrawResult(painter, p, box, alpha, spots); break;
        default: break;
        }
        painter.Unclip();
        return spots;
    }

    void DrawFileMark(Painter& painter, const D2D1_RECT_F& box, const theme::Palette& palette, bool done, float alpha)
    {
        // The kit's 104 x 128 drawing, scaled to fit.
        constexpr float kW = 104.f, kH = 128.f;
        const float k = std::min((box.right - box.left) / kW, (box.bottom - box.top) / kH);
        const float x0 = (box.left + box.right - kW * k) / 2.f, y0 = (box.top + box.bottom - kH * k) / 2.f;
        const auto at = [&](float x, float y) { return D2D1_POINT_2F{ x0 + x * k, y0 + y * k }; };
        const auto line = [&](float x, float y) { return Painter::Segment{ .to = at(x, y) }; };
        const auto arc = [&](float x, float y, float r, bool clockwise) { return Painter::Segment{ .to = at(x, y), .radius = r * k, .clockwise = clockwise }; };
        const Painter::Figure page{ at(15, 13),
                                    { line(63, 13), arc(89, 39, 26, false), line(89, 113), arc(79, 123, 10, true), line(15, 123), arc(5, 113, 10, true), line(5, 23),
                                      arc(15, 13, 10, true) } };
        if (const auto shape = painter.MakeShape({ &page, 1 }))
        {
            painter.FillShape(*shape, palette.page, alpha);
            painter.OutlineShape(*shape, palette.pageLine, alpha, std::max(1.f, 1.5f * k));
        }
        if (!done)
            return;
        const Painter::Figure corner{ at(67.5f, 8.5f),
                                      { line(90.5f, 8.5f), { .to = at(93.5f, 11.5f), .bend = at(93.5f, 8.5f) }, line(93.5f, 34.5f), arc(67.5f, 8.5f, 26, true) } };
        if (const auto shape = painter.MakeShape({ &corner, 1 }))
            painter.FillShape(*shape, palette.pageMark, alpha);
    }
}
