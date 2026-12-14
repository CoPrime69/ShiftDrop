// BMP for the Linux image pipeline (ImageCodecs.h), read and written here: the format is a header and
// rows of pixels, so no library is needed. Reads what WIC reads: 1, 4 and 8 bits with a palette (and
// their RLE compression), 16, 24 and 32 bits, with bit-field masks; writes 24-bit BGR, as WIC does
// for a picture without alpha.
#include "platform/linux/ImageCodecs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;   // 268 MP: more is a broken or hostile header

        uint16_t U16(std::span<const uint8_t> b, size_t at) { return static_cast<uint16_t>(b[at] | b[at + 1] << 8); }
        uint32_t U32(std::span<const uint8_t> b, size_t at)
        {
            return static_cast<uint32_t>(b[at]) | static_cast<uint32_t>(b[at + 1]) << 8 | static_cast<uint32_t>(b[at + 2]) << 16 |
                   static_cast<uint32_t>(b[at + 3]) << 24;
        }

        // A channel from a bit-field mask, scaled to 8 bits.
        struct Field
        {
            uint32_t mask = 0;
            int shift = 0, bits = 0;

            explicit Field(uint32_t m = 0) : mask(m)
            {
                if (m)
                {
                    shift = std::countr_zero(m);
                    bits = std::popcount(m >> shift);
                }
            }
            uint8_t Of(uint32_t pixel) const
            {
                if (!mask)
                    return 0;
                const uint32_t v = (pixel & mask) >> shift;
                const uint32_t max = bits >= 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
                return static_cast<uint8_t>((static_cast<uint64_t>(v) * 255 + max / 2) / max);
            }
        };

        HRESULT Bad(std::wstring& error, const wchar_t* why)
        {
            error = std::wstring(L"BMP: ") + why;
            return kBadImage;
        }

        // RLE8/RLE4 into one palette index per pixel, bottom-up like the uncompressed rows; pixels the
        // data skips stay index 0.
        bool Unpack(std::span<const uint8_t> data, bool four, uint32_t width, uint32_t height, std::vector<uint8_t>& indices)
        {
            indices.assign(static_cast<size_t>(width) * height, 0);
            uint32_t x = 0, y = 0;
            size_t at = 0;
            const auto put = [&](uint8_t v) {
                if (x < width && y < height)
                    indices[static_cast<size_t>(y) * width + x] = v;
                ++x;
            };
            while (at + 1 < data.size())
            {
                const uint8_t count = data[at], value = data[at + 1];
                at += 2;
                if (count > 0)
                {
                    for (uint32_t i = 0; i < count; ++i)
                        put(four ? static_cast<uint8_t>(i % 2 == 0 ? value >> 4 : value & 15) : value);
                    continue;
                }
                if (value == 0)   // end of line
                {
                    x = 0;
                    ++y;
                }
                else if (value == 1)   // end of picture
                    return true;
                else if (value == 2)   // move
                {
                    if (at + 1 >= data.size())
                        return false;
                    x += data[at];
                    y += data[at + 1];
                    at += 2;
                }
                else   // `value` pixels as they are, padded to 16 bits
                {
                    const size_t bytes = four ? (value + 1u) / 2 : value;
                    if (at + bytes > data.size())
                        return false;
                    for (uint32_t i = 0; i < value; ++i)
                        put(four ? static_cast<uint8_t>(i % 2 == 0 ? data[at + i / 2] >> 4 : data[at + i / 2] & 15) : data[at + i]);
                    at += (bytes + 1) & ~size_t{ 1 };
                }
                if (y >= height)
                    return true;
            }
            return true;
        }
    }

    HRESULT DecodeBmp(std::span<const uint8_t> b, Decoded& out, std::wstring& error)
    {
        if (b.size() < 26 || b[0] != 'B' || b[1] != 'M')
            return Bad(error, L"not a BMP file");
        const uint32_t pixelsAt = U32(b, 10);
        const uint32_t headerSize = U32(b, 14);
        if (headerSize < 12 || 14ull + headerSize > b.size())
            return Bad(error, L"broken header");
        int64_t width, height;
        uint16_t bpp;
        uint32_t compression = 0, colours = 0;
        if (headerSize == 12)   // OS/2 BITMAPCOREHEADER
        {
            width = U16(b, 18);
            height = static_cast<int16_t>(U16(b, 20));
            bpp = U16(b, 24);
        }
        else
        {
            if (headerSize < 40)
                return Bad(error, L"broken header");
            width = static_cast<int32_t>(U32(b, 18));
            height = static_cast<int32_t>(U32(b, 22));
            bpp = U16(b, 28);
            compression = U32(b, 30);
            colours = U32(b, 46);
            const auto ppm = [](uint32_t v) { return v ? v * 0.0254 : 0.0; };
            out.dpiX = SaneDpi(std::round(ppm(U32(b, 38))));
            out.dpiY = SaneDpi(std::round(ppm(U32(b, 42))));
        }
        const bool topDown = height < 0;
        height = std::abs(height);
        if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > kMaxPixels)
            return Bad(error, L"unsupported size");
        const auto w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);

        // Bit-field masks: in the header from version 2 on, else after a 40-byte one.
        Field red, green, blue, alpha;
        const bool fields = compression == 3 || compression == 6;   // BI_BITFIELDS, BI_ALPHABITFIELDS
        if (fields)
        {
            const size_t at = 14 + 40;
            const size_t need = compression == 6 || headerSize >= 56 ? 16 : 12;
            if (at + need > b.size())
                return Bad(error, L"broken header");
            red = Field(U32(b, at));
            green = Field(U32(b, at + 4));
            blue = Field(U32(b, at + 8));
            if (need == 16)
                alpha = Field(U32(b, at + 12));
        }
        else if (bpp == 16)
        {
            red = Field(0x7C00);
            green = Field(0x03E0);
            blue = Field(0x001F);
        }
        else if (bpp == 32)
        {
            red = Field(0x00FF0000);
            green = Field(0x0000FF00);
            blue = Field(0x000000FF);   // the fourth byte is not alpha in a plain 32-bit BMP
        }

        // The palette, for 8 bits and fewer.
        std::vector<uint32_t> palette;
        if (bpp <= 8)
        {
            const size_t entry = headerSize == 12 ? 3 : 4;
            const size_t at = 14 + headerSize + (fields && headerSize == 40 ? 12 : 0);
            const size_t count = colours ? std::min<size_t>(colours, 256) : size_t{ 1 } << bpp;
            for (size_t i = 0; i < count && at + i * entry + 3 <= b.size(); ++i)
            {
                const uint8_t* c = b.data() + at + i * entry;   // blue, green, red
                palette.push_back(static_cast<uint32_t>(c[0]) | static_cast<uint32_t>(c[1]) << 8 | static_cast<uint32_t>(c[2]) << 16);
            }
            if (palette.empty())
                return Bad(error, L"no palette");
        }

        const bool rle = compression == 1 || compression == 2;   // BI_RLE8, BI_RLE4
        if (!(compression == 0 || fields || (rle && (bpp == 8 || bpp == 4) && !topDown)))
            return Bad(error, L"unsupported compression");
        if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
            return Bad(error, L"unsupported bit depth");
        if (pixelsAt >= b.size())
            return Bad(error, L"no pixels");
        const auto data = b.subspan(pixelsAt);
        // The pixels must be there before memory is set aside for them: a header can claim any size.
        // A run-length row of 255 pixels takes 2 bytes, so RLE data can't fill more than that.
        const size_t stride = ((static_cast<size_t>(w) * bpp + 31) / 32) * 4;
        if (rle ? static_cast<uint64_t>(w) * h > data.size() * 128ull : stride * h > data.size())
            return Bad(error, L"the file is cut short");

        Image& image = out.image;
        image.width = w;
        image.height = h;
        image.bgra.assign(static_cast<size_t>(w) * h * 4, 0);
        const auto paletteColour = [&](uint32_t index, uint8_t* o) {
            const uint32_t c = index < palette.size() ? palette[index] : 0;
            o[0] = static_cast<uint8_t>(c);
            o[1] = static_cast<uint8_t>(c >> 8);
            o[2] = static_cast<uint8_t>(c >> 16);
            o[3] = 255;
        };

        if (rle)
        {
            std::vector<uint8_t> indices;
            if (!Unpack(data, bpp == 4, w, h, indices))
                return Bad(error, L"broken RLE data");
            for (uint32_t y = 0; y < h; ++y)
            {
                uint8_t* o = image.Row(h - 1 - y);
                for (uint32_t x = 0; x < w; ++x, o += 4)
                    paletteColour(indices[static_cast<size_t>(y) * w + x], o);
            }
            return S_OK;
        }

        bool anyAlpha = false;
        for (uint32_t y = 0; y < h; ++y)
        {
            const uint8_t* row = data.data() + static_cast<size_t>(y) * stride;
            uint8_t* o = image.Row(topDown ? y : h - 1 - y);
            for (uint32_t x = 0; x < w; ++x, o += 4)
            {
                if (bpp <= 8)
                {
                    const size_t bit = static_cast<size_t>(x) * bpp;
                    const uint32_t index = (row[bit / 8] >> (8 - bpp - bit % 8)) & ((1u << bpp) - 1);
                    paletteColour(index, o);
                }
                else if (bpp == 24)
                {
                    o[0] = row[x * 3];
                    o[1] = row[x * 3 + 1];
                    o[2] = row[x * 3 + 2];
                    o[3] = 255;
                }
                else
                {
                    const uint32_t p = bpp == 16 ? U16(std::span<const uint8_t>(row, stride), x * 2) : U32(std::span<const uint8_t>(row, stride), x * 4);
                    o[0] = blue.Of(p);
                    o[1] = green.Of(p);
                    o[2] = red.Of(p);
                    o[3] = alpha.mask ? alpha.Of(p) : 255;
                    anyAlpha = anyAlpha || (alpha.mask && o[3] != 0);
                }
            }
        }
        // An alpha mask with nothing but zero in it is a writer's mistake, not an invisible picture.
        if (alpha.mask && !anyAlpha)
            for (size_t i = 3; i < image.bgra.size(); i += 4)
                image.bgra[i] = 255;
        return S_OK;
    }

    HRESULT EncodeBmp(const Image& image, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error)
    {
        if (image.Empty())
        {
            error = L"BMP: empty picture";
            return E_UNEXPECTED;
        }
        uint32_t stride = 0;
        const auto bgr = FlattenToBgr(image.bgra.data(), image.width, image.height, stride);
        const uint64_t pixelBytes = static_cast<uint64_t>(stride) * image.height;
        if (pixelBytes > 0xFFFFFFFFull - 54)
        {
            error = L"BMP: the picture is too big for a BMP file";
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        }
        out.assign(54 + pixelBytes, 0);
        const auto put16 = [&](size_t at, uint32_t v) {
            out[at] = static_cast<uint8_t>(v);
            out[at + 1] = static_cast<uint8_t>(v >> 8);
        };
        const auto put32 = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; ++i)
                out[at + i] = static_cast<uint8_t>(v >> (8 * i));
        };
        const auto ppm = [](double dpi) { return SaneDpi(dpi) > 0 ? static_cast<uint32_t>(std::lround(dpi / 0.0254)) : 0u; };
        out[0] = 'B';
        out[1] = 'M';
        put32(2, static_cast<uint32_t>(out.size()));
        put32(10, 54);
        put32(14, 40);
        put32(18, image.width);
        put32(22, image.height);   // bottom-up
        put16(26, 1);
        put16(28, 24);
        put32(34, static_cast<uint32_t>(pixelBytes));
        put32(38, ppm(dpiX));
        put32(42, ppm(dpiY));
        for (uint32_t y = 0; y < image.height; ++y)
            std::memcpy(out.data() + 54 + static_cast<size_t>(y) * stride, bgr.data() + static_cast<size_t>(image.height - 1 - y) * stride, stride);
        return S_OK;
    }
}
