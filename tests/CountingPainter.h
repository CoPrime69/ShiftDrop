#pragma once
#include "Painter.h"

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace sd::test
{
    // Measures text as 7 px a letter, and counts what is drawn.
    struct CountingPainter final : Painter
    {
        struct Nothing final : Shape
        {
        };
        std::shared_ptr<Shape> MakeShape(std::span<const Figure>) override { return std::make_shared<Nothing>(); }
        void FillShape(const Shape&, const D2D1_COLOR_F&, float) override { ++shapes; }
        void FillShape(const Shape&, const Stop&, const Stop&, D2D1_POINT_2F, D2D1_POINT_2F, float) override { ++lit; }
        void OutlineShape(const Shape&, const D2D1_COLOR_F&, float, float, bool) override {}
        void Stroke(const Shape&, const D2D1_COLOR_F&, float) override { ++shapes; }
        void FillEllipse(D2D1_POINT_2F, float, float, const D2D1_COLOR_F&) override {}
        void OutlineEllipse(D2D1_POINT_2F, float, float, const D2D1_COLOR_F&, float) override {}
        void FillCircle(D2D1_POINT_2F, float, const D2D1_COLOR_F&, float) override {}
        void FillCircle(D2D1_POINT_2F, float, std::span<const Stop>) override {}
        void OutlineCircle(D2D1_POINT_2F, float, const D2D1_COLOR_F&, float, float) override {}
        bool FillCircleWithBackdrop(D2D1_POINT_2F, float) override { return false; }
        bool FillRoundedWithBackdrop(const D2D1_RECT_F&, float) override { return false; }
        void FillRounded(const D2D1_RECT_F&, float, const D2D1_COLOR_F&, float) override {}
        void OutlineRounded(const D2D1_RECT_F&, float, const D2D1_COLOR_F&, float, float, std::span<const float>) override {}
        void FillBox(const D2D1_RECT_F&, const D2D1_COLOR_F&, float) override {}
        void Line(D2D1_POINT_2F, D2D1_POINT_2F, const D2D1_COLOR_F&, float, float, std::span<const float>) override {}
        struct Image final : Picture
        {
            theme::Pixels pixels;
            const theme::Pixels& Pixels() const override { return pixels; }
        };
        std::shared_ptr<Picture> MakePicture(theme::Pixels pixels) override
        {
            auto image = std::make_shared<Image>();
            image->pixels = std::move(pixels);
            return image;
        }
        std::shared_ptr<Picture> MakePicture(Source source) override
        {
            return MakePicture(theme::Pixels{ {}, source.w, source.h });
        }
        bool CanDraw(const Picture&) override { return true; }
        void DrawPart(const Picture&, const D2D1_RECT_F&, const D2D1_RECT_F&) override { ++pictures; }
        void StretchPart(const Picture&, const D2D1_RECT_F&, const D2D1_RECT_F&) override { ++pictures; }
        bool DrawPicture(const Picture&, D2D1_POINT_2F, float, float, float) override
        {
            ++pictures;
            return true;
        }
        void DrawPicture(const Picture&, const D2D1_RECT_F&, float) override { ++pictures; }
        void DrawPicture(const Picture&, const Matrix&, bool) override { ++pictures; }
        void FillShape(const Shape&, const Picture&) override { ++shapes; }
        void OutlineBox(const D2D1_RECT_F&, const D2D1_COLOR_F&, float, std::span<const float>) override {}
        bool HasFont(const std::wstring&) override { return true; }
        void Text(const std::wstring& text, const Font&, const D2D1_RECT_F&, const D2D1_COLOR_F&, float alpha) override
        {
            if (alpha > 0.f)
                texts.push_back(text);
        }
        float TextWidth(const std::wstring& text, const Font&) override { return 7.f * static_cast<float>(text.size()); }
        D2D1_SIZE_F TextSize(const std::wstring& text, const Font& font, float) override { return { TextWidth(text, font), 16.f }; }
        void Save() override { ++depth; }
        void Restore() override { --depth; }
        std::optional<PixelGrid> Grid() const override { return std::nullopt; }
        bool Clip(const D2D1_RECT_F&, float, float) override
        {
            ++depth;
            return true;
        }
        void Clip(const D2D1_RECT_F&) override { ++depth; }
        void ClipTo(const D2D1_RECT_F&) override { ++depth; }
        bool ClipEllipse(D2D1_POINT_2F, float, float) override
        {
            ++depth;
            return true;
        }
        void Unclip() override { --depth; }
        void Move(float, float) override {}
        void Turn(float, D2D1_POINT_2F) override {}
        void Scale(float, float, D2D1_POINT_2F) override {}
        bool Wrote(const std::wstring& text) const { return std::find(texts.begin(), texts.end(), text) != texts.end(); }

        int shapes = 0, lit = 0, pictures = 0, depth = 0;
        std::vector<std::wstring> texts;
    };
}
