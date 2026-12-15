#include "platform/win/D2DPainter.h"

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
    }

    void D2DPainter::SetScale(float scale)
    {
        if (scale == m_scale)
            return;
        m_scale = scale;
        m_formats.clear();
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

    std::shared_ptr<Painter::Shape> D2DPainter::MakeShape(std::span<const Figure> figures)
    {
        auto shape = std::make_shared<Geometry>();
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(m_d2d->CreatePathGeometry(&shape->path)) || FAILED(shape->path->Open(&sink)))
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
        m_rt->FillGeometry(Of(shape), Brush(colour, alpha).Get());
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
            m_d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &round);
        m_rt->DrawGeometry(Of(shape), Brush(colour, alpha).Get(), width, round.Get());
    }

    void D2DPainter::FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha)
    {
        m_rt->FillEllipse(D2D1::Ellipse(centre, radius, radius), Brush(colour, alpha).Get());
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
        m_rt->DrawEllipse(D2D1::Ellipse(centre, radius, radius), Brush(colour, alpha).Get(), width);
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
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(box, corner, corner), Brush(colour, alpha).Get());
    }

    void D2DPainter::OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width)
    {
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(box, corner, corner), Brush(colour, alpha).Get(), width);
    }

    IDWriteTextFormat* D2DPainter::Format(const Font& font)
    {
        const bool icon = font.face == Font::Face::Icon;
        const int key = (static_cast<int>(std::lround(font.dip * 4.f)) << 6) | (font.left ? 32 : 0) | (icon ? 16 : 0) | (font.semibold ? 8 : 0) | (font.wraps ? 4 : 0) |
                        (font.fromTop ? 2 : 0) | (font.ellipsis ? 1 : 0);
        auto& format = m_formats[key];
        if (format || FAILED(m_dwrite->CreateTextFormat((icon ? m_iconFamily : m_textFamily).c_str(), nullptr,
                                                        font.semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                        DWRITE_FONT_STRETCH_NORMAL, font.dip * m_scale, L"", &format)))
            return format.Get();
        format->SetTextAlignment(font.left ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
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

    void D2DPainter::Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha)
    {
        auto* format = Format(font);
        if (text.empty() || !format || alpha <= 0.f)
            return;
        m_rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, box, Brush(colour, alpha).Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    float D2DPainter::TextWidth(const std::wstring& text, const Font& font)
    {
        return theme::TextWidth(m_dwrite, text, Format(font));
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

    void D2DPainter::Clip(const D2D1_RECT_F& box, float corner)
    {
        ComPtr<ID2D1RoundedRectangleGeometry> inside;
        auto& layer = m_clips.emplace_back();
        if (SUCCEEDED(m_d2d->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box, corner, corner), &inside)) && SUCCEEDED(m_rt->CreateLayer(&layer)))
            m_rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), inside.Get()), layer.Get());
        else
            layer.Reset();
    }

    void D2DPainter::Unclip()
    {
        if (m_clips.empty())
            return;
        if (m_clips.back())
            m_rt->PopLayer();
        m_clips.pop_back();
    }
}
