#include "formats/Svg.h"
#include "FileIo.h"
#include "platform/Errors.h"
#include "platform/SvgFonts.h"

#include <lunasvg/lunasvg.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace sd::formats
{
    namespace
    {
        void AddSystemFonts()
        {
            static std::once_flag once;
            std::call_once(once, platform::AddSvgFonts);
        }

        bool HasText(const char* data, size_t size) { return std::string_view(data, size).find("<text") != std::string_view::npos; }

        // .svgz is a gzipped SVG.
        bool Gunzip(const std::vector<uint8_t>& in, std::string& out)
        {
            z_stream z{};
            if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
                return false;
            z.next_in = const_cast<Bytef*>(in.data());
            z.avail_in = static_cast<uInt>(in.size());
            int r = Z_OK;
            char chunk[64 * 1024];
            while (r == Z_OK)
            {
                z.next_out = reinterpret_cast<Bytef*>(chunk);
                z.avail_out = sizeof(chunk);
                r = inflate(&z, Z_NO_FLUSH);
                out.append(chunk, sizeof(chunk) - z.avail_out);
                if (out.size() > (256u << 20))   // a 256 MB SVG is a zip bomb, not a drawing
                    r = Z_MEM_ERROR;
            }
            inflateEnd(&z);
            return r == Z_STREAM_END;
        }

        struct Planned
        {
            std::unique_ptr<lunasvg::Document> doc;
            SvgSize size;
            lunasvg::Matrix matrix;   // document units to output pixels
        };

        bool Plan(const char* data, size_t size, Planned& plan)
        {
            plan.doc = lunasvg::Document::loadFromData(data, size);
            if (!plan.doc)
                return false;
            const auto root = plan.doc->documentElement();
            const bool own = (root.hasAttribute("width") && IsAbsoluteLength(root.getAttribute("width"))) ||
                             (root.hasAttribute("height") && IsAbsoluteLength(root.getAttribute("height")));
            const float iw = plan.doc->width(), ih = plan.doc->height();
            const auto box = plan.doc->boundingBox();
            plan.size = SvgRasterSize(own, iw, ih, box.w, box.h);
            if (plan.size.width == 0)
                return false;
            if (iw > 0 && ih > 0)
                plan.matrix = lunasvg::Matrix(plan.size.width / iw, 0, 0, plan.size.height / ih, 0, 0);
            else if (box.w > 0 && box.h > 0)   // no size and no viewBox: fit the drawing itself
            {
                const float k = std::min(plan.size.width / box.w, plan.size.height / box.h);
                plan.matrix = lunasvg::Matrix(k, 0, 0, k, -box.x * k, -box.y * k);
            }
            return true;
        }
    }

    HRESULT ReadSvgText(const std::wstring& path, std::string& text)
    {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(path, bytes, nullptr, kMaxImageFileBytes))
            return platform::LastErrorCode();
        if (bytes.size() >= 2 && bytes[0] == 0x1f && bytes[1] == 0x8b)
            return Gunzip(bytes, text) ? S_OK : WINCODEC_ERR_BADIMAGE;
        text.assign(bytes.begin(), bytes.end());
        return S_OK;
    }

    bool IsAbsoluteLength(std::string_view value)
    {
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
            value.remove_suffix(1);
        if (value.empty() || value.back() == '%' || value == "auto")
            return false;
        // A number first ("48", "10.5cm", ".5in"); a unit, if any, is lunasvg's to resolve.
        return (value.front() >= '0' && value.front() <= '9') || (value.front() == '.' && value.size() > 1);
    }

    SvgSize SvgRasterSize(bool ownSize, float iw, float ih, float bw, float bh)
    {
        const auto fit = [](double w, double h, double longSide) {
            const double k = longSide / std::max(w, h);
            return SvgSize{ static_cast<uint32_t>(std::max(1.0, std::round(w * k))), static_cast<uint32_t>(std::max(1.0, std::round(h * k))) };
        };
        if (ownSize && iw > 0 && ih > 0)
        {
            if (std::max(iw, ih) > static_cast<float>(kSvgMaxSide))
                return fit(iw, ih, kSvgMaxSide);
            return SvgSize{ static_cast<uint32_t>(std::max(1.0f, std::ceil(iw - 0.01f))), static_cast<uint32_t>(std::max(1.0f, std::ceil(ih - 0.01f))) };
        }
        if (iw > 0 && ih > 0)
            return fit(iw, ih, kSvgDefaultLongSide);
        if (bw > 0 && bh > 0)
            return fit(bw, bh, kSvgDefaultLongSide);
        return SvgSize{ kSvgDefaultLongSide, kSvgDefaultLongSide };
    }

    HRESULT RenderSvg(const char* data, size_t size, Image& out, std::wstring& error)
    {
        if (HasText(data, size))
            AddSystemFonts();
        Planned plan;
        if (!Plan(data, size, plan))
        {
            error = L"not a readable SVG";
            return WINCODEC_ERR_BADIMAGE;
        }
        lunasvg::Bitmap bitmap(static_cast<int>(plan.size.width), static_cast<int>(plan.size.height));
        if (bitmap.isNull())
            return E_OUTOFMEMORY;
        bitmap.clear(0x00000000);   // transparent where nothing is drawn
        plan.doc->render(bitmap, plan.matrix);
        // lunasvg draws premultiplied ARGB32, which in memory is premultiplied BGRA.
        out.width = plan.size.width;
        out.height = plan.size.height;
        out.bgra.resize(static_cast<size_t>(out.width) * out.height * 4);
        const auto* src = bitmap.data();
        const size_t row = static_cast<size_t>(out.width) * 4;
        for (uint32_t y = 0; y < out.height; ++y)
            std::memcpy(out.Row(y), src + static_cast<size_t>(y) * bitmap.stride(), row);
        Unpremultiply(out.bgra);
        return S_OK;
    }

    bool ReadSvgSize(const char* data, size_t size, uint32_t& width, uint32_t& height)
    {
        Planned plan;
        if (!Plan(data, size, plan))
            return false;
        width = plan.size.width;
        height = plan.size.height;
        return true;
    }
}
