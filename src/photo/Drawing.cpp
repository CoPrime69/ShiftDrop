#include "photo/Drawing.h"
#include "Log.h"
#include "photo/Filters.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace sd::photo
{
    using canvas::Raster;

    namespace
    {
        D2D1_COLOR_F Rgb(uint32_t rgb, float alpha = 1.f)
        {
            return { ((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, alpha };
        }

        D2D1_RECT_F Rect(const RectD& r) { return { float(r.x), float(r.y), float(r.Right()), float(r.Bottom()) }; }
        D2D1_RECT_F Rect(const RectI& r) { return { float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h) }; }
        D2D1_POINT_2F Pt(PointD p) { return { float(p.x), float(p.y) }; }
        D2D1_RECT_F Whole(const Painter::Picture& p) { return { 0.f, 0.f, float(p.Pixels().w), float(p.Pixels().h) }; }

        // Everything until Done() is drawn at `scale`, with `from` in the top left corner.
        void Begin(Painter& painter, double scale, PointD from = {})
        {
            painter.Save();
            painter.Scale(float(scale), float(scale), {});
            if (from.x != 0 || from.y != 0)
                painter.Move(float(-from.x), float(-from.y));
        }
        void Done(Painter& painter) { painter.Restore(); }

        // Draws `from` (a part of the picture, in its pixels) into `to`, inside rounded corners of `radius`
        // when there are any.
        void DrawInto(Painter& painter, const Painter::Picture& picture, const D2D1_RECT_F& to, const D2D1_RECT_F& from, double radius)
        {
            const bool round = radius > 0.5;
            if (round)
                painter.Clip(to, float(radius), 1.f);
            painter.DrawPart(picture, from, to);
            if (round)
                painter.Unclip();
        }
    }

    // Average-down resize of a straight-alpha raster to exactly w x h (w, h no larger than it).
    Raster Resized(const Raster& src, unsigned w, unsigned h)
    {
        Raster out;
        if (src.Empty() || !out.Allocate(std::max(1u, w), std::max(1u, h)))
            return out;
        out.dpiX = src.dpiX;
        out.dpiY = src.dpiY;
        const double fx = double(src.width) / out.width, fy = double(src.height) / out.height;
        for (unsigned y = 0; y < out.height; ++y)
        {
            const unsigned y0 = std::min(src.height - 1, static_cast<unsigned>(y * fy));
            const unsigned y1 = std::max(y0 + 1, std::min(src.height, static_cast<unsigned>(std::ceil((y + 1) * fy))));
            for (unsigned x = 0; x < out.width; ++x)
            {
                const unsigned x0 = std::min(src.width - 1, static_cast<unsigned>(x * fx));
                const unsigned x1 = std::max(x0 + 1, std::min(src.width, static_cast<unsigned>(std::ceil((x + 1) * fx))));
                uint64_t sum[4]{}, n = 0;
                for (unsigned sy = y0; sy < y1; ++sy)
                    for (unsigned sx = x0; sx < x1; ++sx, ++n)
                    {
                        const uint8_t* p = src.At(sx, sy);
                        for (int c = 0; c < 4; ++c)
                            sum[c] += p[c];
                    }
                uint8_t* d = out.At(x, y);
                for (int c = 0; c < 4; ++c)
                    d[c] = static_cast<uint8_t>((sum[c] + n / 2) / n);
            }
        }
        return out;
    }

    std::shared_ptr<const Raster> Reduced(const std::shared_ptr<const Raster>& source, unsigned maxEdge)
    {
        if (!source || source->Empty() || std::max(source->width, source->height) <= maxEdge)
            return source;
        const double s = double(maxEdge) / std::max(source->width, source->height);
        return std::make_shared<Raster>(Resized(*source, std::max(1u, unsigned(std::lround(source->width * s))),
                                                std::max(1u, unsigned(std::lround(source->height * s)))));
    }

    Painter::Picture* Pictures::Get(Painter& painter, const std::shared_ptr<const Raster>& raster)
    {
        if (!raster || raster->Empty())
            return nullptr;
        auto& e = m_map[raster.get()];
        if (!e.picture || e.raster.lock() != raster)
        {
            e.raster = raster;
            e.picture = painter.MakePicture(Painter::Source{ raster->width, raster->height, [from = e.raster](uint32_t* to) {
                // Premultiplied, as it is drawn.
                const auto r = from.lock();
                for (size_t i = 0; r && i < r->px.size(); i += 4)
                {
                    const unsigned a = r->px[i + 3];
                    const auto part = [&](int c) { return (r->px[i + c] * a + 127) / 255; };
                    *to++ = a << 24 | part(2) << 16 | part(1) << 8 | part(0);
                }
            } });
        }
        if (e.picture && painter.CanDraw(*e.picture))
            return e.picture.get();
        log::Warn(L"photo: cannot draw a {}x{} picture", raster->width, raster->height);
        return nullptr;
    }

    // ---- Edit Photos --------------------------------------------------------------------------------

    std::shared_ptr<const Raster> AdjustOnCpu(CpuCopy& kept, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze)
    {
        const unsigned outW = std::max(1u, unsigned(std::lround(photo.width * scale)));
        const unsigned outH = std::max(1u, unsigned(std::lround(photo.height * scale)));
        nlohmann::json key = ToJson(a);
        key["scale"] = scale;
        key["w"] = outW;
        key["haze"] = haze ? reinterpret_cast<uintptr_t>(haze) : 0;
        key["src"] = reinterpret_cast<uintptr_t>(photo.raster.get());
        if (!kept.pixels || kept.key != key)
        {
            if (!kept.sized || kept.sizedFrom.lock() != photo.raster || kept.sized->width != outW || kept.sized->height != outH)
            {
                kept.sized = photo.raster->width == outW && photo.raster->height == outH ? photo.raster
                                                                                         : std::make_shared<const Raster>(Resized(*photo.raster, outW, outH));
                kept.sizedFrom = photo.raster;
            }
            auto copy = std::make_shared<Raster>(*kept.sized);
            ApplyAdjustments(*copy, a, haze, scale);
            kept.pixels = std::move(copy);
            kept.key = std::move(key);
        }
        return kept.pixels;
    }

    // ---- Annotate Photos ----------------------------------------------------------------------------

    bool MakeMarkText(const Annotation& m, const Annotations& marks, MarkText& out)
    {
        TextStyle style;
        switch (m.kind)
        {
        case Mark::Text:
        {
            const bool wrap = m.wrap;
            const float width = wrap ? float(std::max(MinTextWidth(m), m.b.x - m.a.x)) : kNoLimit;
            style.family = FontOf(m);
            style.weight = m.weight;
            style.italic = m.italic;
            style.underline = m.underline;
            style.size = m.fontSize;
            style.width = width;
            style.wrap = wrap;
            style.align = m.align;
            out.layout = LayOutText(m.text, style);
            if (!out.layout)
                return false;
            const SizeD size = out.layout->Size();
            const double textWidth = std::max<double>(size.w, m.fontSize * 0.3);
            if (!wrap && m.align != Align::Left)
                out.layout->SetWidth(float(textWidth));   // lines line up within the text's own width
            out.measured = { wrap ? double(width) : textWidth, size.h };
            out.origin = m.a;
            out.ink = m.fill ? ContrastingText(m.color) : m.color;
            return true;
        }
        case Mark::Callout:
        {
            const RectD box = canvas::FromCorners(m.a, m.b);
            if (box.w < 1 || box.h < 1)
                return false;
            const double pad = std::min(box.w, box.h) * 0.12;
            style.weight = 600;
            style.size = m.fontSize;
            style.width = float(std::max(1.0, box.w - 2 * pad));
            style.height = float(std::max(1.0, box.h - 2 * pad));
            style.wrap = style.middle = true;
            style.align = Align::Centre;
            out.layout = LayOutText(m.text, style);
            if (!out.layout)
                return false;
            out.origin = { box.x + pad, box.y + pad };
            out.clip = { box.x + pad, box.y + pad, style.width, style.height };
            out.ink = ContrastingText(m.color);
            out.measured = { box.w, box.h };
            return true;
        }
        case Mark::Number:
        {
            const double r = m.fontSize * 0.75;
            style.weight = 600;
            style.size = m.fontSize * 0.9;
            style.width = style.height = float(2 * r);
            style.middle = true;
            style.align = Align::Centre;
            out.layout = LayOutText(std::to_wstring(marks.NumberOf(m.id)), style);
            if (!out.layout)
                return false;
            out.origin = { m.a.x - r, m.a.y - r };
            out.ink = ContrastingText(m.color);
            out.measured = { style.width, style.width };
            return true;
        }
        default: return false;
        }
    }

    namespace
    {
        void DrawMarkText(Painter& painter, const MarkText& t) { t.layout->Draw(painter, t.origin, Rgb(t.ink), !t.clip.Empty()); }

        std::shared_ptr<Painter::Shape> Lines(Painter& painter, const PointD* points, size_t n, bool closed)
        {
            Painter::Figure figure{ Pt(points[0]), {}, !closed };
            for (size_t i = 1; i < n; ++i)
                figure.segments.push_back({ .to = Pt(points[i]) });
            return painter.MakeShape({ &figure, 1 });
        }

        void DrawArrow(Painter& painter, const Annotation& m, const D2D1_COLOR_F& colour)
        {
            if (std::hypot(m.b.x - m.a.x, m.b.y - m.a.y) < 0.5)
                return;
            const ArrowShape shape = ArrowGeometry(m);
            const PointD shaft[] = { m.a, shape.lineEnd };
            if (const auto line = Lines(painter, shaft, 2, false))
                painter.Stroke(*line, colour, float(m.width));
            if (const auto head = Lines(painter, shape.head, 3, true))
            {
                painter.FillShape(*head, colour, 1.f);
                painter.Stroke(*head, colour, float(shape.headStroke));
            }
        }

        void DrawCallout(Painter& painter, const Annotation& m, Annotations& marks)
        {
            const RectD box = canvas::FromCorners(m.a, m.b);
            if (box.w < 1 || box.h < 1)
                return;
            const auto fill = Rgb(m.color);
            // The tail first, so the box covers its base.
            PointD tail[3];
            CalloutTail(m, tail);
            if (const auto shape = Lines(painter, tail, 3, true))
                painter.FillShape(*shape, fill, 1.f);
            painter.FillRounded(Rect(box), float(CalloutRadius(m)), fill, 1.f);
            MarkText text;
            if (!MakeMarkText(m, marks, text))
                return;
            DrawMarkText(painter, text);
            marks.SetMeasured(m.id, text.measured);
        }

        void DrawMagnifier(Painter& painter, const Annotation& m, const Picture& photo, Pictures& pictures, const D2D1_COLOR_F& ring)
        {
            const auto* picture = pictures.Get(painter, photo.raster);
            const double R = m.radius * m.zoom;
            const float line = float(std::max(1.5, m.width * 0.6));
            painter.OutlineEllipse(Pt(m.a), float(m.radius), float(m.radius), ring, line);
            // The line joining the spot to the loupe, edge to edge.
            const double dx = m.b.x - m.a.x, dy = m.b.y - m.a.y, len = std::hypot(dx, dy);
            if (len > m.radius + R)
            {
                const double ux = dx / len, uy = dy / len;
                painter.Line(Pt({ m.a.x + ux * m.radius, m.a.y + uy * m.radius }), Pt({ m.b.x - ux * R, m.b.y - uy * R }), ring, 1.f, line);
            }
            if (picture)
            {
                if (painter.ClipEllipse(Pt(m.b), float(R), float(R)))
                {
                    // Picture point p shows at b + (p - a) * zoom.
                    painter.Save();
                    painter.Move(float(m.b.x), float(m.b.y));
                    painter.Scale(float(m.zoom), float(m.zoom), {});
                    painter.Move(float(-m.a.x), float(-m.a.y));
                    painter.DrawPart(*picture, Whole(*picture), { 0.f, 0.f, float(photo.width), float(photo.height) });
                    painter.Restore();
                }
                painter.Unclip();
            }
            painter.OutlineEllipse(Pt(m.b), float(R), float(R), ring, float(std::max(2.0, m.width)));
        }

        void DrawMark(Painter& painter, const Annotation& m, const Picture& photo, Annotations& marks, const std::map<std::wstring, Picture>& images,
                      Pictures& pictures)
        {
            const auto colour = Rgb(m.color);
            switch (m.kind)
            {
            case Mark::Arrow: DrawArrow(painter, m, colour); break;
            case Mark::Rect:
            {
                const RectD r = canvas::FromCorners(m.a, m.b);
                const PointD corners[] = { { r.x, r.y }, { r.Right(), r.y }, { r.Right(), r.Bottom() }, { r.x, r.Bottom() } };
                if (m.fill)
                    painter.FillBox(Rect(r), colour);
                else if (const auto shape = Lines(painter, corners, 4, true))
                    painter.Stroke(*shape, colour, float(m.width));
                break;
            }
            case Mark::Ellipse:
            {
                const RectD r = canvas::FromCorners(m.a, m.b);
                if (m.fill)
                    painter.FillEllipse(Pt(r.Centre()), float(r.w / 2), float(r.h / 2), colour);
                else
                    painter.OutlineEllipse(Pt(r.Centre()), float(r.w / 2), float(r.h / 2), colour, float(m.width));
                break;
            }
            case Mark::Text:
            {
                MarkText text;
                if (!MakeMarkText(m, marks, text))
                    break;
                marks.SetMeasured(m.id, text.measured);
                if (m.fill)
                {
                    const double pad = m.fontSize * 0.3;
                    const RectD box = marks.TextBox(m);
                    const RectD back{ box.x - pad, box.y - pad, box.w + 2 * pad, box.h + 2 * pad };
                    painter.FillRounded(Rect(back), float(pad), colour, 1.f);
                }
                if (!m.text.empty())
                    DrawMarkText(painter, text);
                break;
            }
            case Mark::Callout: DrawCallout(painter, m, marks); break;
            case Mark::Number:
            {
                const double r = m.fontSize * 0.75;
                painter.FillEllipse(Pt(m.a), float(r), float(r), colour);
                painter.OutlineEllipse(Pt(m.a), float(r), float(r), { 1.f, 1.f, 1.f, 0.9f }, float(std::max(1.0, r * 0.08)));
                MarkText text;
                if (MakeMarkText(m, marks, text))
                    DrawMarkText(painter, text);
                break;
            }
            case Mark::Magnifier: DrawMagnifier(painter, m, photo, pictures, colour); break;
            case Mark::Image:
            {
                const auto it = images.find(m.image);
                if (it == images.end() || it->second.Empty())
                    break;
                if (const auto* picture = pictures.Get(painter, it->second.raster))
                    painter.DrawPart(*picture, Whole(*picture), Rect(canvas::FromCorners(m.a, m.b)));
                break;
            }
            case Mark::Pen:
            case Mark::Highlighter:
            {
                if (m.points.empty())
                    break;
                // Smoothed through the midpoints, so a quick stroke doesn't look like a polygon.
                Painter::Figure stroke{ Pt(m.points[0]), {}, true };
                for (const auto& s : SmoothStroke(m.points))
                    stroke.segments.push_back({ .to = Pt(s.end), .bend = Pt(s.control) });
                const auto shape = painter.MakeShape({ &stroke, 1 });
                if (!shape)
                    break;
                // A highlighter is see-through as a whole, so where it crosses itself it isn't darker.
                constexpr float kFar = 1e6f;
                const bool marker = m.kind == Mark::Highlighter;
                if (marker)
                    painter.Clip({ -kFar, -kFar, kFar, kFar }, 0.f, kHighlighterOpacity);
                painter.Stroke(*shape, colour, float(m.width));
                if (marker)
                    painter.Unclip();
                break;
            }
            case Mark::Check:
            case Mark::Cross:
            {
                double width = 1;
                for (const auto& stroke : CheckStrokes(m, width))
                    if (const auto shape = Lines(painter, stroke.data(), stroke.size(), false))
                        painter.Stroke(*shape, colour, float(width));
                break;
            }
            }
        }
    }

    bool LayOutMarkText(const Annotation& m, const Annotations& marks, TextLayoutInfo& info, PointD& origin, SizeD* measured)
    {
        MarkText text;
        if (!MakeMarkText(m, marks, text))
            return false;
        info = text.layout->Describe();
        origin = text.origin;
        if (measured)
            *measured = text.measured;
        return true;
    }

    HRESULT DrawMarks(Painter& painter, double scale, PointD from, const Picture& photo, Annotations& marks, const std::map<std::wstring, Picture>& images,
                      Pictures& pictures, const std::function<bool(const Annotation&)>& only)
    {
        Begin(painter, scale, from);
        for (const auto& m : marks.Items())
            if (!only || only(m))
                DrawMark(painter, m, photo, marks, images, pictures);
        Done(painter);
        return S_OK;
    }

    HRESULT DrawAnnotated(Painter& painter, double scale, const Picture& photo, Annotations& marks, const std::map<std::wstring, Picture>& images,
                          Pictures& pictures)
    {
        if (photo.Empty())
            return E_INVALIDARG;
        const auto* base = pictures.Get(painter, photo.raster);
        if (!base)
            return E_OUTOFMEMORY;
        Begin(painter, scale);
        painter.DrawPart(*base, Whole(*base), { 0.f, 0.f, float(photo.width), float(photo.height) });
        Done(painter);
        return DrawMarks(painter, scale, {}, photo, marks, images, pictures, {});
    }

    // ---- Add a Background ---------------------------------------------------------------------------

    canvas::Raster ShadowMask(double w, double h, double radius, double sigma, double opacity, double& scale)
    {
        Raster out;
        if (w <= 0 || h <= 0 || sigma <= 0)
            return out;
        // About four mask pixels per sigma: plenty for something this soft.
        scale = std::clamp(4.0 / sigma, 0.005, 1.0);
        const double margin = 3 * sigma;
        const unsigned mw = std::max(1u, unsigned(std::ceil((w + 2 * margin) * scale)));
        const unsigned mh = std::max(1u, unsigned(std::ceil((h + 2 * margin) * scale)));
        Plane alpha(mw, mh);
        const double hx = w / 2, hy = h / 2, r = std::min({ radius, hx, hy });
        for (unsigned y = 0; y < mh; ++y)
            for (unsigned x = 0; x < mw; ++x)
            {
                // Signed distance from the pixel centre to the rounded rectangle, in output pixels.
                const double px = (x + 0.5) / scale - margin - hx, py = (y + 0.5) / scale - margin - hy;
                const double qx = std::abs(px) - (hx - r), qy = std::abs(py) - (hy - r);
                const double d = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - r;
                alpha.At(x, y) = float(std::clamp(0.5 - d * scale, 0.0, 1.0));
            }
        alpha = Blur(alpha, sigma * scale);
        if (!out.Allocate(mw, mh))
            return out;
        for (size_t i = 0; i < alpha.v.size(); ++i)
        {
            uint8_t* p = out.px.data() + i * 4;
            p[0] = p[1] = p[2] = 0;
            p[3] = static_cast<uint8_t>(std::clamp(std::lround(alpha.v[i] * opacity * 255), 0l, 255l));
        }
        return out;
    }

    canvas::Raster BlurredBackdrop(const canvas::Raster& source, double sigma, double outLong)
    {
        auto reduced = Reduced(std::shared_ptr<const Raster>(&source, [](const Raster*) {}), 512);
        Raster out = *reduced;
        const double s = sigma * std::max(out.width, out.height) / std::max(1.0, outLong);
        if (s < 0.3)
            return out;
        const size_t n = static_cast<size_t>(out.width) * out.height;
        for (int c = 0; c < 3; ++c)
        {
            Plane p(out.width, out.height);
            for (size_t i = 0; i < n; ++i)
                p.v[i] = out.px[i * 4 + c];
            p = Blur(p, s);
            for (size_t i = 0; i < n; ++i)
                out.px[i * 4 + c] = static_cast<uint8_t>(std::clamp(std::lround(p.v[i]), 0l, 255l));
        }
        for (size_t i = 0; i < n; ++i)
            out.px[i * 4 + 3] = 255;
        return out;
    }

    HRESULT DrawBackground(Painter& painter, double scale, const Picture& photo, const BackgroundParams& p, const BackgroundLayout& layout,
                           const Picture& backgroundImage, Pictures& pictures, BackgroundCache& cache)
    {
        if (photo.Empty())
            return E_INVALIDARG;
        auto* picture = pictures.Get(painter, photo.raster);
        if (!picture)
            return E_OUTOFMEMORY;
        Begin(painter, scale);
        const D2D1_RECT_F all{ 0.f, 0.f, float(layout.width), float(layout.height) };

        // The backdrop.
        switch (p.fill)
        {
        case Fill::Solid: painter.FillBox(all, Rgb(p.color1)); break;
        case Fill::Gradient:
        {
            const double t = p.angle * 3.14159265358979 / 180, ux = std::cos(t), uy = std::sin(t);
            const double half = (std::abs(layout.width * ux) + std::abs(layout.height * uy)) / 2;
            const PointD c{ layout.width / 2.0, layout.height / 2.0 };
            const PointD corners[] = { {}, { double(layout.width), 0 }, { double(layout.width), double(layout.height) }, { 0, double(layout.height) } };
            if (const auto shape = Lines(painter, corners, 4, true))
                painter.FillShape(*shape, { 0.f, Rgb(p.color1) }, { 1.f, Rgb(p.color2) }, Pt({ c.x - ux * half, c.y - uy * half }),
                                  Pt({ c.x + ux * half, c.y + uy * half }), 1.f);
            break;
        }
        case Fill::Blur:
        case Fill::Image:
        {
            const Picture& from = p.fill == Fill::Image && !backgroundImage.Empty() ? backgroundImage : photo;
            const double sigma = BackgroundBlurSigma(layout, p.blur);
            std::shared_ptr<const Raster> pixels = from.raster;
            if (sigma > 0.5)
            {
                const std::string key = std::format("{}:{}:{:.1f}:{}x{}", reinterpret_cast<uintptr_t>(from.raster.get()), from.raster->width, sigma,
                                                    layout.width, layout.height);
                if (cache.backdropKey != key || !cache.backdrop)
                {
                    cache.backdrop = std::make_shared<Raster>(BlurredBackdrop(*from.raster, sigma, std::max(layout.width, layout.height)));
                    cache.backdropKey = key;
                }
                pixels = cache.backdrop;
            }
            if (const auto* backdrop = pictures.Get(painter, pixels))
                painter.DrawPart(*backdrop, Rect(CoverSource({ double(pixels->width), double(pixels->height) }, { double(layout.width), double(layout.height) })), all);
            if (p.fill == Fill::Blur)   // a little darker, so the photo stands out from its own backdrop
                painter.FillBox(all, { 0.f, 0.f, 0.f, 0.12f });
            break;
        }
        }

        // The shadow.
        const RectI& pic = layout.picture;
        if (layout.shadowSigma > 0.5)
        {
            const std::string key = std::format("{}x{}:{:.1f}:{:.1f}:{:.2f}", pic.w, pic.h, layout.radius, layout.shadowSigma, layout.shadowOpacity);
            if (cache.shadowKey != key || !cache.shadow)
            {
                double s = 1;
                cache.shadow = std::make_shared<Raster>(ShadowMask(pic.w, pic.h, layout.radius, layout.shadowSigma, layout.shadowOpacity, s));
                cache.shadowKey = key;
            }
            if (const auto* shadow = pictures.Get(painter, cache.shadow))
            {
                const double m = 3 * layout.shadowSigma;
                painter.DrawPicture(*shadow, D2D1_RECT_F{ float(pic.x - m), float(pic.y - m + layout.shadowOffset), float(pic.x + pic.w + m),
                                                          float(pic.y + pic.h + m + layout.shadowOffset) }, 1.f);
            }
        }

        // The photo, with its corners rounded.
        DrawInto(painter, *picture, Rect(pic), Whole(*picture), layout.radius);
        Done(painter);
        return S_OK;
    }

    // ---- Create a Collage ---------------------------------------------------------------------------

    HRESULT DrawCollage(Painter& painter, double scale, const std::vector<Picture>& photos, const CollageParams& p, const CollageLayout& layout,
                        Pictures& pictures)
    {
        Begin(painter, scale);
        painter.FillBox({ 0.f, 0.f, float(layout.width), float(layout.height) }, Rgb(p.background));
        HRESULT hr = S_OK;
        for (const auto& cell : layout.cells)
        {
            if (cell.image < 0 || static_cast<size_t>(cell.image) >= photos.size() || photos[static_cast<size_t>(cell.image)].Empty())
                continue;
            const auto& photo = photos[static_cast<size_t>(cell.image)];
            const auto* picture = pictures.Get(painter, photo.raster);
            if (!picture)
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            const SizeD px{ double(photo.raster->width), double(photo.raster->height) };
            const RectD cellRect{ double(cell.rect.x), double(cell.rect.y), double(cell.rect.w), double(cell.rect.h) };
            if (p.fit)
                DrawInto(painter, *picture, Rect(FitInside(px, cellRect)), Whole(*picture), layout.radius);
            else
                DrawInto(painter, *picture, Rect(cellRect), Rect(CoverSource(px, { cellRect.w, cellRect.h })), layout.radius);
        }
        Done(painter);
        return hr;
    }
}
