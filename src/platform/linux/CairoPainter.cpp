#include "platform/linux/CairoPainter.h"
#include "Utf.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace sd::linuxapp
{
    namespace
    {
        constexpr double kPi = std::numbers::pi;

        struct Path final : Painter::Shape
        {
            std::vector<Painter::Figure> figures;
        };

        // An arc from the current point to `s.to`, as Direct2D is told one: by its radius, its direction on
        // screen and whether it is the long way round. The circle's centre follows from those.
        void Arc(cairo_t* cr, const Painter::Segment& s)
        {
            double x0 = 0, y0 = 0;
            cairo_get_current_point(cr, &x0, &y0);
            const double x1 = s.to.x, y1 = s.to.y, dx = x1 - x0, dy = y1 - y0, chord = std::hypot(dx, dy);
            if (chord < 1e-6)
                return;
            const double r = std::max<double>(s.radius, chord / 2);
            const double h = std::sqrt(std::max(0.0, r * r - chord * chord / 4));
            // From the chord's middle, to its right (on screen, y down) for a short clockwise arc.
            const double side = s.clockwise != s.large ? 1.0 : -1.0;
            const double cx = (x0 + x1) / 2 - side * h * dy / chord, cy = (y0 + y1) / 2 + side * h * dx / chord;
            const double from = std::atan2(y0 - cy, x0 - cx), to = std::atan2(y1 - cy, x1 - cx);
            if (s.clockwise)
                cairo_arc(cr, cx, cy, r, from, to);
            else
                cairo_arc_negative(cr, cx, cy, r, from, to);
        }

        void Trace(cairo_t* cr, const Painter::Shape& shape)
        {
            cairo_new_path(cr);
            for (const auto& figure : static_cast<const Path&>(shape).figures)
            {
                cairo_new_sub_path(cr);
                cairo_move_to(cr, figure.start.x, figure.start.y);
                for (const auto& s : figure.segments)
                {
                    if (s.bend)
                    {
                        // cairo's curves are cubic: the same one, with both its points two thirds of the way.
                        double x = 0, y = 0;
                        cairo_get_current_point(cr, &x, &y);
                        const double bx = s.bend->x, by = s.bend->y;
                        cairo_curve_to(cr, x + (bx - x) * 2 / 3, y + (by - y) * 2 / 3, s.to.x + (bx - s.to.x) * 2 / 3, s.to.y + (by - s.to.y) * 2 / 3, s.to.x, s.to.y);
                    }
                    else if (s.radius > 0.f)
                        Arc(cr, s);
                    else
                        cairo_line_to(cr, s.to.x, s.to.y);
                }
                if (!figure.open)
                    cairo_close_path(cr);
            }
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        }

        void Colour(cairo_t* cr, const D2D1_COLOR_F& c, float alpha)
        {
            cairo_set_source_rgba(cr, c.r, c.g, c.b, std::clamp(c.a * alpha, 0.f, 1.f));
        }

        void AddStop(cairo_pattern_t* pattern, const Painter::Stop& s, float alpha)
        {
            cairo_pattern_add_color_stop_rgba(pattern, s.at, s.colour.r, s.colour.g, s.colour.b, std::clamp(s.colour.a * alpha, 0.f, 1.f));
        }

        void Circle(cairo_t* cr, D2D1_POINT_2F centre, float radius)
        {
            cairo_new_path(cr);
            cairo_arc(cr, centre.x, centre.y, std::max(0.f, radius), 0, 2 * kPi);
            cairo_close_path(cr);
        }

        float Pixels(int pango) { return static_cast<float>(pango) / PANGO_SCALE; }

        struct Image final : Painter::Picture
        {
            theme::Pixels pixels;
            cairo_surface_t* surface = nullptr;   // on `pixels`, which are cairo's own ARGB32
            ~Image()
            {
                cairo_surface_destroy(shown);
                for (auto* half : halves)
                    cairo_surface_destroy(half);
                cairo_surface_destroy(surface);
            }
            const theme::Pixels& Pixels() const override { return pixels; }

            // cairo shrinks a large picture slowly, and the editor draws one again for every step of a drag.
            // So: it is shrunk from the smallest of these that is still larger than what is shown, each half
            // the size of the one before...
            mutable std::vector<cairo_surface_t*> halves;
            // ...and what was drawn is kept until it goes elsewhere.
            struct Where
            {
                Painter::Matrix lies;
                int left = 0, top = 0, width = 0, height = 0;   // the part that shows, in the screen's pixels
                double pixels = 0;
                bool operator==(const Where& o) const
                {
                    return lies.xx == o.lies.xx && lies.xy == o.lies.xy && lies.yx == o.lies.yx && lies.yy == o.lies.yy && lies.x0 == o.lies.x0 && lies.y0 == o.lies.y0 &&
                           left == o.left && top == o.top && width == o.width && height == o.height && pixels == o.pixels;
                }
            };
            mutable cairo_surface_t* shown = nullptr;
            mutable Where where;
        };

        // Half of a picture's size, each pixel the mean of four (of their premultiplied values).
        cairo_surface_t* Half(cairo_surface_t* of)
        {
            const int w = cairo_image_surface_get_width(of), h = cairo_image_surface_get_height(of), hw = (w + 1) / 2, hh = (h + 1) / 2;
            cairo_surface_t* half = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hw, hh);
            if (cairo_surface_status(half) != CAIRO_STATUS_SUCCESS)
                return half;
            const unsigned char* from = cairo_image_surface_get_data(of);
            unsigned char* to = cairo_image_surface_get_data(half);
            const int stride = cairo_image_surface_get_stride(of), toStride = cairo_image_surface_get_stride(half);
            for (int y = 0; y < hh; ++y)
            {
                const unsigned char* a = from + static_cast<ptrdiff_t>(2 * y) * stride;
                const unsigned char* b = from + static_cast<ptrdiff_t>(std::min(2 * y + 1, h - 1)) * stride;
                unsigned char* d = to + static_cast<ptrdiff_t>(y) * toStride;
                for (int x = 0; x < hw; ++x)
                {
                    const int l = 8 * x, r = 4 * std::min(2 * x + 1, w - 1);
                    for (int c = 0; c < 4; ++c)
                        d[4 * x + c] = static_cast<unsigned char>((a[l + c] + a[r + c] + b[l + c] + b[r + c] + 2) / 4);
                }
            }
            cairo_surface_mark_dirty(half);
            return half;
        }

        // What to shrink `image` from, when one of its pixels takes `size` of the screen's: halved while there
        // are two or more of them for each.
        cairo_surface_t* Best(const Image& image, double size)
        {
            cairo_surface_t* from = image.surface;
            for (size_t i = 0; size <= 0.5 && cairo_image_surface_get_width(from) > 1 && cairo_image_surface_get_height(from) > 1; ++i, size *= 2)
            {
                if (i == image.halves.size())
                    image.halves.push_back(Half(from));
                if (cairo_surface_status(image.halves[i]) != CAIRO_STATUS_SUCCESS)
                    break;
                from = image.halves[i];
            }
            return from;
        }

        void Ellipse(cairo_t* cr, D2D1_POINT_2F centre, float across, float down)
        {
            cairo_new_path(cr);
            if (across <= 0 || down <= 0)
                return;
            cairo_save(cr);
            cairo_translate(cr, centre.x, centre.y);
            cairo_scale(cr, across, down);
            cairo_arc(cr, 0, 0, 1, 0, 2 * kPi);
            cairo_close_path(cr);
            cairo_restore(cr);   // the path stays; a line along it is as wide all round
        }

        // `image` on `cr`, where `lies` says, at `pixels` of the screen's for a unit.
        void Place(cairo_t* cr, const Image& image, const Painter::Matrix& lies, bool sharp, double pixels)
        {
            cairo_surface_t* from = sharp ? image.surface : Best(image, std::hypot(lies.xx, lies.xy) * pixels);
            cairo_matrix_t m;
            cairo_matrix_init(&m, lies.xx, lies.xy, lies.yx, lies.yy, lies.x0, lies.y0);
            cairo_save(cr);
            cairo_transform(cr, &m);
            cairo_scale(cr, static_cast<double>(image.pixels.w) / cairo_image_surface_get_width(from), static_cast<double>(image.pixels.h) / cairo_image_surface_get_height(from));
            cairo_set_source_surface(cr, from, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), sharp ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
            cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
            cairo_new_path(cr);
            cairo_rectangle(cr, 0, 0, cairo_image_surface_get_width(from), cairo_image_surface_get_height(from));
            cairo_fill(cr);
            cairo_restore(cr);
        }
    }

    CairoPainter::CairoPainter(const std::string& family, DrawIcon icons) : m_family(family), m_icons(std::move(icons))
    {
        m_context = pango_font_map_create_context(pango_cairo_font_map_get_default());
        // Whole-pixel steps would make the text jump as the wheel springs open.
        pango_context_set_round_glyph_positions(m_context, FALSE);
        cairo_font_options_t* options = cairo_font_options_create();
        cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);   // as on Windows: there is nothing opaque under it
        cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
        pango_cairo_context_set_font_options(m_context, options);
        cairo_font_options_destroy(options);
        m_layout = pango_layout_new(m_context);
    }

    CairoPainter::~CairoPainter()
    {
        g_object_unref(m_layout);
        g_object_unref(m_context);
    }

    void CairoPainter::SetScale(float scale)
    {
        m_scale = scale;
    }

    std::shared_ptr<Painter::Shape> CairoPainter::MakeShape(std::span<const Figure> figures)
    {
        auto path = std::make_shared<Path>();
        path->figures.assign(figures.begin(), figures.end());
        return path;
    }

    void CairoPainter::FillShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha)
    {
        Trace(m_cr, shape);
        Colour(m_cr, colour, alpha);
        cairo_fill(m_cr);
    }

    void CairoPainter::FillShape(const Shape& shape, const Stop& first, const Stop& last, D2D1_POINT_2F from, D2D1_POINT_2F to, float alpha)
    {
        cairo_pattern_t* pattern = cairo_pattern_create_linear(from.x, from.y, to.x, to.y);
        AddStop(pattern, first, alpha);
        AddStop(pattern, last, alpha);
        Trace(m_cr, shape);
        cairo_set_source(m_cr, pattern);
        cairo_fill(m_cr);
        cairo_pattern_destroy(pattern);
    }

    void CairoPainter::OutlineShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha, float width, bool roundEnds)
    {
        Trace(m_cr, shape);
        Colour(m_cr, colour, alpha);
        cairo_set_line_width(m_cr, width);
        cairo_set_line_cap(m_cr, roundEnds ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
        cairo_stroke(m_cr);
    }

    void CairoPainter::FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha)
    {
        Circle(m_cr, centre, radius);
        Colour(m_cr, colour, alpha);
        cairo_fill(m_cr);
    }

    void CairoPainter::FillCircle(D2D1_POINT_2F centre, float radius, std::span<const Stop> stops)
    {
        cairo_pattern_t* pattern = cairo_pattern_create_radial(centre.x, centre.y, 0, centre.x, centre.y, radius);
        for (const auto& s : stops)
            AddStop(pattern, s, 1.f);
        Circle(m_cr, centre, radius);
        cairo_set_source(m_cr, pattern);
        cairo_fill(m_cr);
        cairo_pattern_destroy(pattern);
    }

    void CairoPainter::OutlineCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float width, float alpha)
    {
        Circle(m_cr, centre, radius);
        Colour(m_cr, colour, alpha);
        cairo_set_line_width(m_cr, width);
        cairo_stroke(m_cr);
    }

    void CairoPainter::Rounded(const D2D1_RECT_F& box, float corner)
    {
        const double r = std::min({ corner, (box.right - box.left) / 2, (box.bottom - box.top) / 2 });
        cairo_new_path(m_cr);
        cairo_arc(m_cr, box.right - r, box.top + r, r, -kPi / 2, 0);
        cairo_arc(m_cr, box.right - r, box.bottom - r, r, 0, kPi / 2);
        cairo_arc(m_cr, box.left + r, box.bottom - r, r, kPi / 2, kPi);
        cairo_arc(m_cr, box.left + r, box.top + r, r, kPi, 3 * kPi / 2);
        cairo_close_path(m_cr);
    }

    void CairoPainter::FillRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha)
    {
        Rounded(box, corner);
        Colour(m_cr, colour, alpha);
        cairo_fill(m_cr);
    }

    void CairoPainter::OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes)
    {
        Rounded(box, corner);
        Colour(m_cr, colour, alpha);
        cairo_set_line_width(m_cr, width);
        std::vector<double> lengths;
        for (const float d : dashes)
            lengths.push_back(static_cast<double>(d) * width);
        cairo_set_dash(m_cr, lengths.data(), static_cast<int>(lengths.size()), 0);
        cairo_stroke(m_cr);
        cairo_set_dash(m_cr, nullptr, 0, 0);
    }

    void CairoPainter::FillBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha)
    {
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, box.left, box.top, box.right - box.left, box.bottom - box.top);
        Colour(m_cr, colour, alpha);
        cairo_fill(m_cr);
    }

    void CairoPainter::Line(D2D1_POINT_2F from, D2D1_POINT_2F to, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes)
    {
        cairo_new_path(m_cr);
        cairo_move_to(m_cr, from.x, from.y);
        cairo_line_to(m_cr, to.x, to.y);
        Colour(m_cr, colour, alpha);
        cairo_set_line_width(m_cr, width);
        cairo_set_line_cap(m_cr, CAIRO_LINE_CAP_BUTT);
        std::vector<double> lengths;
        for (const float dash : dashes)
            lengths.push_back(static_cast<double>(dash) * width);
        cairo_set_dash(m_cr, lengths.data(), static_cast<int>(lengths.size()), 0);
        cairo_stroke(m_cr);
        cairo_set_dash(m_cr, nullptr, 0, 0);
    }

    std::shared_ptr<Painter::Picture> CairoPainter::MakePicture(theme::Pixels pixels)
    {
        if (!pixels.w || !pixels.h || pixels.px.size() < static_cast<size_t>(pixels.w) * pixels.h)
            return nullptr;
        auto image = std::make_shared<Image>();
        image->pixels = std::move(pixels);
        image->surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(image->pixels.px.data()), CAIRO_FORMAT_ARGB32,
                                                             static_cast<int>(image->pixels.w), static_cast<int>(image->pixels.h), static_cast<int>(image->pixels.w) * 4);
        return cairo_surface_status(image->surface) == CAIRO_STATUS_SUCCESS ? image : nullptr;
    }

    bool CairoPainter::DrawPicture(const Picture& picture, D2D1_POINT_2F at, float scale, float corner, float alpha)
    {
        const auto& image = static_cast<const Image&>(picture);
        Rounded({ at.x, at.y, at.x + static_cast<float>(image.pixels.w) * scale, at.y + static_cast<float>(image.pixels.h) * scale }, corner);
        cairo_save(m_cr);
        cairo_clip(m_cr);
        cairo_translate(m_cr, at.x, at.y);
        cairo_scale(m_cr, scale, scale);
        cairo_set_source_surface(m_cr, image.surface, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(m_cr), CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(m_cr), CAIRO_EXTEND_PAD);
        cairo_paint_with_alpha(m_cr, std::clamp(alpha, 0.f, 1.f));
        cairo_restore(m_cr);
        cairo_new_path(m_cr);
        return true;
    }

    void CairoPainter::DrawPicture(const Picture& picture, const D2D1_RECT_F& box, float alpha)
    {
        const auto& image = static_cast<const Image&>(picture);
        cairo_save(m_cr);
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, box.left, box.top, box.right - box.left, box.bottom - box.top);
        cairo_clip(m_cr);
        cairo_translate(m_cr, box.left, box.top);
        cairo_scale(m_cr, static_cast<double>(box.right - box.left) / image.pixels.w, static_cast<double>(box.bottom - box.top) / image.pixels.h);
        cairo_set_source_surface(m_cr, image.surface, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(m_cr), CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(m_cr), CAIRO_EXTEND_PAD);
        cairo_paint_with_alpha(m_cr, std::clamp(alpha, 0.f, 1.f));
        cairo_restore(m_cr);
        cairo_new_path(m_cr);
    }

    void CairoPainter::DrawPicture(const Picture& picture, const Matrix& lies, bool sharp)
    {
        const auto& image = static_cast<const Image&>(picture);
        double pixels = m_pixels, unused = 1;
        if (pixels <= 0)
            cairo_surface_get_device_scale(cairo_get_group_target(m_cr), &pixels, &unused);
        // What shows of it, on whole pixels of the screen. Turned or scaled as well, it is simply drawn.
        cairo_matrix_t m{};
        cairo_get_matrix(m_cr, &m);
        double left = 0, top = 0, right = 0, bottom = 0;
        cairo_clip_extents(m_cr, &left, &top, &right, &bottom);
        Image::Where where{ lies, static_cast<int>(std::floor((left + m.x0) * pixels)), static_cast<int>(std::floor((top + m.y0) * pixels)), 0, 0, pixels };
        where.width = static_cast<int>(std::ceil((right + m.x0) * pixels)) - where.left;
        where.height = static_cast<int>(std::ceil((bottom + m.y0) * pixels)) - where.top;
        if (m.xx != 1 || m.yy != 1 || m.xy != 0 || m.yx != 0 || where.width <= 0 || where.height <= 0 || where.width > 16384 || where.height > 16384)
        {
            Place(m_cr, image, lies, sharp, pixels);
            return;
        }
        const double x = where.left / pixels - m.x0, y = where.top / pixels - m.y0;
        if (!image.shown || !(image.where == where))
        {
            // A new one each time: what GTK has recorded may still hold the last.
            cairo_surface_destroy(std::exchange(image.shown, nullptr));
            cairo_surface_t* shown = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, where.width, where.height);
            cairo_surface_set_device_scale(shown, pixels, pixels);
            cairo_t* cr = cairo_create(shown);
            cairo_translate(cr, -x, -y);
            Place(cr, image, lies, sharp, pixels);
            const bool drawn = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
            cairo_destroy(cr);
            if (!drawn)
            {
                cairo_surface_destroy(shown);
                Place(m_cr, image, lies, sharp, pixels);
                return;
            }
            image.shown = shown;
            image.where = where;
        }
        cairo_save(m_cr);
        cairo_set_source_surface(m_cr, image.shown, x, y);
        cairo_pattern_set_filter(cairo_get_source(m_cr), CAIRO_FILTER_NEAREST);
        cairo_paint(m_cr);
        cairo_restore(m_cr);
    }

    void CairoPainter::FillShape(const Shape& shape, const Picture& tile)
    {
        Trace(m_cr, shape);
        cairo_set_source_surface(m_cr, static_cast<const Image&>(tile).surface, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(m_cr), CAIRO_FILTER_NEAREST);
        cairo_pattern_set_extend(cairo_get_source(m_cr), CAIRO_EXTEND_REPEAT);
        cairo_fill(m_cr);
    }

    void CairoPainter::OutlineBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float width, std::span<const float> dashes)
    {
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, box.left, box.top, box.right - box.left, box.bottom - box.top);
        Colour(m_cr, colour, 1.f);
        cairo_set_line_width(m_cr, width);
        cairo_set_line_cap(m_cr, CAIRO_LINE_CAP_BUTT);
        std::vector<double> lengths;
        for (const float d : dashes)
            lengths.push_back(static_cast<double>(d) * width);
        cairo_set_dash(m_cr, lengths.data(), static_cast<int>(lengths.size()), 0);
        cairo_stroke(m_cr);
        cairo_set_dash(m_cr, nullptr, 0, 0);
    }

    void CairoPainter::Stroke(const Shape& shape, const D2D1_COLOR_F& colour, float width)
    {
        Trace(m_cr, shape);
        Colour(m_cr, colour, 1.f);
        cairo_set_line_width(m_cr, width);
        cairo_set_line_cap(m_cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(m_cr, CAIRO_LINE_JOIN_ROUND);
        cairo_stroke(m_cr);
        cairo_set_line_cap(m_cr, CAIRO_LINE_CAP_BUTT);
        cairo_set_line_join(m_cr, CAIRO_LINE_JOIN_MITER);
    }

    void CairoPainter::FillEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour)
    {
        Ellipse(m_cr, centre, across, down);
        Colour(m_cr, colour, 1.f);
        cairo_fill(m_cr);
    }

    void CairoPainter::OutlineEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour, float width)
    {
        Ellipse(m_cr, centre, across, down);
        Colour(m_cr, colour, 1.f);
        cairo_set_line_width(m_cr, width);
        cairo_stroke(m_cr);
    }

    std::shared_ptr<Painter::Picture> CairoPainter::MakePicture(Source source)
    {
        theme::Pixels pixels;
        pixels.w = source.w;
        pixels.h = source.h;
        pixels.px.resize(static_cast<size_t>(source.w) * source.h);
        if (!pixels.px.empty())
            source.write(pixels.px.data());
        return MakePicture(std::move(pixels));   // cairo draws from them, so they are kept
    }

    void CairoPainter::DrawPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to)
    {
        const auto& image = static_cast<const Image&>(picture);
        const double sx = static_cast<double>(to.right - to.left) / (from.right - from.left), sy = static_cast<double>(to.bottom - to.top) / (from.bottom - from.top);
        if (!(sx > 0) || !(sy > 0))
            return;
        cairo_matrix_t m{};
        cairo_get_matrix(m_cr, &m);
        double pixels = 1, unused = 1;
        cairo_surface_get_device_scale(cairo_get_group_target(m_cr), &pixels, &unused);
        cairo_surface_t* source = Best(image, std::hypot(m.xx, m.yx) * std::max(sx, sy) * pixels);
        cairo_save(m_cr);
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, to.left, to.top, to.right - to.left, to.bottom - to.top);
        cairo_translate(m_cr, to.left, to.top);
        cairo_scale(m_cr, sx, sy);
        cairo_translate(m_cr, -from.left, -from.top);
        cairo_scale(m_cr, static_cast<double>(image.pixels.w) / cairo_image_surface_get_width(source), static_cast<double>(image.pixels.h) / cairo_image_surface_get_height(source));
        cairo_set_source_surface(m_cr, source, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(m_cr), CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(m_cr), CAIRO_EXTEND_PAD);
        cairo_fill(m_cr);
        cairo_restore(m_cr);
    }

    bool CairoPainter::ClipEllipse(D2D1_POINT_2F centre, float across, float down)
    {
        cairo_save(m_cr);
        Ellipse(m_cr, centre, across, down);
        cairo_clip(m_cr);
        m_clips.push_back(1.f);
        return true;
    }

    bool CairoPainter::HasFont(const std::wstring& family)
    {
        if (const auto it = m_fonts.find(family); it != m_fonts.end())
            return it->second;
        return m_fonts[family] = pango_font_map_get_family(pango_context_get_font_map(m_context), Narrow(family).c_str()) != nullptr;
    }

    PangoLayout* CairoPainter::Lay(const std::wstring& text, const Font& font, float width)
    {
        PangoFontDescription* description = pango_font_description_new();
        // One that isn't there (Windows' own) is the interface's.
        pango_font_description_set_family(description, (font.family && HasFont(font.family) ? Narrow(font.family) + ", " + m_family : m_family).c_str());
        pango_font_description_set_weight(description, font.bold ? PANGO_WEIGHT_BOLD : font.semibold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
        pango_font_description_set_absolute_size(description, font.dip * (font.inUnits ? 1.f : m_scale) * PANGO_SCALE);
        pango_layout_set_font_description(m_layout, description);
        pango_font_description_free(description);
        PangoAttrList* features = font.tabular ? pango_attr_list_new() : nullptr;
        if (features)
            pango_attr_list_insert(features, pango_attr_font_features_new("tnum=1"));
        pango_layout_set_attributes(m_layout, features);
        if (features)
            pango_attr_list_unref(features);
        const std::string utf8 = Narrow(text);
        pango_layout_set_text(m_layout, utf8.c_str(), static_cast<int>(utf8.size()));
        pango_layout_set_alignment(m_layout, font.left ? PANGO_ALIGN_LEFT : font.right ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_CENTER);
        pango_layout_set_wrap(m_layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_single_paragraph_mode(m_layout, !font.wraps);
        pango_layout_set_ellipsize(m_layout, PANGO_ELLIPSIZE_NONE);
        pango_layout_set_height(m_layout, -1);
        pango_layout_set_width(m_layout, width < 0 ? -1 : static_cast<int>(std::ceil(width * PANGO_SCALE)));
        return m_layout;
    }

    void CairoPainter::Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha)
    {
        if (text.empty() || alpha <= 0.f)
            return;
        auto tone = colour;
        tone.a = std::clamp(colour.a * alpha, 0.f, 1.f);
        if (font.face == Font::Face::Icon)
        {
            // Centred, at the font's size: the box only says where.
            const float half = font.dip * (font.inUnits ? 1.f : m_scale) / 2, x = (box.left + box.right) / 2, y = (box.top + box.bottom) / 2;
            if (m_icons)
                m_icons(m_cr, text[0], { x - half, y - half, x + half, y + half }, tone);
            return;
        }
        const float width = box.right - box.left, height = box.bottom - box.top;
        PangoLayout* layout = Lay(text, font, font.wraps || font.ellipsis ? width : -1);
        if (font.wraps && font.ellipsis)
        {
            // What is written for Segoe's narrow letters can need a line more here: a size a little
            // smaller, before any of it is cut.
            auto smaller = font;
            for (int h = 0; pango_layout_get_size(layout, nullptr, &h), Pixels(h) > height && smaller.dip > 0.8f * font.dip;)
            {
                smaller.dip -= 0.5f;
                layout = Lay(text, smaller, width);
            }
        }
        if (font.ellipsis)
        {
            pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
            pango_layout_set_height(layout, font.wraps ? static_cast<int>(height * PANGO_SCALE) : -1);
        }
        int w = 0, h = 0;
        pango_layout_get_size(layout, &w, &h);
        // A layout with a width of its own places its lines in that; one without is centred here.
        const double x = font.wraps || font.ellipsis || font.left ? box.left : font.right ? box.right - Pixels(w) : box.left + (width - Pixels(w)) / 2;
        const double y = font.fromTop ? box.top : box.top + (height - Pixels(h)) / 2;
        cairo_save(m_cr);
        cairo_rectangle(m_cr, box.left, box.top, width, height);
        cairo_clip(m_cr);
        cairo_move_to(m_cr, x, y);
        Colour(m_cr, tone, 1.f);
        pango_cairo_show_layout(m_cr, layout);
        cairo_restore(m_cr);
        cairo_new_path(m_cr);
    }

    float CairoPainter::TextWidth(const std::wstring& text, const Font& font)
    {
        if (text.empty())
            return 0.f;
        auto plain = font;
        plain.wraps = false;
        int w = 0;
        pango_layout_get_size(Lay(text, plain, -1), &w, nullptr);
        return Pixels(w);
    }

    D2D1_SIZE_F CairoPainter::TextSize(const std::wstring& text, const Font& font, float maxWidth)
    {
        if (text.empty())
            return { 0.f, 0.f };
        PangoLayout* layout = Lay(text, font, maxWidth);
        PangoRectangle logical{};
        pango_layout_get_extents(layout, nullptr, &logical);
        return { Pixels(logical.width), Pixels(logical.height) };
    }

    std::optional<Painter::PixelGrid> CairoPainter::Grid() const
    {
        cairo_matrix_t m{};
        cairo_get_matrix(m_cr, &m);
        if (m.xx != 1 || m.yy != 1 || m.xy != 0 || m.yx != 0)
            return std::nullopt;
        double sx = 1, sy = 1, left = 0, top = 0, right = 0, bottom = 0;
        cairo_surface_get_device_scale(cairo_get_group_target(m_cr), &sx, &sy);
        cairo_clip_extents(m_cr, &left, &top, &right, &bottom);
        return PixelGrid{ static_cast<float>(m.x0), static_cast<float>(m.y0), static_cast<float>(sx), static_cast<float>(sy),
                          { static_cast<float>(left), static_cast<float>(top), static_cast<float>(right), static_cast<float>(bottom) } };
    }

    bool CairoPainter::Clip(const D2D1_RECT_F& box, float corner, float alpha)
    {
        cairo_save(m_cr);
        Rounded(box, corner);
        cairo_clip(m_cr);
        m_clips.push_back(alpha);
        if (alpha < 1.f)
            cairo_push_group(m_cr);
        return true;
    }

    void CairoPainter::Clip(const D2D1_RECT_F& box)
    {
        cairo_save(m_cr);
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, std::round(box.left), std::round(box.top), std::round(box.right) - std::round(box.left), std::round(box.bottom) - std::round(box.top));
        cairo_clip(m_cr);
        m_clips.push_back(1.f);
    }

    void CairoPainter::ClipTo(const D2D1_RECT_F& box)
    {
        cairo_save(m_cr);
        cairo_new_path(m_cr);
        cairo_rectangle(m_cr, box.left, box.top, box.right - box.left, box.bottom - box.top);
        cairo_clip(m_cr);
        m_clips.push_back(1.f);
    }

    void CairoPainter::Unclip()
    {
        if (m_clips.empty())
            return;
        if (m_clips.back() < 1.f)
        {
            cairo_pop_group_to_source(m_cr);
            cairo_paint_with_alpha(m_cr, std::max(0.f, m_clips.back()));
        }
        m_clips.pop_back();
        cairo_restore(m_cr);
    }

    void CairoPainter::Save() { cairo_save(m_cr); }
    void CairoPainter::Restore() { cairo_restore(m_cr); }
    void CairoPainter::Move(float x, float y) { cairo_translate(m_cr, x, y); }

    void CairoPainter::Turn(float degrees, D2D1_POINT_2F centre)
    {
        cairo_translate(m_cr, centre.x, centre.y);
        cairo_rotate(m_cr, degrees * kPi / 180);
        cairo_translate(m_cr, -centre.x, -centre.y);
    }

    void CairoPainter::Scale(float x, float y, D2D1_POINT_2F centre)
    {
        cairo_translate(m_cr, centre.x, centre.y);
        cairo_scale(m_cr, x, y);
        cairo_translate(m_cr, -centre.x, -centre.y);
    }
}
