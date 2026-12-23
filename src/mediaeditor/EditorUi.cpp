#include "mediaeditor/EditorUi.h"
#include "KitDrawing.h"

#include <algorithm>

namespace sd::mediatools::ui
{
    D2D1_RECT_F ToD2D(const RectF& r) { return { r.x, r.y, r.x + r.w, r.y + r.h }; }

    namespace
    {
        // Timecodes use tabular figures so they do not shuffle while playing.
        sd::Painter::Font Style(Font font, int align = 0)
        {
            struct Spec
            {
                float size;
                bool semibold, icon, tabular;
            };
            static constexpr Spec kSpecs[] = {
                { 15.f, true, false, false },    // Title
                { 13.f, false, false, false },   // Body
                { 13.f, true, false, false },    // BodyStrong
                { 12.f, false, false, false },   // Small
                { 12.f, true, false, false },    // Caption: a section's label (the kit's)
                { 16.f, false, true, false },    // Icon
                { 12.f, false, true, false },    // IconSmall
                { 13.f, false, false, true },    // Number
                { 15.f, true, false, true },     // NumberLarge
            };
            const auto& spec = kSpecs[static_cast<int>(font)];
            if (spec.icon)
                return { .face = sd::Painter::Font::Face::Icon, .dip = spec.size, .inUnits = true };
            auto style = kit::LineFont(spec.size, spec.semibold, align == 1 ? kit::Side::Middle : align == 2 ? kit::Side::Right : kit::Side::Left);
            style.tabular = spec.tabular;
            return style;
        }
        sd::Painter::Font Wrapped(Font font)
        {
            auto style = Style(font);
            style.wraps = style.fromTop = true;
            style.ellipsis = false;
            return style;
        }
    }

    void Painter::Fill(const RectF& r, const D2D1_COLOR_F& color, float radius)
    {
        if (r.w <= 0 || r.h <= 0)
            return;
        if (radius > 0)
            m_on.FillRounded(ToD2D(r), radius, color, 1.f);
        else
            m_on.FillBox(ToD2D(r), color);
    }

    void Painter::Stroke(const RectF& r, const D2D1_COLOR_F& color, float width, float radius)
    {
        const RectF in = r.Inset(width / 2);
        if (in.w <= 0 || in.h <= 0)
            return;
        if (radius > 0)
            m_on.OutlineRounded(ToD2D(in), radius, color, 1.f, width);
        else
            m_on.OutlineBox(ToD2D(in), color, width);
    }

    void Painter::Line(float x0, float y0, float x1, float y1, const D2D1_COLOR_F& color, float width) { m_on.Line({ x0, y0 }, { x1, y1 }, color, 1.f, width); }

    void Painter::Text(const std::wstring& text, const RectF& r, Font font, const D2D1_COLOR_F& color, int align)
    {
        if (!text.empty() && r.w > 0)
            m_on.Text(text, Style(font, align), ToD2D(r), color);
    }

    void Painter::Paragraph(const std::wstring& text, const RectF& r, Font font, const D2D1_COLOR_F& color)
    {
        if (!text.empty() && r.w > 0)
            m_on.Text(text, Wrapped(font), { r.x, r.y, r.x + r.w, r.y + 10000.f }, color);
    }

    float Painter::ParagraphHeight(const std::wstring& text, float width, Font font)
    {
        return text.empty() ? 0.f : m_on.TextSize(text, Wrapped(font), std::max(width, 1.f)).height;
    }

    float Painter::TextWidth(const std::wstring& text, Font font) { return m_on.TextWidth(text, Style(font)); }

    float Painter::CaretX(const std::wstring& text, size_t chars, Font font) { return TextWidth(text.substr(0, std::min(chars, text.size())), font); }

    size_t Painter::CharAt(const std::wstring& text, float x, Font font)
    {
        float before = 0;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const float after = CaretX(text, i + 1, font);
            if (x < (before + after) / 2)
                return i;
            before = after;
        }
        return text.size();
    }
}
