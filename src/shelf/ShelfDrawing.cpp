#include "shelf/ShelfDrawing.h"
#include "PanelDrawing.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace sd::shelf
{
    using namespace theme;

    namespace
    {
        // Segoe Fluent Icons / MDL2 Assets.
        constexpr wchar_t kGlyphPin = 0xE718;
        constexpr wchar_t kGlyphUnpin = 0xE77A;
        constexpr wchar_t kGlyphReveal = 0xE838;   // FolderOpen
        constexpr wchar_t kGlyphRemove = 0xE711;   // Cancel
        constexpr wchar_t kGlyphClose = 0xE8BB;    // ChromeClose
        constexpr wchar_t kGlyphFolder = 0xE8B7;   // Folder
        constexpr wchar_t kGlyphOpenFile = 0xE8E5; // OpenFile
        constexpr wchar_t kGlyphDown = 0xE70D, kGlyphUp = 0xE70E;   // ChevronDown, ChevronUp

        constexpr const wchar_t* kTitleShelf = L"Float shelf";
        constexpr const wchar_t* kTitleDropDown = L"Pinned and recent";

        // One line each, that ends in "…" when it does not fit.
        constexpr Painter::Font kTitleFont{ .dip = 13.f, .semibold = true, .left = true, .ellipsis = true };
        constexpr Painter::Font kNameFont{ .dip = 12.5f, .left = true, .ellipsis = true };
        constexpr Painter::Font kDetailFont{ .dip = 11.f, .left = true, .ellipsis = true };
        constexpr Painter::Font kIconFont{ .face = Painter::Font::Face::Icon, .dip = 13.f, .ellipsis = true };
        constexpr Painter::Font kCountFont{ .dip = 12.f, .left = true, .ellipsis = true };
        constexpr Painter::Font kFooterFont{ .dip = 12.f, .semibold = true, .left = true, .ellipsis = true };
        constexpr Painter::Font kBadgeFont{ .dip = 11.f, .bold = true, .ellipsis = true };
        // The empty shelf's line, centred and wrapping.
        constexpr Painter::Font kHintFont{ .dip = 13.f, .wraps = true, .fromTop = true };

        // The shelf's colours, from the same palette as the wheel and the top panel (theme::Palette):
        // a floating surface that follows the light or dark app theme.
        struct Colors
        {
            D2D1_COLOR_F surface, line, text, dim, hover, button, accent, danger, onDanger, shadow;
        };
        Colors ColorsFor(const Palette& p, Style style)
        {
            Colors c{};
            // Glass has no blur behind the shelf: the panel's tint, a little stronger, keeps it legible.
            c.surface = style == Style::Glass ? WithAlpha(p.panel, std::min(1.f, 0.94f / std::max(0.01f, p.panel.a))) : p.panel;
            c.line = p.panelLine;
            c.text = p.panelText;
            c.dim = p.panelTextDim;
            c.hover = p.hover;
            c.button = p.keycap;
            c.accent = p.accentMark;
            c.danger = p.error;
            c.onDanger = Rgb(accent::TextOn(RgbOf(p.error)));
            c.shadow = p.shadow;
            return c;
        }

        D2D1_RECT_F RectOf(const Box& b) { return { b.left, b.top, b.right, b.bottom }; }

        // How wide `text` is drawn, rounded up to a whole pixel.
        float WidthOf(Painter& painter, const std::wstring& text, const Painter::Font& font) { return std::ceil(painter.TextWidth(text, font)); }

        class Drawing
        {
        public:
            Drawing(Painter& painter, const ShelfState& state) : p(painter), m(state), c(ColorsFor(state.palette, state.style)), s(state.metrics.scale) {}
            void Shelf();

        private:
            void Text(const std::wstring& text, const Painter::Font& font, const Box& box, const D2D1_COLOR_F& color, float alpha = 1.f);
            void Glyph(wchar_t glyph, const Box& box, const D2D1_COLOR_F& color, float alpha = 1.f);
            // The shared control kit's icon and push buttons (KitDrawing.h), drawn at the shelf's scale.
            kit::ControlState StateOf(Part part, bool focused) const;
            void IconButton(const Box& box, wchar_t glyph, kit::ControlState state);
            void PushButton(const Box& box, const std::wstring& text, kit::ControlState state);
            void Thumb(const Item& item, const Box& box, float alpha);
            void Panel(const Layout& l, float alpha);
            void DropZone(const Box& box, float alpha);
            void Tab(const Box& tab, float alpha);

            const std::vector<Item>& ItemsOf(List list) const { return list == List::Pinned ? m.pinned : list == List::Recent ? m.recent : m.items; }
            bool IsPinned(const std::wstring& path) const
            {
                return std::any_of(m.pinned.begin(), m.pinned.end(), [&](const Item& i) { return SamePath(i.path, path); });
            }

            Painter& p;
            const ShelfState& m;
            const Colors c;
            const float s;
        };

        void Drawing::Text(const std::wstring& text, const Painter::Font& font, const Box& box, const D2D1_COLOR_F& color, float alpha)
        {
            if (box.Width() > 0.f)
                p.Text(text, font, RectOf(box), color, alpha);
        }

        void Drawing::Glyph(wchar_t glyph, const Box& box, const D2D1_COLOR_F& color, float alpha)
        {
            Text(std::wstring(1, glyph), kIconFont, box, color, alpha);
        }

        kit::ControlState Drawing::StateOf(Part part, bool focused) const
        {
            const bool hot = m.hover.part == part;
            return kit::ControlState{ true, hot, hot && m.pressed && m.press.part == part, focused };
        }

        void Drawing::IconButton(const Box& box, wchar_t glyph, kit::ControlState state)
        {
            // The kit draws in DIPs: scaled about the shelf's own pixels for the call.
            p.Save();
            p.Scale(s, s, {});
            kit::DrawIconButton(p, m.controls, { box.left / s, box.top / s, box.right / s, box.bottom / s }, glyph, false, state);
            p.Restore();
        }

        void Drawing::PushButton(const Box& box, const std::wstring& text, kit::ControlState state)
        {
            p.Save();
            p.Scale(s, s, {});
            kit::DrawButton(p, m.controls, { box.left / s, box.top / s, box.right / s, box.bottom / s }, text, 0, false, state);
            p.Restore();
        }

        void Drawing::Thumb(const Item& item, const Box& box, float alpha)
        {
            const float radius = 6.f * s;
            if (item.picture && item.picture->Pixels().w && item.picture->Pixels().h)
            {
                // Fit inside the square, keeping the picture's shape.
                const float w = static_cast<float>(item.picture->Pixels().w), h = static_cast<float>(item.picture->Pixels().h);
                const float k = std::min(box.Width() / w, box.Height() / h);
                const float dw = w * k, dh = h * k;
                const float x = box.left + (box.Width() - dw) / 2.f, y = box.top + (box.Height() - dh) / 2.f;
                const float r = std::min(radius, std::min(dw, dh) / 2.f);
                if (p.DrawPicture(*item.picture, { x, y }, k, r, alpha))
                    return;
            }
            // No picture of its own: a folder's icon, or the brand's file mark.
            if (item.folder)
            {
                p.FillRounded(RectOf(box), radius, c.button, alpha);
                Glyph(kGlyphFolder, box, c.dim, alpha);
            }
            else
                panel::DrawFileMark(p, RectOf(box), m.palette, false, alpha);
        }

        void Drawing::Panel(const Layout& l, float alpha)
        {
            const size_t n = m.items.size();

            // Header: the Float icon, the title as the drop-down's button ("Float shelf" or "Pinned and
            // recent", with a chevron) and the count ("3 files"), then Pin, Clear all and Close in the
            // control kit's look (the keyboard's button with the kit's focus ring).
            const auto focused = [&](Part part) { return m.active && m.keyPart == part; };
            const float cy = (l.header.top + l.header.bottom) / 2.f;
            const float ix = l.title.left - 4.f * s;
            if (l.dropDown.Width() > 0.f)
            {
                // The kit's button look without its glyph: a hover fill and the focus ring around the title.
                const auto state = StateOf(Part::DropDown, focused(Part::DropDown));
                if (state.hot || state.focused || m.dropDown)
                    IconButton(l.dropDown, 0, state);
            }
            Glyph(kGlyphPin, Box{ ix, cy - 9.f * s, ix + 16.f * s, cy + 9.f * s }, c.text, alpha);
            const Box title{ ix + 24.f * s, l.title.top, l.title.right, l.title.bottom };
            const std::wstring name = m.dropDown ? kTitleDropDown : kTitleShelf;
            const float tw = WidthOf(p, name, kTitleFont);
            Text(name, kTitleFont, title, c.text, alpha);
            const float chevron = title.left + tw + 4.f * s;
            Glyph(m.dropDown ? kGlyphUp : kGlyphDown, Box{ chevron, cy - 7.f * s, chevron + 12.f * s, cy + 7.f * s }, c.dim, alpha);
            const size_t folders = static_cast<size_t>(std::count_if(m.items.begin(), m.items.end(), [](const Item& i) { return i.folder; }));
            const float countLeft = std::max(l.dropDown.right, title.left + tw) + 6.f * s;
            const Box count{ countLeft, title.top, title.right, title.bottom };
            const std::wstring counted = m.dropDown ? std::format(L"{} pinned", m.pinned.size()) : CountText(n - folders, folders);
            const bool pin = l.pin.Width() > 0.f;
            if (count.Width() > 20.f * s && (pin || count.Width() >= WidthOf(p, counted, kCountFont)))   // without a pin there is nearly room: all of it or none
                Text(counted, kCountFont, count, c.dim, alpha);
            if (pin)
                IconButton(l.pin, m.edge == Edge::None ? kGlyphPin : kGlyphUnpin, StateOf(Part::Pin, focused(Part::Pin)));
            if (l.clear.Width() > 0.f)
                PushButton(l.clear, L"Clear all", StateOf(Part::Clear, focused(Part::Clear)));
            IconButton(l.close, kGlyphClose, StateOf(Part::Close, focused(Part::Close)));
            p.Line({ l.panel.left + m.metrics.inset, l.header.bottom - 0.5f }, { l.panel.right - m.metrics.inset, l.header.bottom - 0.5f }, c.line, alpha, 1.f);

            // Rows, clipped to the list so scrolled rows slide under the header and footer.
            p.Clip(RectOf(l.list));
            const float rr = 6.f * s;
            for (const auto& r : l.rows)
            {
                if (r.index >= m.entries.size())
                    continue;
                const Entry& e = m.entries[r.index];
                if (e.label)
                {
                    // "Pinned", "Recent conversions", and what an empty one is for.
                    const bool none = ItemsOf(e.list).empty();
                    const std::wstring heading = e.list == List::Pinned ? (none ? L"Pinned · pin an item to keep it here" : L"Pinned")
                                                                        : (none ? L"Recent conversions · none yet" : L"Recent conversions");
                    Text(heading, kFooterFont, r.name, c.dim, alpha);
                    continue;
                }
                const auto& item = ItemsOf(e.list)[e.index];
                const bool keyRow = m.active && m.keyPart == Part::None && r.index == m.focus;
                const auto onRow = [](Part part) {
                    return part == Part::Item || part == Part::Reveal || part == Part::Remove || part == Part::Open || part == Part::PinItem;
                };
                const bool hovered = m.hover.index == r.index && onRow(m.hover.part);
                const bool selected = !m.dropDown && m.selection.IsSelected(r.index);
                const D2D1_RECT_F rowRect{ r.row.left, r.row.top + 1.f * s, r.row.right, r.row.bottom - 1.f * s };
                if (selected)
                {
                    // The kit's selection: a light accent wash and a short accent bar on the left.
                    p.FillRounded(rowRect, rr, c.accent, 0.12f * alpha);
                    const float my = (r.row.top + r.row.bottom) / 2.f;
                    p.FillRounded({ r.row.left, my - 10.f * s, r.row.left + 3.f * s, my + 10.f * s }, 1.5f * s, c.accent, alpha);
                }
                else if (hovered)
                    p.FillRounded(rowRect, rr, c.hover, alpha);
                if (keyRow && !selected && m.rowButton < 0)
                    p.OutlineRounded(rowRect, rr, c.dim, 0.6f * alpha, 1.f);
                Thumb(item, r.thumb, alpha);
                // The buttons show on the hovered row and the keyboard's; elsewhere the name takes their room.
                const bool buttons = hovered || keyRow;
                const bool pinned = IsPinned(item.path);
                const float textRight = buttons ? r.name.right : pinned ? r.pin.left - 2.f * s : r.remove.right;
                Text(item.name, kNameFont, Box{ r.name.left, r.name.top, textRight, r.name.bottom }, c.text, alpha);
                Text(item.detail.empty() ? std::wstring(L"…") : item.detail, kDetailFont, Box{ r.detail.left, r.detail.top, textRight, r.detail.bottom }, c.dim, alpha);
                if (buttons)
                {
                    for (size_t k = 0; k < std::size(kRowButtons); ++k)
                    {
                        const Part part = kRowButtons[k];
                        const wchar_t glyph = part == Part::PinItem ? (pinned ? kGlyphUnpin : kGlyphPin) : part == Part::Open ? kGlyphOpenFile
                                              : part == Part::Reveal                ? kGlyphReveal
                                                                                    : kGlyphRemove;
                        auto state = StateOf(part, keyRow && m.rowButton == static_cast<int>(k));
                        state.hot = state.hot && m.hover.index == r.index;
                        IconButton(ButtonBox(r, part), glyph, state);
                    }
                }
                else if (pinned)
                    Glyph(kGlyphPin, r.pin, c.accent, alpha);   // pinned: its pin, in the accent
            }
            // Scroll position, when there is more than fits.
            if (const float max = MaxScroll(m.metrics, m.shape); max > 0.f)
            {
                const float track = l.list.Height() - 8.f * s;
                const float thumbLen = std::max(track * l.list.Height() / std::max(1.f, ContentHeight(m.metrics, m.shape)), 18.f * s);
                const float y = l.list.top + 4.f * s + (track - thumbLen) * (m.scroll / max);
                const float x = l.panel.right - 4.f * s;
                p.FillRounded({ x - 1.5f * s, y, x + 1.5f * s, y + thumbLen }, 1.5f * s, c.dim, 0.5f * alpha);
            }
            p.Unclip();

            if (l.drop.Width() > 0.f)
            {
                DropZone(l.drop, alpha);   // no footer: nothing to drag out yet
                return;
            }
            if (l.footer.Width() <= 0.f)
                return;   // the drop-down's lists: their items are dragged one by one

            // The handle at the bottom: drag it to carry all (or the selected) items out at once.
            const bool footerHover = m.hover.part == Part::Footer;
            const auto& f = l.footer;
            p.FillRounded(RectOf(f), f.Height() / 2.f, c.accent, (footerHover ? 0.30f : 0.16f) * alpha);
            // A little fanned stack of the first thumbnails.
            const float t = f.Height() - 12.f * s;
            const float fy = (f.top + f.bottom) / 2.f;
            const size_t stack = std::min<size_t>(n, 3);
            for (size_t k = stack; k-- > 0;)
            {
                const float angle = (static_cast<float>(k) - static_cast<float>(stack - 1) / 2.f) * 9.f;
                const float x = f.left + 10.f * s + static_cast<float>(k) * 4.f * s;
                const Box tb{ x, fy - t / 2.f, x + t, fy + t / 2.f };
                p.Save();
                p.Turn(angle, { tb.left + t / 2.f, tb.top + t / 2.f });
                p.FillRounded({ tb.left - 1.f, tb.top - 1.f, tb.right + 1.f, tb.bottom + 1.f }, 5.f * s, c.surface, alpha);
                Thumb(m.items[k], tb, alpha);
                p.Restore();
            }
            const size_t selected = m.selection.Count();
            const auto label = !m.note.empty() ? m.note
                               : selected > 0  ? std::format(L"Drag {} selected into an app", selected)
                               : n == 1        ? std::wstring(L"Drag it into an app")
                                               : std::format(L"Drag all {} into an app", n);
            const float lx = f.left + 10.f * s + t + static_cast<float>(stack > 0 ? stack - 1 : 0) * 4.f * s + 12.f * s;
            Text(label, kFooterFont, Box{ lx, f.top, f.right - 12.f * s, f.bottom }, c.text, alpha);
        }

        void Drawing::DropZone(const Box& box, float alpha)
        {
            // An empty shelf: a dashed outline saying where files go, filled while a drag is over it.
            constexpr float kDashes[] = { 4.f, 3.f };   // in line widths, so they scale with it
            const float w = std::max(1.f, std::round(1.5f * s));
            const float r = 6.f * s;
            const D2D1_RECT_F outline{ box.left + w / 2.f, box.top + w / 2.f, box.right - w / 2.f, box.bottom - w / 2.f };
            if (m.dropHover)
                p.FillRounded(outline, r, c.accent, 0.12f * alpha);
            p.OutlineRounded(outline, r, m.dropHover ? c.accent : m.palette.pageLine, alpha, w, kDashes);

            // A blank file over the line, centred together; a note ("could not be saved") takes the line's place.
            const std::wstring line = m.note.empty() ? std::wstring(L"Drag files here to keep them for later.") : m.note;
            const float fw = 38.f * s, fh = 47.f * s, gap = 12.f * s, lh = 36.f * s;
            const float top = std::round((box.top + box.bottom - fh - gap - lh) / 2.f);
            const float cx = (box.left + box.right) / 2.f;
            panel::DrawFileMark(p, { cx - fw / 2.f, top, cx + fw / 2.f, top + fh }, m.palette, m.dropHover, 0.75f * alpha);
            const float tw = std::min(180.f * s, box.Width() - 20.f * s);
            Text(line, kHintFont, Box{ cx - tw / 2.f, top + fh + gap, cx + tw / 2.f, top + fh + gap + lh }, m.dropHover ? c.text : c.dim, alpha);
        }

        void Drawing::Tab(const Box& tab, float alpha)
        {
            if (alpha <= 0.f)
                return;
            if (m.items.empty())
            {
                Glyph(kGlyphPin, tab, c.dim, alpha);   // the Float icon: an empty shelf, here to drop on
                return;
            }
            const bool vertical = m.edge == Edge::Left || m.edge == Edge::Right;
            const float cx = (tab.left + tab.right) / 2.f, cy = (tab.top + tab.bottom) / 2.f;
            const float t = 18.f * s, gap = 14.f * s;
            // The newest item's thumbnail and the count on an accent badge.
            const Box thumb = vertical ? Box{ cx - t / 2.f, cy - gap - t / 2.f, cx + t / 2.f, cy - gap + t / 2.f }
                                       : Box{ cx - gap - t / 2.f, cy - t / 2.f, cx - gap + t / 2.f, cy + t / 2.f };
            Thumb(m.items.front(), thumb, alpha);
            const auto number = std::to_wstring(m.items.size());
            const float bw = std::max(18.f * s, WidthOf(p, number, kBadgeFont) + 8.f * s), bh = 18.f * s;
            const float bx = vertical ? cx : cx + gap, by = vertical ? cy + gap : cy;
            const Box badge{ bx - bw / 2.f, by - bh / 2.f, bx + bw / 2.f, by + bh / 2.f };
            p.FillRounded(RectOf(badge), bh / 2.f, m.palette.accent, alpha);
            Text(number, kBadgeFont, badge, m.palette.textOnAccent, alpha);
        }

        void Drawing::Shelf()
        {
            const bool pinned = m.edge != Edge::None && !m.moving;

            // Pinned, the outer side runs past the edge and is clipped there, so it sits flush with
            // square corners like part of the screen's frame.
            if (pinned)
                p.Clip(RectOf(m.work));
            const float radius = m.edge == Edge::None ? m.metrics.radius : m.metrics.tabThickness / 2.f + (m.metrics.radius - m.metrics.tabThickness / 2.f) * m.open;
            Box body = m.shown;
            if (pinned)
            {
                float dx = 0.f, dy = 0.f;
                Outward(m.edge, dx, dy);
                const float e = radius + 2.f;
                body = Box{ body.left + std::min(0.f, dx) * e, body.top + std::min(0.f, dy) * e, body.right + std::max(0.f, dx) * e,
                            body.bottom + std::max(0.f, dy) * e };
            }
            const auto rounded = RectOf(body);

            // Soft shadow: a few growing, fading copies (as the top panel).
            for (int k = 6; k >= 1; --k)
            {
                const float g = 2.6f * s * static_cast<float>(k);
                p.FillRounded({ body.left - g, body.top - g + 4.f * s, body.right + g, body.bottom + g + 4.f * s }, radius + g, c.shadow, 0.05f);
            }
            p.FillRounded(rounded, radius, c.surface, 1.f);
            p.OutlineRounded({ body.left + 0.5f, body.top + 0.5f, body.right - 0.5f, body.bottom - 0.5f }, radius - 0.5f, m.dropHover ? c.accent : c.line, 1.f,
                             m.dropHover ? 2.f * s : 1.f);

            // Content fades in once the panel has mostly unfolded; the tab's fades out first.
            const float contentAlpha = ContentAlpha(m.open);
            const float tabAlpha = std::clamp(1.f - m.open * 2.5f, 0.f, 1.f);
            if (contentAlpha > 0.f)
            {
                // The clip fades the content in as a whole, the kit's buttons too.
                const bool clipped = p.Clip(rounded, radius, contentAlpha);
                Panel(m.layout, clipped ? 1.f : contentAlpha);
                if (m.dropHover)
                    p.FillRounded(rounded, radius, c.accent, 0.08f);
                p.Unclip();
            }
            if (m.edge != Edge::None)
                Tab(m.shown, tabAlpha);
            if (pinned)
                p.Unclip();
        }
    }

    float DropDownWidth(Painter& painter, bool dropDown, float scale)
    {
        // From the title's start: the Float icon's room, the title, a gap and the chevron (Drawing::Panel).
        return WidthOf(painter, dropDown ? kTitleDropDown : kTitleShelf, kTitleFont) + 40.f * scale;
    }

    float ContentAlpha(float open)
    {
        return EaseOutCubic(std::clamp((open - 0.55f) / 0.45f, 0.f, 1.f));
    }

    void DrawShelf(Painter& painter, const ShelfState& state)
    {
        Drawing(painter, state).Shelf();
    }
}
