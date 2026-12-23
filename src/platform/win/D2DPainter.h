#pragma once
#include "Painter.h"
#include "Theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <string>

namespace sd
{
    // Painter with Direct2D and DirectWrite, on a render target of one unit per pixel (Canvas), or the
    // windows' of one per DIP (ControlKit).
    class D2DPainter final : public Painter
    {
    public:
        // `d2d`: null for the target's own factory.
        D2DPainter(ID2D1Factory* d2d, IDWriteFactory* dwrite, std::wstring textFamily, std::wstring iconFamily)
            : m_d2d(d2d), m_dwrite(dwrite), m_textFamily(std::move(textFamily)), m_iconFamily(std::move(iconFamily))
        {
        }

        // Pixels per DIP of the text from here on.
        void SetScale(float scale);
        // What the two ...WithBackdrop draw: `pixels` blown up by `step`, with its top left at `at` on the
        // target. Kept by the caller; null for none. The bitmap made of them is kept while the address is
        // the same, so before giving other pixels at that address, pass null.
        void SetBackdrop(const theme::Pixels* pixels, float step, D2D1_POINT_2F at);
        // Draws on `target` until the next Begin. `generation` changes when its device did
        // (Canvas::DeviceGeneration), as bitmaps made for the old one are no use then.
        void Begin(ID2D1RenderTarget* target, unsigned generation);
        ID2D1RenderTarget* Target() const { return m_rt; }   // for what only Direct2D draws (photo/Compose.h)

        std::shared_ptr<Shape> MakeShape(std::span<const Figure> figures) override;
        void FillShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha) override;
        void FillShape(const Shape& shape, const Stop& first, const Stop& last, D2D1_POINT_2F from, D2D1_POINT_2F to, float alpha) override;
        void OutlineShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha, float width, bool roundEnds = false) override;
        void Stroke(const Shape& shape, const D2D1_COLOR_F& colour, float width) override;
        void FillEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour) override;
        void OutlineEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour, float width) override;
        void FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        void FillCircle(D2D1_POINT_2F centre, float radius, std::span<const Stop> stops) override;
        void OutlineCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float width, float alpha = 1.f) override;
        bool FillCircleWithBackdrop(D2D1_POINT_2F centre, float radius) override;
        bool FillRoundedWithBackdrop(const D2D1_RECT_F& box, float corner) override;
        void FillRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha) override;
        void OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes = {}) override;
        void FillBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        void OutlineBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float width, std::span<const float> dashes = {}) override;
        void Line(D2D1_POINT_2F from, D2D1_POINT_2F to, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes) override;
        std::shared_ptr<Picture> MakePicture(theme::Pixels pixels) override;
        std::shared_ptr<Picture> MakePicture(Source source) override;
        bool CanDraw(const Picture& picture) override { return BitmapOf(picture) != nullptr; }
        void DrawPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to) override;
        void StretchPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to) override;
        bool DrawPicture(const Picture& picture, D2D1_POINT_2F at, float scale, float corner, float alpha) override;
        void DrawPicture(const Picture& picture, const D2D1_RECT_F& box, float alpha) override;
        void DrawPicture(const Picture& picture, const Matrix& lies, bool sharp) override;
        void FillShape(const Shape& shape, const Picture& tile) override;
        void Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        bool HasFont(const std::wstring& family) override;
        float TextWidth(const std::wstring& text, const Font& font) override;
        D2D1_SIZE_F TextSize(const std::wstring& text, const Font& font, float maxWidth) override;
        void Save() override;
        void Restore() override;
        void Move(float x, float y) override;
        void Turn(float degrees, D2D1_POINT_2F centre) override;
        void Scale(float x, float y, D2D1_POINT_2F centre) override;
        std::optional<PixelGrid> Grid() const override;
        Matrix Turned(float degrees, D2D1_POINT_2F centre) const override;
        bool Clip(const D2D1_RECT_F& box, float corner, float alpha = 1.f) override;
        void Clip(const D2D1_RECT_F& box) override;
        void ClipTo(const D2D1_RECT_F& box) override;
        bool ClipEllipse(D2D1_POINT_2F centre, float across, float down) override;
        void Unclip() override;

    private:
        Microsoft::WRL::ComPtr<ID2D1Factory> Factory() const;
        bool PushClip(ID2D1Geometry* inside, float alpha);
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Brush(const D2D1_COLOR_F& colour, float alpha = 1.f);
        IDWriteTextFormat* Format(const Font& font);
        IDWriteTypography* Digits(const Font& font);   // how its digits are set, when not as usual
        ID2D1Bitmap* BitmapOf(const Picture& picture);   // for this target
        bool HasBackdrop();   // makes its bitmap for this target
        Microsoft::WRL::ComPtr<ID2D1BitmapBrush> BackdropBrush();
        void Transform(const D2D1_MATRIX_3X2_F& by);

        ID2D1Factory* m_d2d;
        IDWriteFactory* m_dwrite;
        std::wstring m_textFamily, m_iconFamily;
        float m_scale = 1.f;
        std::map<int, Microsoft::WRL::ComPtr<IDWriteTextFormat>> m_formats;   // for m_scale
        std::map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextFormat>> m_otherFormats;   // of Font::family
        Microsoft::WRL::ComPtr<IDWriteTypography> m_tabular;
        std::map<std::wstring, bool> m_fonts;                                             // HasFont
        ID2D1RenderTarget* m_rt = nullptr;
        std::vector<D2D1_MATRIX_3X2_F> m_saved;
        struct Clipped
        {
            bool layer = false;   // false for one that could not be made
            bool box = false;     // a square one, which has no layer
        };
        std::vector<Clipped> m_clips;

        const theme::Pixels* m_backdropPx = nullptr;
        float m_backdropStep = 1.f;
        D2D1_POINT_2F m_backdropAt{};
        Microsoft::WRL::ComPtr<ID2D1Bitmap> m_backdrop;
        unsigned m_generation = 0;
    };
}
