// The Linux side of photo/MarkText.h: Pango lays a mark's text out and draws it where the painter it is
// given draws (CairoPainter.h). A position in a text is a character, which here is a whole code point.
#include "photo/MarkText.h"
#include "Strings.h"
#include "Utf.h"
#include "platform/linux/CairoPainter.h"

#include <hb-ot.h>
#include <hb-subset.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <format>
#include <memory>
#include <mutex>
#include <utility>

namespace sd::photo
{
    namespace
    {
        // For a font that isn't there, as Windows' own: the closest free ones to Segoe UI.
        constexpr char kFallback[] = "Adwaita Sans, Inter, Cantarell, Noto Sans, sans-serif";

        double Units(int pango) { return static_cast<double>(pango) / PANGO_SCALE; }

        // The file of a font, for a PDF. A variable font's is made to what is drawn of it (its weight, its
        // optical size): a PDF has only plain ones.
        bool ReadFont(void* font, FontFile& out)
        {
            hb_font_t* drawn = pango_font_get_hb_font(static_cast<PangoFont*>(font));
            hb_face_t* face = drawn ? hb_font_get_face(drawn) : nullptr;
            if (!face)
                return false;
            const std::unique_ptr<hb_blob_t, decltype(&hb_blob_destroy)> file(hb_face_reference_blob(face), &hb_blob_destroy);
            unsigned size = 0, axes = 0;
            const char* data = hb_blob_get_data(file.get(), &size);
            if (!data || size == 0 || size > (256u << 20))
                return false;
            out.index = hb_face_get_index(face) & 0xFFFF;   // above: a named instance of it
            out.key = std::format("{}#{}", static_cast<const void*>(data), out.index);
            const float* at = hb_font_get_var_coords_design(drawn, &axes);
            if (!hb_ot_var_has_data(face))
            {
                out.bytes.assign(data, size);
                return true;
            }
            const std::unique_ptr<hb_subset_input_t, decltype(&hb_subset_input_destroy)> input(hb_subset_input_create_or_fail(), &hb_subset_input_destroy);
            if (!input)
                return false;
            hb_subset_input_keep_everything(input.get());
            hb_subset_input_set_flags(input.get(), HB_SUBSET_FLAGS_RETAIN_GIDS | HB_SUBSET_FLAGS_NOTDEF_OUTLINE | HB_SUBSET_FLAGS_GLYPH_NAMES);
            std::vector<hb_ot_var_axis_info_t> infos(hb_ot_var_get_axis_count(face));
            unsigned count = static_cast<unsigned>(infos.size());
            hb_ot_var_get_axis_infos(face, 0, &count, infos.data());
            for (unsigned i = 0; i < count; ++i)
            {
                const float value = at && i < axes ? at[i] : infos[i].default_value;
                hb_subset_input_pin_axis_location(input.get(), face, infos[i].tag, value);
                out.key += std::format(",{}", value);
            }
            const std::unique_ptr<hb_face_t, decltype(&hb_face_destroy)> plain(hb_subset_or_fail(face, input.get()), &hb_face_destroy);
            if (!plain)
                return false;
            const std::unique_ptr<hb_blob_t, decltype(&hb_blob_destroy)> made(hb_face_reference_blob(plain.get()), &hb_blob_destroy);
            data = hb_blob_get_data(made.get(), &size);
            out.index = 0;
            out.bytes.assign(data ? data : "", data ? size : 0);
            return !out.bytes.empty();
        }

        struct PangoText final : LaidOutText
        {
            PangoContext* context = nullptr;
            PangoLayout* layout = nullptr;
            std::vector<int> bytes;   // where each character starts in the UTF-8 Pango has, and where it ends
            std::wstring text;
            TextStyle style;

            ~PangoText() override
            {
                g_clear_object(&layout);
                g_clear_object(&context);
            }

            // Where the layout is in its box: Pango lines lines up with each other, or in a width it wraps at.
            PointD Offset() const
            {
                const SizeD size = Size();
                PointD at;
                if (!style.wrap && style.width < kNoLimit && style.align != Align::Left)
                    at.x = (style.width - size.w) * (style.align == Align::Centre ? 0.5 : 1.0);
                if (style.middle && style.height < kNoLimit)
                    at.y = (style.height - size.h) / 2;
                return at;
            }
            SizeD Size() const override
            {
                PangoRectangle logical{};
                pango_layout_get_extents(layout, nullptr, &logical);
                return { Units(logical.width), Units(logical.height) };
            }
            void SetWidth(float width) override
            {
                style.width = width;
                if (style.wrap)
                    pango_layout_set_width(layout, static_cast<int>(width * PANGO_SCALE));
            }

            TextLayoutInfo Describe() const override
            {
                TextLayoutInfo info;
                const SizeD size = Size();
                const PointD at = Offset();
                info.width = size.w;
                info.height = size.h;
                const size_t n = text.size();
                info.caretX.assign(n + 1, at.x);
                for (size_t i = 0; i <= n; ++i)
                {
                    // The end of a text that doesn't end in a line break is the last character's far edge.
                    const bool end = i == n && n > 0 && text[n - 1] != L'\n';
                    PangoRectangle r{};
                    pango_layout_index_to_pos(layout, bytes[end ? n - 1 : i], &r);
                    info.caretX[i] = at.x + Units(end ? r.x + r.width : r.x);
                }
                const auto character = [&](int byte) { return static_cast<size_t>(std::lower_bound(bytes.begin(), bytes.end(), byte) - bytes.begin()); };
                PangoLayoutIter* it = pango_layout_get_iter(layout);
                do
                {
                    const PangoLayoutLine* row = pango_layout_iter_get_line_readonly(it);
                    PangoRectangle r{};
                    int top = 0, bottom = 0;
                    pango_layout_iter_get_line_extents(it, nullptr, &r);
                    pango_layout_iter_get_line_yrange(it, &top, &bottom);
                    TextLine line;
                    const int start = pango_layout_line_get_start_index(const_cast<PangoLayoutLine*>(row)), length = pango_layout_line_get_length(const_cast<PangoLayoutLine*>(row));
                    line.start = std::min(character(start), n);
                    line.end = std::min(character(start + length), n);
                    line.top = Units(top);
                    line.height = Units(bottom - top);
                    line.left = at.x + Units(r.x);
                    line.right = at.x + Units(r.x + r.width);
                    info.lines.push_back(line);
                } while (pango_layout_iter_next_line(it));
                pango_layout_iter_free(it);
                return info;
            }

            void Draw(Painter& painter, PointD to, const D2D1_COLOR_F& ink, bool clipped) const override
            {
                cairo_t* cr = static_cast<linuxapp::CairoPainter&>(painter).Target();
                const PointD at = Offset();
                cairo_save(cr);
                if (clipped)
                {
                    cairo_new_path(cr);
                    cairo_rectangle(cr, to.x, to.y, style.width, style.height);
                    cairo_clip(cr);
                }
                cairo_move_to(cr, to.x + at.x, to.y + at.y);
                cairo_set_source_rgba(cr, ink.r, ink.g, ink.b, ink.a);
                pango_cairo_show_layout(cr, layout);
                cairo_restore(cr);
                cairo_new_path(cr);
            }

            TextGlyphs Glyphs(PointD to) const override
            {
                TextGlyphs out;
                const PointD at = Offset();
                const char* utf8 = pango_layout_get_text(layout);
                PangoLayoutIter* it = pango_layout_get_iter(layout);
                do
                {
                    const PangoLayoutRun* run = pango_layout_iter_get_run_readonly(it);
                    if (!run)
                        continue;   // the end of a line
                    const PangoItem& item = *run->item;
                    const PangoGlyphString& glyphs = *run->glyphs;
                    PangoRectangle r{};
                    pango_layout_iter_get_run_extents(it, nullptr, &r);
                    const double left = to.x + at.x + Units(r.x), baseline = to.y + at.y + Units(pango_layout_iter_get_baseline(it));

                    TextGlyphs::Run made;
                    made.face = { g_object_ref(item.analysis.font), [](void* font) { g_object_unref(font); } };
                    made.read = &ReadFont;
                    auto& g = made.glyphs;
                    g.size = style.size;
                    g.rtl = item.analysis.level % 2 != 0;
                    g.origin = { g.rtl ? left + Units(r.width) : left, baseline };
                    for (int n = 0; n < glyphs.num_glyphs; ++n)
                    {
                        // Pango has them from left to right; they are given in the order they are read.
                        const int k = g.rtl ? glyphs.num_glyphs - 1 - n : n;
                        const PangoGlyphInfo& glyph = glyphs.glyphs[k];
                        const double advance = Units(glyph.geometry.width);
                        if (glyph.glyph == PANGO_GLYPH_EMPTY)
                        {
                            // Nothing to see, but what comes after it goes on from its end.
                            if (g.advances.empty())
                                g.origin.x += g.rtl ? -advance : advance;
                            else
                                g.advances.back() += advance;
                            continue;
                        }
                        if (glyph.glyph > 0xFFFF)
                            made.read = nullptr;   // a letter no font has: drawn as a box, which no font file holds
                        g.glyphs.push_back(static_cast<uint16_t>(glyph.glyph));
                        g.advances.push_back(advance);
                        g.offsets.push_back({ Units(glyph.geometry.x_offset) * (g.rtl ? -1 : 1), -Units(glyph.geometry.y_offset) });
                        // Each cluster's characters go with its first glyph (for copying and searching the text).
                        const int start = glyphs.log_clusters[k];
                        const bool first = n == 0 || glyphs.log_clusters[g.rtl ? k + 1 : k - 1] != start;
                        int end = item.length;
                        for (int o = 0; o < glyphs.num_glyphs; ++o)
                            if (glyphs.log_clusters[o] > start)
                                end = std::min(end, glyphs.log_clusters[o]);
                        g.text.push_back(first ? Widen(std::string_view(utf8 + item.offset + start, static_cast<size_t>(end - start))) : std::wstring());
                    }
                    if (style.underline)
                    {
                        PangoFontMetrics* metrics = pango_font_get_metrics(item.analysis.font, item.analysis.language);
                        out.lines.push_back({ left, baseline - Units(pango_font_metrics_get_underline_position(metrics)), Units(r.width),
                                              std::max(0.1, Units(pango_font_metrics_get_underline_thickness(metrics))) });
                        pango_font_metrics_unref(metrics);
                    }
                    if (!g.glyphs.empty())
                        out.runs.push_back(std::move(made));
                } while (pango_layout_iter_next_run(it));
                pango_layout_iter_free(it);
                return out;
            }
        };
    }

    std::unique_ptr<LaidOutText> LayOutText(const std::wstring& text, const TextStyle& s)
    {
        auto out = std::make_unique<PangoText>();
        out->text = text;
        out->style = s;
        PangoFontMap* fonts = pango_cairo_font_map_get_default();   // the thread's own
        out->context = pango_font_map_create_context(fonts);
        // The same layout at every size it is drawn: the preview is smaller than what is saved.
        pango_context_set_round_glyph_positions(out->context, FALSE);
        cairo_font_options_t* options = cairo_font_options_create();
        cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
        cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
        cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
        pango_cairo_context_set_font_options(out->context, options);
        cairo_font_options_destroy(options);
        out->layout = pango_layout_new(out->context);

        const std::string family = Narrow(s.family);
        PangoFontDescription* font = pango_font_description_new();
        pango_font_description_set_family(font, pango_font_map_get_family(fonts, family.c_str()) ? (family + ", " + kFallback).c_str() : kFallback);
        pango_font_description_set_weight(font, static_cast<PangoWeight>(std::clamp(s.weight, 100, 1000)));
        pango_font_description_set_style(font, s.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
        pango_font_description_set_absolute_size(font, std::max(1.0, s.size) * PANGO_SCALE);
        pango_layout_set_font_description(out->layout, font);
        pango_font_description_free(font);

        std::string utf8;
        for (const wchar_t c : text)
        {
            out->bytes.push_back(static_cast<int>(utf8.size()));
            utf8 += Narrow(std::wstring_view(&c, 1));
        }
        out->bytes.push_back(static_cast<int>(utf8.size()));
        pango_layout_set_text(out->layout, utf8.c_str(), static_cast<int>(utf8.size()));
        pango_layout_set_alignment(out->layout, s.align == Align::Centre ? PANGO_ALIGN_CENTER : s.align == Align::Right ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
        if (s.wrap)
        {
            pango_layout_set_wrap(out->layout, PANGO_WRAP_WORD_CHAR);
            pango_layout_set_width(out->layout, static_cast<int>(s.width * PANGO_SCALE));
        }
        if (s.underline)
        {
            PangoAttrList* attributes = pango_attr_list_new();
            pango_attr_list_insert(attributes, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
            pango_layout_set_attributes(out->layout, attributes);
            pango_attr_list_unref(attributes);
        }
        return out;
    }

    std::wstring FontInUse(const std::wstring& family)
    {
        PangoFontMap* fonts = pango_cairo_font_map_get_default();
        if (pango_font_map_get_family(fonts, Narrow(family).c_str()))
            return family;
        // The first of the fallbacks that is there, as Pango takes it.
        for (std::string_view rest = kFallback; !rest.empty();)
        {
            const size_t comma = rest.find(", ");
            const std::string name(rest.substr(0, comma));
            if (pango_font_map_get_family(fonts, name.c_str()))
                return Widen(name);
            rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 2);
        }
        return family;
    }

    const std::vector<std::wstring>& SystemFontFamilies()
    {
        static const std::vector<std::wstring> all = [] {
            std::vector<std::wstring> names;
            PangoFontFamily** families = nullptr;
            int count = 0;
            pango_font_map_list_families(pango_cairo_font_map_get_default(), &families, &count);
            for (int i = 0; i < count; ++i)
                names.push_back(Widen(pango_font_family_get_name(families[i])));
            g_free(families);
            std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) { return LowerAnyLetter(a) < LowerAnyLetter(b); });
            names.erase(std::unique(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) { return EqualsNoCase(a, b); }), names.end());
            return names;
        }();
        return all;
    }
}
