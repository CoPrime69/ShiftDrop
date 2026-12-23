#pragma once
#include "Painter.h"

#include <cairo.h>
#include <pango/pango.h>

#include <functional>
#include <map>
#include <vector>

namespace sd::linuxapp
{
    // Painter with cairo and Pango.
    class CairoPainter final : public Painter
    {
    public:
        // Draws the symbol Windows has at `icon` (Segoe Fluent Icons) in `box`, in one colour. GTK's icon
        // theme has them (WheelIcons.h); cairo alone has none.
        using DrawIcon = std::function<void(cairo_t* cr, wchar_t icon, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour)>;

        // `family`: the text's font, or several to choose from, separated by commas.
        explicit CairoPainter(const std::string& family, DrawIcon icons = {});
        ~CairoPainter();
        CairoPainter(const CairoPainter&) = delete;
        CairoPainter& operator=(const CairoPainter&) = delete;

        void SetScale(float scale);          // pixels per DIP of the text from here on
        // The screen's pixels in a unit of what is drawn in. GTK records a drawing and plays it later, so
        // the surface can't tell. 0: ask it all the same.
        void SetPixels(float perUnit) { m_pixels = perUnit; }
        void Begin(cairo_t* cr)              // draws there until the next Begin; kept by the caller
        {
            m_cr = cr;
            m_clips.clear();
        }

        cairo_t* Target() const { return m_cr; }   // for text laid out elsewhere (MarkText.cpp)

        std::shared_ptr<Shape> MakeShape(std::span<const Figure> figures) override;
        void FillShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha) override;
        void FillShape(const Shape& shape, const Stop& first, const Stop& last, D2D1_POINT_2F from, D2D1_POINT_2F to, float alpha) override;
        void OutlineShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha, float width, bool roundEnds = false) override;
        void FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        void FillCircle(D2D1_POINT_2F centre, float radius, std::span<const Stop> stops) override;
        void OutlineCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float width, float alpha = 1.f) override;
        // Wayland lets no app see what is behind its window.
        bool FillCircleWithBackdrop(D2D1_POINT_2F, float) override { return false; }
        bool FillRoundedWithBackdrop(const D2D1_RECT_F&, float) override { return false; }
        void FillRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha) override;
        void OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes = {}) override;
        void FillBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        void Line(D2D1_POINT_2F from, D2D1_POINT_2F to, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes) override;
        std::shared_ptr<Picture> MakePicture(theme::Pixels pixels) override;
        bool DrawPicture(const Picture& picture, D2D1_POINT_2F at, float scale, float corner, float alpha) override;
        void DrawPicture(const Picture& picture, const D2D1_RECT_F& box, float alpha) override;
        void DrawPicture(const Picture& picture, const Matrix& lies, bool sharp) override;
        void FillShape(const Shape& shape, const Picture& tile) override;
        void Stroke(const Shape& shape, const D2D1_COLOR_F& colour, float width) override;
        void FillEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour) override;
        void OutlineEllipse(D2D1_POINT_2F centre, float across, float down, const D2D1_COLOR_F& colour, float width) override;
        std::shared_ptr<Picture> MakePicture(Source source) override;
        bool CanDraw(const Picture&) override { return true; }   // MakePicture gave none that can't be
        void DrawPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to) override;
        void StretchPart(const Picture& picture, const D2D1_RECT_F& from, const D2D1_RECT_F& to) override { DrawPart(picture, from, to); }
        bool ClipEllipse(D2D1_POINT_2F centre, float across, float down) override;
        void OutlineBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float width, std::span<const float> dashes = {}) override;
        bool HasFont(const std::wstring& family) override;
        void Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) override;
        float TextWidth(const std::wstring& text, const Font& font) override;
        D2D1_SIZE_F TextSize(const std::wstring& text, const Font& font, float maxWidth) override;
        void Save() override;
        void Restore() override;
        void Move(float x, float y) override;
        void Turn(float degrees, D2D1_POINT_2F centre) override;
        void Scale(float x, float y, D2D1_POINT_2F centre) override;
        std::optional<PixelGrid> Grid() const override;
        bool Clip(const D2D1_RECT_F& box, float corner, float alpha = 1.f) override;
        void Clip(const D2D1_RECT_F& box) override;
        void ClipTo(const D2D1_RECT_F& box) override;
        void Unclip() override;

    private:
        // The one layout, with `text` in `font`, on one line or wrapped at `width` pixels (below 0: never).
        PangoLayout* Lay(const std::wstring& text, const Font& font, float width);
        void Rounded(const D2D1_RECT_F& box, float corner);

        std::string m_family;
        DrawIcon m_icons;
        float m_scale = 1.f;
        float m_pixels = 0.f;
        PangoContext* m_context;
        PangoLayout* m_layout;
        cairo_t* m_cr = nullptr;
        std::vector<float> m_clips;   // each one's alpha
        std::map<std::wstring, bool> m_fonts;   // HasFont
    };
}
