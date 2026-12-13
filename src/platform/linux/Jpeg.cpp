// JPEG for the Linux image pipeline (ImageCodecs.h), through libjpeg-turbo's TurboJPEG API: decoded
// to BGRA, at 1/2, 1/4 or 1/8 of the size when the recipe shrinks it that much anyway; encoded with
// 4:2:0 chroma, as WIC's JPEG encoder does by default.
#include "platform/linux/ImageCodecs.h"
#include "Utf.h"

#include <turbojpeg.h>

#include <algorithm>
#include <cmath>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;

        struct Handle
        {
            tjhandle h;
            explicit Handle(int type) : h(tj3Init(type)) {}
            ~Handle()
            {
                if (h)
                    tj3Destroy(h);
            }
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
        };

        HRESULT Fail(tjhandle h, std::wstring& error, HRESULT hr = kBadImage)
        {
            error = L"JPEG: " + Widen(h ? tj3GetErrorStr(h) : "out of memory");
            return hr;
        }

        // The EXIF orientation from the APP1 segment, 1 if there is none.
        int Orientation(std::span<const uint8_t> b)
        {
            size_t at = 2;   // after SOI
            while (at + 4 <= b.size() && b[at] == 0xFF)
            {
                const uint8_t marker = b[at + 1];
                if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01)
                {
                    at += 2;   // no length
                    continue;
                }
                if (marker == 0xDA || marker == 0xD9)   // the pixels start, or the end: no EXIF before them
                    break;
                const size_t length = static_cast<size_t>(b[at + 2]) << 8 | b[at + 3];
                if (length < 2 || at + 2 + length > b.size())
                    break;
                const auto payload = b.subspan(at + 4, length - 2);
                if (marker == 0xE1 && payload.size() > 6 && std::equal(payload.begin(), payload.begin() + 6, "Exif\0\0"))
                    return OrientationOfExif(payload.subspan(6));
                at += 2 + length;
            }
            return 1;
        }
    }

    bool ReadJpegSize(std::span<const uint8_t> bytes, uint32_t& width, uint32_t& height, int& orientation)
    {
        Handle d(TJINIT_DECOMPRESS);
        if (!d.h || tj3DecompressHeader(d.h, bytes.data(), bytes.size()) != 0)
            return false;
        const int w = tj3Get(d.h, TJPARAM_JPEGWIDTH), h = tj3Get(d.h, TJPARAM_JPEGHEIGHT);
        if (w <= 0 || h <= 0)
            return false;
        width = static_cast<uint32_t>(w);
        height = static_cast<uint32_t>(h);
        orientation = Orientation(bytes);
        return true;
    }

    HRESULT DecodeJpeg(std::span<const uint8_t> bytes, uint32_t minWidth, uint32_t minHeight, Decoded& out, std::wstring& error)
    {
        Handle d(TJINIT_DECOMPRESS);
        if (!d.h)
            return Fail(nullptr, error, E_UNEXPECTED);
        // A crafted progressive JPEG can keep libjpeg busy for minutes (thousands of scans that add
        // nothing) or ask it for gigabytes: both stop early, as libjpeg-turbo advises for files from
        // anywhere. A real photo has at most a few dozen scans.
        tj3Set(d.h, TJPARAM_SCANLIMIT, 500);
        tj3Set(d.h, TJPARAM_MAXMEMORY, 1024);   // MB
        if (tj3DecompressHeader(d.h, bytes.data(), bytes.size()) != 0)
            return Fail(d.h, error);
        const int width = tj3Get(d.h, TJPARAM_JPEGWIDTH), height = tj3Get(d.h, TJPARAM_JPEGHEIGHT);
        const uint64_t pixels = width > 0 && height > 0 ? static_cast<uint64_t>(width) * static_cast<uint64_t>(height) : 0;
        if (pixels == 0 || pixels > kMaxPixels)
        {
            error = L"JPEG: unsupported size";
            return kBadImage;
        }
        if (!PlausibleSize(pixels, bytes.size()))
        {
            error = L"JPEG: the file is too small for the size it claims";
            return kBadImage;
        }
        out.orientation = Orientation(bytes);
        out.width = static_cast<uint32_t>(width);
        out.height = static_cast<uint32_t>(height);
        const int units = tj3Get(d.h, TJPARAM_DENSITYUNITS);   // 1: per inch, 2: per centimetre
        if (units == 1 || units == 2)
        {
            const double k = units == 2 ? 2.54 : 1.0;
            out.dpiX = SaneDpi(tj3Get(d.h, TJPARAM_XDENSITY) * k);
            out.dpiY = SaneDpi(tj3Get(d.h, TJPARAM_YDENSITY) * k);
        }

        // The smallest of 1/8, 1/4, 1/2 that still covers the first shrink. A lossless JPEG can't be
        // decoded smaller (TurboJPEG ignores the factor for one), so it always comes whole.
        tjscalingfactor scale{ 1, 1 };
        if (minWidth && minHeight && tj3Get(d.h, TJPARAM_LOSSLESS) != 1)
            for (const int denom : { 8, 4, 2 })
                if (TJSCALED(width, (tjscalingfactor{ 1, denom })) >= static_cast<int>(minWidth) &&
                    TJSCALED(height, (tjscalingfactor{ 1, denom })) >= static_cast<int>(minHeight))
                {
                    scale = { 1, denom };
                    break;
                }
        if (tj3SetScalingFactor(d.h, scale) != 0)
            return Fail(d.h, error);
        const int w = TJSCALED(width, scale), h = TJSCALED(height, scale);

        Image& image = out.image;
        image.width = static_cast<uint32_t>(w);
        image.height = static_cast<uint32_t>(h);
        image.bgra.resize(static_cast<size_t>(w) * h * 4);
        // A damaged but readable file (cut short, a bad segment) gives a warning and a picture with grey
        // where data was missing; it is kept, as WIC and other viewers keep it. Errors stop.
        const auto decoded = [&](int pixelFormat) {
            return tj3Decompress8(d.h, bytes.data(), bytes.size(), image.bgra.data(), 0, pixelFormat) == 0 || tj3GetErrorCode(d.h) == TJERR_WARNING;
        };
        const int space = tj3Get(d.h, TJPARAM_COLORSPACE);
        if (space == TJCS_CMYK || space == TJCS_YCCK)
        {
            // libjpeg-turbo doesn't turn CMYK into RGB. Photoshop, which writes nearly all of them,
            // stores the inks inverted, so each channel is the ink's complement times black's. Both are
            // four bytes a pixel, so the inks are read into the picture and turned into colours there.
            if (!decoded(TJPF_CMYK))
                return Fail(d.h, error);
            for (size_t i = 0; i < image.bgra.size(); i += 4)
            {
                uint8_t* p = &image.bgra[i];
                const unsigned c = p[0], m = p[1], y = p[2], k = p[3];
                p[0] = static_cast<uint8_t>((y * k + 127) / 255);   // blue from yellow
                p[1] = static_cast<uint8_t>((m * k + 127) / 255);   // green from magenta
                p[2] = static_cast<uint8_t>((c * k + 127) / 255);   // red from cyan
                p[3] = 255;
            }
            return S_OK;
        }
        if (!decoded(TJPF_BGRA))
            return Fail(d.h, error);
        return S_OK;
    }

    HRESULT EncodeJpeg(const Image& image, int quality, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error)
    {
        if (image.Empty())
        {
            error = L"JPEG: empty picture";
            return E_UNEXPECTED;
        }
        Handle c(TJINIT_COMPRESS);
        if (!c.h)
            return Fail(nullptr, error, E_UNEXPECTED);
        uint32_t stride = 0;
        const auto bgr = FlattenToBgr(image.bgra.data(), image.width, image.height, stride);   // JPEG has no alpha
        tj3Set(c.h, TJPARAM_QUALITY, std::clamp(quality, 1, 100));
        tj3Set(c.h, TJPARAM_SUBSAMP, TJSAMP_420);
        tj3Set(c.h, TJPARAM_OPTIMIZE, 1);
        if (SaneDpi(dpiX) >= 1 && SaneDpi(dpiY) >= 1)
        {
            tj3Set(c.h, TJPARAM_DENSITYUNITS, 1);
            tj3Set(c.h, TJPARAM_XDENSITY, static_cast<int>(std::lround(SaneDpi(dpiX))));
            tj3Set(c.h, TJPARAM_YDENSITY, static_cast<int>(std::lround(SaneDpi(dpiY))));
        }
        unsigned char* jpeg = nullptr;
        size_t size = 0;
        if (tj3Compress8(c.h, bgr.data(), static_cast<int>(image.width), static_cast<int>(stride), static_cast<int>(image.height), TJPF_BGR, &jpeg,
                         &size) != 0)
        {
            tj3Free(jpeg);
            return Fail(c.h, error, E_FAIL);
        }
        out.assign(jpeg, jpeg + size);
        tj3Free(jpeg);
        return S_OK;
    }
}
