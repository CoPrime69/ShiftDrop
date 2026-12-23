#include "platform/win/D2DPainter.h"
#include "Log.h"

#include <d2d1_1.h>

#include <cmath>

using Microsoft::WRL::ComPtr;

namespace sd
{
    namespace
    {
        struct Geometry final : Painter::Shape
        {
            ComPtr<ID2D1PathGeometry> path;
        };
        ID2D1Geometry* Of(const Painter::Shape& shape) { return static_cast<const Geometry&>(shape).path.Get(); }

        struct Image final : Painter::Picture
        {
            theme::Pixels pixels;
            std::function<void(uint32_t*)> write;   // where they come from, when they aren't kept here
            mutable ComPtr<ID2D1Bitmap> bitmap;   // for the device of `generation`
            mutable unsigned generation = 0;
            const theme::Pixels& Pixels() const override { return pixels; }
        };
    }

    void D2DPainter::SetScale(float scale)
    {
        if (scale == m_scale)
            return;
        m_scale = scale;
        m_formats.clear();
        m_otherFormats.clear();
    }

    void D2DPainter::SetBackdrop(const theme::Pixels* pixels, float step, D2D1_POINT_2F at)
    {
        if (pixels != m_backdropPx || !pixels)
            m_backdrop.Reset();
        m_backdropPx = pixels;
        m_backdropStep = step;
        m_backdropAt = at;
    }

    void D2DPainter::Begin(ID2D1RenderTarget* target, unsigned generation)
    {
        m_rt = target;
        m_saved.clear();
        m_clips.clear();
        if (generation != m_generation)
            m_backdrop.Reset();
        m_generation = generation;
    }

    ComPtr<ID2D1Factory> D2DPainter::Factory() const
    {
        ComPtr<ID2D1Factory> factory = m_d2d;
        if (!factory)
            m_rt->GetFactory(&factory);
        return factory;
    }

    std::shared_ptr<Painter::Shape> D2DPainter::MakeShape(std::span<const Figure> figures)
    {
        auto shape = std::make_shared<Geometry>();
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(Factory()->CreatePathGeometry(&shape->path)) || FAILED(shape->path->Open(&sink)))
            return nullptr;
        if (figures.size() > 1)
            sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        for (const auto& figure : figures)
        {
            sink->BeginFigure(figure.start, figure.open ? D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);
            for (const auto& s : figure.segments)
            {
                if (s.bend)
                    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(*s.bend, s.to));
                else if (s.radius > 0.f)
                    sink->AddArc(D2D1::ArcSegment(s.to, D2D1::SizeF(s.radius, s.radius), 0.f,
                                                  s.clockwise ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                                  s.large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                else
                    sink->AddLine(s.to);
            }
            sink->EndFigure(figure.open ? D2D1_FIGURE_END_OPEN : D2D1_FIGURE_END_CLOSED);
        }
        sink->Close();
        return shape;
    }

    ComPtr<ID2D1SolidColorBrush> D2DPainter::Brush(const D2D1_COLOR_F& colour, float alpha)
    {
        ComPtr<ID2D1SolidColorBrush> brush;
        m_rt->CreateSolidColorBrush(theme::WithAlpha(colour, alpha), &brush);
        return brush;
    }

    void D2DPainter::FillShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha)
    {
        if (const auto brush = Brush(colour, alpha))
            m_rt->FillGeometry(Of(shape), brush.Get());
    }

    void D2DPainter::FillShape(const Shape& shape, const Stop& first, const Stop& last, D2D1_POINT_2F from, D2D1_POINT_2F to, float alpha)
    {
        const D2D1_GRADIENT_STOP stops[] = { { first.at, first.colour }, { last.at, last.colour } };
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1LinearGradientBrush> fill;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, &collection)) &&
            SUCCEEDED(m_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(from, to), collection.Get(), &fill)))
        {
            fill->SetOpacity(alpha);
            m_rt->FillGeometry(Of(shape), fill.Get());
        }
    }

    void D2DPainter::OutlineShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha, float width, bool roundEnds)
    {
        ComPtr<ID2D1StrokeStyle> round;
        if (roundEnds)
            Factory()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &round);
        if (const auto brush = Brush(colour, alpha))
            m_rt->DrawGeometry(Of(shape), brush.Get(), width, round.Get());
    }

    void D2DPainter::Stroke(const Shape& shape, const D2D1_COLOR_F& colour, float width)
    {
        ComPtr<ID2D1StrokeStyle> round;
        Factory()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0,
                                     &round);
        if (const auto brush = Brush(colour))
            m_rt->DrawGeometry(Of(shape), brush.Get(), width, round.Get());
    }

    void D2DPainter::FillEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour)
    {
        if (const auto brush = Brush(colour))
            m_rt->FillEllipse(D2D1::Ellipse(centre, across, down), brush.Get());
    }

    void D2DPainter::OutlineEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour, float width)
    {
        if (const auto brush = Brush(colour))
            m_rt->DrawEllipse(D2D1::Ellipse(centre, across, down), brush.Get(), width);
    }

    void D2DPainter::FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha)
    {
        if (const auto brush = Brush(colour, alpha))
            m_rt->FillEllipse(D2D1::Ellipse(centre, radius, radius), brush.Get());
    }

    void D2DPainter::FillCircle(D2D1_POINT_2F centre, float radius, std::span<const Stop> stops)
    {
        std::vector<D2D1_GRADIENT_STOP> all;
        for (const auto& s : stops)
            all.push_back({ s.at, s.colour });
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1RadialGradientBrush> fill;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(all.data(), static_cast<UINT32>(all.size()), &collection)) &&
            SUCCEEDED(m_rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(centre, D2D1::Point2F(), radius, radius), collection.Get(), &fill)))
            m_rt->FillEllipse(D2D1::Ellipse(centre, radius, radius), fill.Get());
    }

    void D2DPainter::OutlineCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float width, float alpha)
    {
        if (const auto brush = Brush(colour, alpha))
            m_rt->DrawEllipse(D2D1::Ellipse(centre, radius, radius), brush.Get(), width);
    }

    bool D2DPainter::HasBackdrop()
    {
        if (!m_backdrop && m_backdropPx)
            m_backdrop = theme::ToBitmap(m_rt, *m_backdropPx);
        return m_backdrop != nullptr;
    }

    ComPtr<ID2D1BitmapBrush> D2DPainter::BackdropBrush()
    {
        ComPtr<ID2D1BitmapBrush> glass;
        m_rt->CreateBitmapBrush(m_backdrop.Get(),
                                D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), &glass);
        if (glass)
            glass->SetTransform(D2D1::Matrix3x2F::Scale(m_backdropStep, m_backdropStep) * D2D1::Matrix3x2F::Translation(m_backdropAt.x, m_backdropAt.y));
        return glass;
    }

    bool D2DPainter::FillCircleWithBackdrop(D2D1_POINT_2F centre, float radius)
    {
        if (!HasBackdrop())
            return false;
        if (const auto glass = BackdropBrush())
            m_rt->FillEllipse(D2D1::Ellipse(centre, radius, radius), glass.Get());
        return true;
    }

    bool D2DPainter::FillRoundedWithBackdrop(const D2D1_RECT_F& box, float corner)
    {
        if (!HasBackdrop())
            return false;
        if (const auto glass = BackdropBrush())
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(box, corner, corner), glass.Get());
        return true;
    }

    void D2DPainter::FillRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha)
    {
        if (const auto brush = Brush(colour, alpha))
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(box, corner, corner), brush.Get());
    }

    void D2DPainter::OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes)
    {
        ComPtr<ID2D1StrokeStyle> dashed;
        if (!dashes.empty())
            Factory()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_ROUND, 10.f,
                                                                 D2D1_DASH_STYLE_CUSTOM),
                                     dashes.data(), static_cast<UINT32>(dashes.size()), &dashed);
        if (const auto brush = Brush(colour, alpha))
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(box, corner, corner), brush.Get(), width, dashed.Get());
    }

    void D2DPainter::FillBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha)
    {
        if (const auto brush = Brush(colour, alpha))
            m_rt->FillRectangle(box, brush.Get());
    }

    void D2DPainter::OutlineBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float width, std::span<const float> dashes)
    {
        ComPtr<ID2D1StrokeStyle> dashed;
        if (!dashes.empty())
            Factory()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.f,
                                                                     D2D1_DASH_STYLE_CUSTOM, 0.f),
                                         dashes.data(), static_cast<UINT32>(dashes.size()), &dashed);
        if (const auto brush = Brush(colour))
            m_rt->DrawRectangle(box, brush.Get(), width, dashed.Get());
    }

    void D2DPainter::Line(D2D1_POINT_2F from, D2D1_POINT_2F to, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes)
    {
        ComPtr<ID2D1StrokeStyle> dashed;
        if (!dashes.empty())
            Factory()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.f,
                                                                     D2D1_DASH_STYLE_CUSTOM, 0.f),
                                         dashes.data(), static_cast<UINT32>(dashes.size()), &dashed);
        if (const auto brush = Brush(colour, alpha))
            m_rt->DrawLine(from, to, brush.Get(), width, dashed.Get());
    }

    std::shared_ptr<Painter::Picture> D2DPainter::MakePicture(theme::Pixels pixels)
    {
        auto image = std::make_shared<Image>();
        image->pixels = std::move(pixels);
        return image;
    }

    std::shared_ptr<Painter::Picture> D2DPainter::MakePicture(Source source)
    {
        auto image = std::make_shared<Image>();
        image->pixels.w = source.w;
        image->pixels.h = source.h;
        image->write = std::move(source.write);
        return image;
    }

    void D2DPainter::DrawPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to)
    {
        auto* bitmap = BitmapOf(picture);
        ComPtr<ID2D1DeviceContext> dc;
        if (!bitmap)
            return;
        if (SUCCEEDED(m_rt->QueryInterface(IID_PPV_ARGS(&dc))))
            dc->DrawBitmap(bitmap, to, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &from);
        else
            m_rt->DrawBitmap(bitmap, to, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &from);
    }

    void D2DPainter::StretchPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to)
    {
        if (auto* bitmap = BitmapOf(picture))
            m_rt->DrawBitmap(bitmap, to, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
    }

    ID2D1Bitmap* D2DPainter::BitmapOf(const Picture& picture)
    {
        const auto& image = static_cast<const Image&>(picture);
        if (!image.bitmap || image.generation != m_generation)
        {
            if (image.write)
            {
                theme::Pixels now{ std::vector<uint32_t>(static_cast<size_t>(image.pixels.w) * image.pixels.h), image.pixels.w, image.pixels.h };
                image.write(now.px.data());
                image.bitmap = theme::ToBitmap(m_rt, now);
            }
            else
                image.bitmap = theme::ToBitmap(m_rt, image.pixels);
            image.generation = m_generation;
            if (!image.bitmap && image.pixels.w && image.pixels.h)
                log::Warn(L"drawing: cannot make a {}x{} bitmap", image.pixels.w, image.pixels.h);
        }
        return image.bitmap.Get();
    }

    void D2DPainter::DrawPicture(const Picture& picture, const D2D1_RECT_F& box, float alpha)
    {
        if (auto* bitmap = BitmapOf(picture))
            m_rt->DrawBitmap(bitmap, box, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    void D2DPainter::DrawPicture(const Picture& picture, const Matrix& lies, bool sharp)
    {
        auto* bitmap = BitmapOf(picture);
        if (!bitmap)
            return;
        const auto& pixels = picture.Pixels();
        const auto box = D2D1::RectF(0, 0, float(pixels.w), float(pixels.h));
        D2D1_MATRIX_3X2_F was{};
        m_rt->GetTransform(&was);
        Transform(D2D1::Matrix3x2F(lies.xx, lies.xy, lies.yx, lies.yy, lies.x0, lies.y0));
        ComPtr<ID2D1DeviceContext> dc;
        if (SUCCEEDED(m_rt->QueryInterface(IID_PPV_ARGS(&dc))))
            dc->DrawBitmap(bitmap, box, 1.f, sharp ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        else
            m_rt->DrawBitmap(bitmap, box, 1.f, sharp ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        m_rt->SetTransform(was);
    }

    void D2DPainter::FillShape(const Shape& shape, const Picture& tile)
    {
        auto* bitmap = BitmapOf(tile);
        ComPtr<ID2D1BitmapBrush> brush;
        if (bitmap && SUCCEEDED(m_rt->CreateBitmapBrush(bitmap, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP), &brush)))
            m_rt->FillGeometry(Of(shape), brush.Get());
    }

    bool D2DPainter::DrawPicture(const Picture& picture, D2D1_POINT_2F at, float scale, float corner, float alpha)
    {
        const auto& image = static_cast<const Image&>(picture);
        auto* bitmap = BitmapOf(picture);
        if (!bitmap)
            return false;
        // A bitmap brush gives rounded corners without a clip layer.
        ComPtr<ID2D1BitmapBrush> brush;
        m_rt->CreateBitmapBrush(bitmap,
                                D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR),
                                D2D1::BrushProperties(alpha), &brush);
        if (!brush)
            return true;
        brush->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(at.x, at.y));
        const float w = static_cast<float>(image.pixels.w) * scale, h = static_cast<float>(image.pixels.h) * scale;
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(at.x, at.y, at.x + w, at.y + h), corner, corner), brush.Get());
        return true;
    }

    IDWriteTextFormat* D2DPainter::Format(const Font& font)
    {
        const bool icon = font.face == Font::Face::Icon;
        const int key = (static_cast<int>(std::lround(font.dip * 4.f)) << 9) | (font.right ? 256 : 0) | (font.inUnits ? 128 : 0) | (font.bold ? 64 : 0) | (font.left ? 32 : 0) | (icon ? 16 : 0) | (font.semibold ? 8 : 0) | (font.wraps ? 4 : 0) |
                        (font.fromTop ? 2 : 0) | (font.ellipsis ? 1 : 0);
        if (font.family && m_otherFormats.size() > 600)
            m_otherFormats.clear();
        auto& format = font.family ? m_otherFormats[std::to_wstring(key) + font.family] : m_formats[key];
        if (format || FAILED(m_dwrite->CreateTextFormat(font.family ? font.family : (icon ? m_iconFamily : m_textFamily).c_str(), nullptr,
                                                        font.bold       ? DWRITE_FONT_WEIGHT_BOLD
                                                        : font.semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                                                        : DWRITE_FONT_WEIGHT_NORMAL,
                                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, font.inUnits ? font.dip : font.dip * m_scale, L"", &format)))
            return format.Get();
        format->SetTextAlignment(font.left ? DWRITE_TEXT_ALIGNMENT_LEADING : font.right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(font.fromTop ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(font.wraps ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (font.ellipsis)
        {
            DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(m_dwrite->CreateEllipsisTrimmingSign(format.Get(), &ellipsis)))
                format->SetTrimming(&trimming, ellipsis.Get());
        }
        return format.Get();
    }

    IDWriteTypography* D2DPainter::Digits(const Font& font)
    {
        if (!font.tabular)
            return nullptr;
        if (!m_tabular && SUCCEEDED(m_dwrite->CreateTypography(&m_tabular)))
            m_tabular->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1 });
        return m_tabular.Get();
    }

    void D2DPainter::Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha)
    {
        auto* format = Format(font);
        if (text.empty() || !format || alpha <= 0.f)
            return;
        const auto brush = Brush(colour, alpha);
        if (!brush)
            return;
        if (auto* digits = Digits(font))
        {
            ComPtr<IDWriteTextLayout> layout;
            if (FAILED(m_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, std::max(box.right - box.left, 1.f),
                                                  std::max(box.bottom - box.top, 1.f), &layout)))
                return;
            layout->SetTypography(digits, { 0, static_cast<UINT32>(text.size()) });
            m_rt->DrawTextLayout({ box.left, box.top }, layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        else
            m_rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, box, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    bool D2DPainter::HasFont(const std::wstring& family)
    {
        if (const auto it = m_fonts.find(family); it != m_fonts.end())
            return it->second;
        ComPtr<IDWriteFontCollection> fonts;
        ComPtr<IDWriteFontFamily> found;
        ComPtr<IDWriteFont> font;
        UINT32 index = 0;
        BOOL exists = FALSE;
        return m_fonts[family] = SUCCEEDED(m_dwrite->GetSystemFontCollection(&fonts)) && SUCCEEDED(fonts->FindFamilyName(family.c_str(), &index, &exists)) && exists &&
                                 SUCCEEDED(fonts->GetFontFamily(index, &found)) &&
                                 SUCCEEDED(found->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font)) &&
                                 !font->IsSymbolFont();
    }

    float D2DPainter::TextWidth(const std::wstring& text, const Font& font)
    {
        return theme::TextWidth(m_dwrite, text, Format(font), Digits(font));
    }

    D2D1_SIZE_F D2DPainter::TextSize(const std::wstring& text, const Font& font, float maxWidth)
    {
        auto* format = Format(font);
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS m{};
        if (text.empty() || !format || FAILED(m_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, maxWidth, 10000.f, &layout)) ||
            FAILED(layout->GetMetrics(&m)))
            return D2D1::SizeF(0.f, 0.f);
        return D2D1::SizeF(m.widthIncludingTrailingWhitespace, m.height);
    }

    void D2DPainter::Save()
    {
        m_rt->GetTransform(&m_saved.emplace_back());
    }

    void D2DPainter::Restore()
    {
        if (m_saved.empty())
            return;
        m_rt->SetTransform(m_saved.back());
        m_saved.pop_back();
    }

    void D2DPainter::Transform(const D2D1_MATRIX_3X2_F& by)
    {
        D2D1_MATRIX_3X2_F current{};
        m_rt->GetTransform(&current);
        m_rt->SetTransform(by * current);
    }

    void D2DPainter::Move(float x, float y)
    {
        Transform(D2D1::Matrix3x2F::Translation(x, y));
    }

    void D2DPainter::Turn(float degrees, D2D1_POINT_2F centre)
    {
        Transform(D2D1::Matrix3x2F::Rotation(degrees, centre));
    }

    void D2DPainter::Scale(float x, float y, D2D1_POINT_2F centre)
    {
        Transform(D2D1::Matrix3x2F::Scale(x, y, centre));
    }

    Painter::Matrix D2DPainter::Turned(float degrees, D2D1_POINT_2F centre) const
    {
        const auto m = D2D1::Matrix3x2F::Rotation(degrees, centre);
        return { m._11, m._12, m._21, m._22, m._31, m._32 };
    }

    std::optional<Painter::PixelGrid> D2DPainter::Grid() const
    {
        // The target's pixels per unit, and whether its transform only moves (no zoom or turn): only then
        // do edges land on pixel edges we can choose.
        D2D1_MATRIX_3X2_F m{};
        m_rt->GetTransform(&m);
        if (m._11 != 1.f || m._22 != 1.f || m._12 != 0.f || m._21 != 0.f)
            return std::nullopt;
        float dx = 96.f, dy = 96.f;
        m_rt->GetDpi(&dx, &dy);
        if (dx <= 0.f || dy <= 0.f)
            return std::nullopt;
        const auto size = m_rt->GetSize();
        return PixelGrid{ m._31, m._32, dx / 96.f, dy / 96.f, D2D1::RectF(-m._31, -m._32, size.width - m._31, size.height - m._32) };
    }

    bool D2DPainter::PushClip(ID2D1Geometry* inside, float alpha)
    {
        // No layer of our own: Direct2D reuses its, which matters with many clips on a large picture.
        m_clips.emplace_back().layer = inside != nullptr;
        if (inside)
            m_rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), inside, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), alpha), nullptr);
        return inside != nullptr;
    }

    bool D2DPainter::Clip(const D2D1_RECT_F& box, float corner, float alpha)
    {
        ComPtr<ID2D1RoundedRectangleGeometry> inside;
        Factory()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box, corner, corner), &inside);
        return PushClip(inside.Get(), alpha);
    }

    bool D2DPainter::ClipEllipse(D2D1_POINT_2F centre, float across, float down)
    {
        ComPtr<ID2D1EllipseGeometry> inside;
        Factory()->CreateEllipseGeometry(D2D1::Ellipse(centre, across, down), &inside);
        return PushClip(inside.Get(), 1.f);
    }

    void D2DPainter::Clip(const D2D1_RECT_F& box)
    {
        m_clips.emplace_back().box = true;
        m_rt->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_ALIASED);
    }

    void D2DPainter::ClipTo(const D2D1_RECT_F& box)
    {
        m_clips.emplace_back().box = true;
        m_rt->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    void D2DPainter::Unclip()
    {
        if (m_clips.empty())
            return;
        if (m_clips.back().box)
            m_rt->PopAxisAlignedClip();
        else if (m_clips.back().layer)
            m_rt->PopLayer();
        m_clips.pop_back();
    }
}
