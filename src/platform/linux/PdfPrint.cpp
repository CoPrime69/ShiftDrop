// The Linux side of docs/PdfPrint.h: Windows measures with DirectWrite and prints through "Microsoft
// Print to PDF"; here Pango measures and cairo writes the PDF, both from the distribution. As there,
// the PDF is a real vector one, with the fonts embedded (as subsets) and the text selectable.
#include "docs/PdfPrint.h"
#include "Utf.h"
#include "platform/linux/ImageCodecs.h"

#include <cairo-pdf.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <unordered_map>

namespace sd::docs
{
    namespace
    {
        // Windows' Segoe UI and Consolas: here the desktop's own sans-serif and monospace fonts.
        const char* kBodyFont = "Sans";
        const char* kMonoFont = "Monospace";

        int FontKey(const FontStyle& f)
        {
            return static_cast<int>(f.size * 100) << 3 | (f.bold ? 1 : 0) | (f.italic ? 2 : 0) | (f.mono ? 4 : 0);
        }

        struct FontDescription
        {
            PangoFontDescription* d;
            ~FontDescription() { pango_font_description_free(d); }
        };

        // In points: Pango's units at 72 dots per inch.
        PangoFontDescription* Describe(const FontStyle& font)
        {
            PangoFontDescription* d = pango_font_description_new();
            pango_font_description_set_family(d, font.mono ? kMonoFont : kBodyFont);
            pango_font_description_set_weight(d, font.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
            pango_font_description_set_style(d, font.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
            pango_font_description_set_absolute_size(d, font.size * PANGO_SCALE);
            return d;
        }

        // What a PDF has: unhinted outlines at their exact widths, so what is measured is what is printed.
        void Unhinted(PangoContext* context)
        {
            cairo_font_options_t* options = cairo_font_options_create();
            cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
            cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
            pango_cairo_context_set_font_options(context, options);
            cairo_font_options_destroy(options);
            pango_cairo_context_set_resolution(context, 72);
            pango_context_set_round_glyph_positions(context, FALSE);
        }

        class PangoMeasure final : public ITextMeasure
        {
        public:
            PangoMeasure() : m_map(pango_cairo_font_map_new()), m_context(pango_font_map_create_context(m_map)), m_layout(nullptr)
            {
                Unhinted(m_context);
                m_layout = pango_layout_new(m_context);
            }
            ~PangoMeasure() override
            {
                g_object_unref(m_layout);
                g_object_unref(m_context);
                g_object_unref(m_map);
            }
            PangoMeasure(const PangoMeasure&) = delete;
            PangoMeasure& operator=(const PangoMeasure&) = delete;

            float Width(std::wstring_view text, const FontStyle& font) override
            {
                if (text.empty())
                    return 0;
                std::wstring key(text);
                key.push_back(static_cast<wchar_t>(0xE000 + (FontKey(font) & 0xFFF)));
                key += std::to_wstring(FontKey(font));
                if (const auto it = m_widths.find(key); it != m_widths.end())
                    return it->second;
                const auto utf8 = Narrow(text);
                FontDescription d{ Describe(font) };
                pango_layout_set_font_description(m_layout, d.d);
                pango_layout_set_text(m_layout, utf8.data(), static_cast<int>(utf8.size()));
                PangoRectangle logical{};
                pango_layout_get_extents(m_layout, nullptr, &logical);   // trailing spaces included, as DirectWrite's
                const float width = static_cast<float>(logical.width) / PANGO_SCALE;
                if (m_widths.size() > 200000)
                    m_widths.clear();
                m_widths.emplace(std::move(key), width);
                return width;
            }

            FontMetrics Metrics(const FontStyle& font) override
            {
                const int key = FontKey(font);
                if (const auto it = m_metrics.find(key); it != m_metrics.end())
                    return it->second;
                FontMetrics m{ font.size * 1.07f, font.size * 0.27f, 0 };   // as on Windows, if all else fails
                FontDescription d{ Describe(font) };
                if (PangoFontMetrics* fm = pango_context_get_metrics(m_context, d.d, nullptr))
                {
                    const float ascent = static_cast<float>(pango_font_metrics_get_ascent(fm)) / PANGO_SCALE;
                    const float descent = static_cast<float>(pango_font_metrics_get_descent(fm)) / PANGO_SCALE;
                    const float height = static_cast<float>(pango_font_metrics_get_height(fm)) / PANGO_SCALE;
                    if (ascent > 0)
                        m = FontMetrics{ ascent, descent, std::max(0.f, height - ascent - descent) };
                    pango_font_metrics_unref(fm);
                }
                m_metrics.emplace(key, m);
                return m;
            }

        private:
            PangoFontMap* m_map;
            PangoContext* m_context;
            PangoLayout* m_layout;
            std::map<int, FontMetrics> m_metrics;
            std::unordered_map<std::wstring, float> m_widths;
        };

        void SetColour(cairo_t* cr, uint32_t c)
        {
            cairo_set_source_rgb(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0, (c & 0xFF) / 255.0);
        }

        // Decodes a picture to opaque pixels flattened onto white, at most `maxW` x `maxH` (the printed
        // size at 200 DPI: sharp on paper, small in the PDF), as Windows' DecodeForPrint does.
        cairo_surface_t* DecodeForPrint(const std::string& data, uint32_t maxW, uint32_t maxH)
        {
            formats::Decoded decoded;
            std::wstring error;
            const std::span bytes(reinterpret_cast<const uint8_t*>(data.data()), data.size());
            if (FAILED(formats::DecodeBytes(bytes, decoded, error)) || decoded.image.Empty())
                return nullptr;
            formats::Image image = std::move(decoded.image);
            if (image.width > maxW || image.height > maxH)
            {
                const double s = std::min(static_cast<double>(maxW) / image.width, static_cast<double>(maxH) / image.height);
                image = formats::Resize(image, std::max(1u, static_cast<uint32_t>(image.width * s)), std::max(1u, static_cast<uint32_t>(image.height * s)));
            }
            cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, static_cast<int>(image.width), static_cast<int>(image.height));
            if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
            {
                cairo_surface_destroy(surface);
                return nullptr;
            }
            cairo_surface_flush(surface);
            unsigned char* to = cairo_image_surface_get_data(surface);
            const int stride = cairo_image_surface_get_stride(surface);
            for (uint32_t y = 0; y < image.height; ++y)
            {
                const uint8_t* from = image.Row(y);
                auto* row = reinterpret_cast<uint32_t*>(to + static_cast<size_t>(y) * static_cast<size_t>(stride));
                for (uint32_t x = 0; x < image.width; ++x, from += 4)
                {
                    // Straight alpha over white: colour * alpha + (255 - alpha).
                    const auto over = [a = from[3]](uint8_t c) { return static_cast<uint32_t>((c * a + 255 * (255 - a) + 127) / 255); };
                    row[x] = over(from[2]) << 16 | over(from[1]) << 8 | over(from[0]);
                }
            }
            cairo_surface_mark_dirty(surface);
            return surface;
        }

        cairo_status_t Append(void* closure, const unsigned char* data, unsigned int length)
        {
            static_cast<std::string*>(closure)->append(reinterpret_cast<const char*>(data), length);
            return CAIRO_STATUS_SUCCESS;
        }
    }

    bool FindPdfPrinter(std::wstring* name, std::wstring*)
    {
        if (name)
            *name = L"cairo";
        return true;   // cairo comes with the desktop, as GTK draws with it
    }

    std::unique_ptr<ITextMeasure> MakeDirectWriteMeasure(std::wstring&)
    {
        return std::make_unique<PangoMeasure>();
    }

    bool PrintPagesToPdf(const std::vector<Page>& pages, const Document& doc, const PageSetup& page, bool, bool, const std::wstring& title,
                         std::stop_token stop, const ProgressFn& progress, std::string& pdf, std::wstring& error)
    {
        std::string out;
        cairo_surface_t* surface = cairo_pdf_surface_create_for_stream(&Append, &out, page.width, page.height);
        const auto utf8Title = Narrow(title);
        cairo_pdf_surface_set_metadata(surface, CAIRO_PDF_METADATA_TITLE, utf8Title.c_str());
        cairo_t* cr = cairo_create(surface);
        PangoLayout* layout = pango_cairo_create_layout(cr);
        Unhinted(pango_layout_get_context(layout));
        pango_layout_context_changed(layout);
        const auto finish = [&] {
            g_object_unref(layout);
            cairo_destroy(cr);
            cairo_surface_finish(surface);
            const cairo_status_t status = cairo_surface_status(surface);
            cairo_surface_destroy(surface);
            return status;
        };

        for (size_t p = 0; p < pages.size(); ++p)
        {
            if (stop.stop_requested())
            {
                finish();
                error = L"cancelled";
                return false;
            }
            for (const auto& item : pages[p].items)
            {
                switch (item.kind)
                {
                case ItemKind::Text:
                    if (!item.text.empty())
                    {
                        const auto text = Narrow(item.text);
                        FontDescription d{ Describe(item.font) };
                        pango_layout_set_font_description(layout, d.d);
                        pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
                        PangoAttrList* attributes = pango_attr_list_new();
                        if (item.underline)
                            pango_attr_list_insert(attributes, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
                        pango_layout_set_attributes(layout, attributes);
                        pango_attr_list_unref(attributes);
                        SetColour(cr, item.color);
                        // `y` is the baseline, as for ExtTextOut with TA_BASELINE.
                        cairo_move_to(cr, item.x, item.y - static_cast<double>(pango_layout_get_baseline(layout)) / PANGO_SCALE);
                        pango_cairo_show_layout(cr, layout);
                    }
                    break;
                case ItemKind::Rect:
                    cairo_rectangle(cr, item.x, item.y, item.w, item.h);
                    if (item.fill != kNoColor)
                    {
                        SetColour(cr, item.fill);
                        cairo_fill_preserve(cr);
                    }
                    if (item.color != kNoColor)
                    {
                        SetColour(cr, item.color);
                        cairo_set_line_width(cr, std::max(0.12, static_cast<double>(item.lineWidth)));   // a printer's dot at least, as on Windows
                        cairo_stroke_preserve(cr);
                    }
                    cairo_new_path(cr);
                    break;
                case ItemKind::Line:
                    SetColour(cr, item.color);
                    cairo_set_line_width(cr, std::max(0.12, static_cast<double>(item.lineWidth)));
                    cairo_move_to(cr, item.x, item.y);
                    cairo_line_to(cr, item.x + item.w, item.y + item.h);
                    cairo_stroke(cr);
                    break;
                case ItemKind::Image:
                {
                    if (item.image < 0 || static_cast<size_t>(item.image) >= doc.images.size() || item.w <= 0 || item.h <= 0)
                        break;
                    const auto maxW = static_cast<uint32_t>(std::max(1.f, item.w / 72.f * 200)), maxH = static_cast<uint32_t>(std::max(1.f, item.h / 72.f * 200));
                    cairo_surface_t* picture = DecodeForPrint(doc.images[static_cast<size_t>(item.image)].data, maxW, maxH);
                    if (!picture)
                        break;
                    cairo_save(cr);
                    cairo_translate(cr, item.x, item.y);
                    cairo_scale(cr, item.w / cairo_image_surface_get_width(picture), item.h / cairo_image_surface_get_height(picture));
                    cairo_set_source_surface(cr, picture, 0, 0);
                    cairo_paint(cr);
                    cairo_restore(cr);
                    cairo_surface_destroy(picture);
                    break;
                }
                }
            }
            cairo_show_page(cr);
            if (progress)
                progress(0.1 + 0.8 * static_cast<double>(p + 1) / static_cast<double>(pages.size()));
        }
        if (const cairo_status_t status = finish(); status != CAIRO_STATUS_SUCCESS)
        {
            error = std::format(L"cannot write the PDF ({})", Widen(cairo_status_to_string(status)));
            return false;
        }
        pdf = std::move(out);
        if (progress)
            progress(1.0);
        return true;
    }
}
