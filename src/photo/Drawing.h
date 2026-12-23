#pragma once
#include "Painter.h"
#include "canvas/Raster.h"
#include "photo/Adjust.h"
#include "photo/Annotations.h"
#include "photo/Layout.h"
#include "photo/MarkText.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Drawing the photo tools' results, on every platform, through Painter.h. The editors' live previews and
// the engine's exports call the same functions, the preview at a smaller `scale` (output pixels per
// full-size pixel) and from smaller copies of the pictures, so what the editor shows is what gets saved.
// Every function draws in full-size coordinates: it sets the scale itself. (Edit Photos: Render.h.)
namespace sd::photo
{
    // A picture to draw: the pixels (possibly a reduced copy) and its full size.
    struct Picture
    {
        std::shared_ptr<const canvas::Raster> raster;
        int width = 0, height = 0;   // full size; equal to the raster's for exports
        bool Empty() const { return !raster || raster->Empty(); }
        static Picture Of(std::shared_ptr<const canvas::Raster> r)
        {
            Picture p;
            p.width = r ? static_cast<int>(r->width) : 0;
            p.height = r ? static_cast<int>(r->height) : 0;
            p.raster = std::move(r);
            return p;
        }
    };

    // The painter's form of the pictures a result uses, kept between renders.
    class Pictures
    {
    public:
        // Null when the painter can't draw one so large.
        Painter::Picture* Get(Painter& painter, const std::shared_ptr<const canvas::Raster>& raster);
        void Clear() { m_map.clear(); }

    private:
        struct Entry
        {
            std::weak_ptr<const canvas::Raster> raster;   // a freed raster's address can come back for a new one
            std::shared_ptr<Painter::Picture> picture;
        };
        std::map<const canvas::Raster*, Entry> m_map;
    };

    // ---- Edit Photos ------------------------------------------------------------------------------
    struct HazeModel;   // Filters.h
    // The adjusted photo at `scale`, made by the CPU: everywhere where the GPU can't (Render.h). `kept` holds
    // it between renders of the same settings.
    struct CpuCopy
    {
        nlohmann::json key;
        std::shared_ptr<canvas::Raster> pixels;
        // The photo at this size before anything is done to it, which a moved slider leaves as it is.
        std::shared_ptr<const canvas::Raster> sized;
        std::weak_ptr<const canvas::Raster> sizedFrom;
    };
    std::shared_ptr<const canvas::Raster> AdjustOnCpu(CpuCopy& kept, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze);

    // ---- Annotate Photos --------------------------------------------------------------------------
    // The photo with its marks. `images` holds the inserted pictures by path. Text sizes are reported
    // back into `marks`.
    HRESULT DrawAnnotated(Painter& painter, double scale, const Picture& photo, Annotations& marks, const std::map<std::wstring, Picture>& images,
                          Pictures& pictures);
    // Only the marks (those `only` accepts, or all), with the picture's point `from` at the top left, over
    // whatever is there (a PDF page's added layer starts transparent).
    HRESULT DrawMarks(Painter& painter, double scale, PointD from, const Picture& photo, Annotations& marks, const std::map<std::wstring, Picture>& images,
                      Pictures& pictures, const std::function<bool(const Annotation&)>& only);

    // A text, callout or number mark's text as it is drawn: the layout, its top-left corner, the ink and,
    // for a callout, the box it is clipped to.
    struct MarkText
    {
        std::unique_ptr<LaidOutText> layout;
        PointD origin;
        uint32_t ink = 0;
        RectD clip;   // empty: not clipped
        SizeD measured;
    };
    bool MakeMarkText(const Annotation& m, const Annotations& marks, MarkText& out);   // false for other marks
    // Where its lines and caret positions are, laid out exactly as it is drawn; `origin` gets the layout's
    // top-left corner in the picture and `measured` the size Annotations::SetMeasured takes. False for
    // other marks.
    bool LayOutMarkText(const Annotation& m, const Annotations& marks, TextLayoutInfo& info, canvas::PointD& origin, canvas::SizeD* measured);

    // ---- Add a Background -------------------------------------------------------------------------
    // CPU-made layers of a background result (a blurred backdrop, the shadow), kept between renders.
    struct BackgroundCache
    {
        std::string backdropKey, shadowKey;
        std::shared_ptr<canvas::Raster> backdrop, shadow;
    };
    HRESULT DrawBackground(Painter& painter, double scale, const Picture& photo, const BackgroundParams& p, const BackgroundLayout& layout,
                           const Picture& backgroundImage, Pictures& pictures, BackgroundCache& cache);
    // The shadow's alpha: a rounded rectangle blurred by `sigma`, drawn at reduced size (`scale`
    // pixels per output pixel, set here) and stretched; covers the rectangle grown by 3 sigma.
    canvas::Raster ShadowMask(double width, double height, double radius, double sigma, double opacity, double& scale);
    // A picture made small and blurred (the backdrop): at most 512 pixels, `sigma` in output pixels
    // of an output whose longer side is `outLong`.
    canvas::Raster BlurredBackdrop(const canvas::Raster& source, double sigma, double outLong);

    // ---- Create a Collage -------------------------------------------------------------------------
    HRESULT DrawCollage(Painter& painter, double scale, const std::vector<Picture>& photos, const CollageParams& p, const CollageLayout& layout,
                        Pictures& pictures);

    // A straight-alpha raster no larger than `maxEdge` (averaged down; shared when already small).
    std::shared_ptr<const canvas::Raster> Reduced(const std::shared_ptr<const canvas::Raster>& source, unsigned maxEdge);
    // Averaged down to exactly `w` x `h` (no larger than it).
    canvas::Raster Resized(const canvas::Raster& source, unsigned w, unsigned h);
}
