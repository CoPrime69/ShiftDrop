#pragma once
#include "platform/DrawTypes.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace sd::theme
{
    struct Pixels   // CPU copy of an image, so D2D bitmaps can be rebuilt after a device loss
    {
        std::vector<uint32_t> px;   // premultiplied BGRA, top-down
        unsigned w = 0, h = 0;
    };
}

namespace sd
{
    // What the wheel, the top panel and the Float shelf are drawn with (WheelDrawing.h, PanelDrawing.h,
    // shelf/ShelfDrawing.h), in the order they are drawn: filled and outlined shapes, gradients, and text in a box. Each platform's is one of these:
    // Windows' calls Direct2D and DirectWrite (platform/win/D2DPainter.h).
    // Lengths are pixels; colours are not premultiplied. `alpha` multiplies the colour's own.
    class Painter
    {
    public:
        // A shape of lines, circular arcs and curves.
        struct Segment
        {
            D2D1_POINT_2F to;
            float radius = 0.f;       // 0: a straight line
            bool clockwise = true;    // on screen
            bool large = false;       // more than half the circle
            std::optional<D2D1_POINT_2F> bend = {};   // instead: a curve pulled toward this point (quadratic)
        };
        struct Figure
        {
            D2D1_POINT_2F start;
            std::vector<Segment> segments;
            bool open = false;        // a line that doesn't come back to its start: only to be outlined
        };
        // The platform's own form of one or more figures (inside an even number of them is outside). It can
        // be kept and drawn again, with the painter that made it. Null when it can't be made.
        class Shape
        {
        public:
            virtual ~Shape() = default;
        };
        virtual std::shared_ptr<Shape> MakeShape(std::span<const Figure> figures) = 0;

        struct Stop
        {
            float at;   // 0..1
            D2D1_COLOR_F colour;
        };

        virtual void FillShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha) = 0;
        // From one colour at `from` to another at `to`, both of them at `alpha`.
        virtual void FillShape(const Shape& shape, const Stop& first, const Stop& last, D2D1_POINT_2F from, D2D1_POINT_2F to, float alpha) = 0;
        virtual void OutlineShape(const Shape& shape, const D2D1_COLOR_F& colour, float alpha, float width, bool roundEnds = false) = 0;

        virtual void FillCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float alpha = 1.f) = 0;
        // Outward from the centre.
        virtual void FillCircle(D2D1_POINT_2F centre, float radius, std::span<const Stop> stops) = 0;
        virtual void OutlineCircle(D2D1_POINT_2F centre, float radius, const D2D1_COLOR_F& colour, float width, float alpha = 1.f) = 0;
        // With the blurred picture of what is behind the window (the Glass style). False: there is none.
        virtual bool FillCircleWithBackdrop(D2D1_POINT_2F centre, float radius) = 0;
        virtual bool FillRoundedWithBackdrop(const D2D1_RECT_F& box, float corner) = 0;

        virtual void FillRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha) = 0;
        // `dashes`: how long each dash is and each gap after it, in line widths; none for a whole line.
        virtual void OutlineRounded(const D2D1_RECT_F& box, float corner, const D2D1_COLOR_F& colour, float alpha, float width, std::span<const float> dashes = {}) = 0;
        virtual void FillBox(const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) = 0;
        virtual void Line(D2D1_POINT_2F from, D2D1_POINT_2F to, const D2D1_COLOR_F& colour, float alpha, float width) = 0;

        // The platform's own form of an image, kept and drawn again as a Shape is.
        class Picture
        {
        public:
            virtual ~Picture() = default;
            virtual const theme::Pixels& Pixels() const = 0;
        };
        virtual std::shared_ptr<Picture> MakePicture(theme::Pixels pixels) = 0;
        // With its top left at `at`, `scale` times its size, its corners rounded. False: it can't be drawn.
        virtual bool DrawPicture(const Picture& picture, D2D1_POINT_2F at, float scale, float corner, float alpha) = 0;

        // Text is centred across its box, or starts at its left, or ends at its right.
        struct Font
        {
            enum class Face { Text, Icon };   // Icon: a symbol by its Segoe Fluent Icons code point
            Face face = Face::Text;
            float dip = 0.f;          // its size, times the window's scale when drawn
            bool semibold = false;
            bool bold = false;
            bool wraps = false;       // on as many lines as it needs, else on one
            bool fromTop = false;     // starts at the box's top, else centred down it too
            bool left = false;
            bool right = false;
            bool ellipsis = false;    // ends in "…" when it does not fit, else runs on to the box's edge
            bool inUnits = false;     // its size is in what is being drawn in, not times the window's scale
        };
        virtual void Text(const std::wstring& text, const Font& font, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour, float alpha = 1.f) = 0;
        // How wide it is on one line, and how big it is wrapped at `maxWidth`.
        virtual float TextWidth(const std::wstring& text, const Font& font) = 0;
        virtual D2D1_SIZE_F TextSize(const std::wstring& text, const Font& font, float maxWidth) = 0;

        // Everything drawn until Restore is moved, turned or scaled as well, on top of what already is.
        virtual void Save() = 0;
        virtual void Restore() = 0;
        virtual void Move(float x, float y) = 0;
        virtual void Turn(float degrees, D2D1_POINT_2F centre) = 0;   // clockwise
        virtual void Scale(float x, float y, D2D1_POINT_2F centre) = 0;

        // How the target's pixels lie under what is being drawn in, so edges can be put on whole ones. None
        // once it is scaled or turned: then they can't.
        struct PixelGrid
        {
            float x = 0.f, y = 0.f;             // how far what is drawn in has been moved
            float scaleX = 1.f, scaleY = 1.f;   // pixels per unit
            D2D1_RECT_F bounds{};               // what can be drawn on
        };
        virtual std::optional<PixelGrid> Grid() const = 0;

        // What is drawn until Unclip shows only inside this box, and all of it at `alpha`, as one picture.
        // False when it can't be: then it shows as if there were no Clip.
        virtual bool Clip(const D2D1_RECT_F& box, float corner, float alpha = 1.f) = 0;
        virtual void Clip(const D2D1_RECT_F& box) = 0;   // square corners, to whole pixels
        virtual void Unclip() = 0;

    protected:
        ~Painter() = default;
    };
}
