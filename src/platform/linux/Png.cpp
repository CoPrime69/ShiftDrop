// PNG for the Linux image pipeline (ImageCodecs.h), through libpng's simplified API (png_image), which
// handles every bit depth, palette and gamma, and reports errors without longjmp. The resolution (pHYs)
// is read and written here, as WIC keeps it.
#include "platform/linux/ImageCodecs.h"
#include "Utf.h"

#include <png.h>
#include <zlib.h>

#include <cmath>
#include <cstring>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;

        uint32_t Be32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3]; }

        void PutBe32(std::vector<uint8_t>& out, uint32_t v)
        {
            for (int shift = 24; shift >= 0; shift -= 8)
                out.push_back(static_cast<uint8_t>(v >> shift));
        }

        // The pHYs chunk's resolution, when it is per metre.
        void ReadResolution(std::span<const uint8_t> b, Decoded& out)
        {
            for (size_t at = 8; at + 12 <= b.size();)
            {
                const uint32_t length = Be32(&b[at]);
                if (length > b.size() - at - 12)
                    return;
                const uint8_t* type = &b[at + 4];
                if (std::memcmp(type, "IDAT", 4) == 0 || std::memcmp(type, "IEND", 4) == 0)
                    return;   // pHYs comes before the pixels
                if (std::memcmp(type, "pHYs", 4) == 0 && length == 9 && b[at + 16] == 1)
                {
                    out.dpiX = SaneDpi(std::round(Be32(&b[at + 8]) * 0.0254));
                    out.dpiY = SaneDpi(std::round(Be32(&b[at + 12]) * 0.0254));
                    return;
                }
                at += 12 + length;
            }
        }

        // Can the file's compressed pixels (its IDAT chunks) be the picture its header describes?
        // Deflate makes at most 1032 bytes of 1, so a 69-byte file can't hold the 16384 x 16384
        // picture it may claim, and is refused before a gigabyte is set aside for it.
        bool PixelDataFits(std::span<const uint8_t> b, const png_image& image)
        {
            if (b.size() < 33)
                return false;
            const unsigned depth = b[24], type = b[25];
            const unsigned channels = type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 1;
            const uint64_t row = 1 + (static_cast<uint64_t>(image.width) * channels * depth + 7) / 8;
            const uint64_t raw = row * image.height;
            uint64_t compressed = 0;
            for (size_t at = 8; at + 12 <= b.size();)
            {
                const uint32_t length = Be32(&b[at]);
                if (length > b.size() - at - 12)
                    break;
                if (std::memcmp(&b[at + 4], "IDAT", 4) == 0)
                    compressed += length;
                at += 12 + length;
            }
            return compressed * 1032 >= raw;
        }
    }

    HRESULT DecodePng(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error)
    {
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        if (!png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()))
        {
            error = L"PNG: " + Widen(image.message);
            png_image_free(&image);
            return kBadImage;
        }
        if (static_cast<uint64_t>(image.width) * image.height > kMaxPixels || !PixelDataFits(bytes, image))
        {
            png_image_free(&image);
            error = PixelDataFits(bytes, image) ? L"PNG: unsupported size" : L"PNG: the file is too small for the size it claims";
            return kBadImage;
        }
        image.format = PNG_FORMAT_BGRA;   // 8 bits a channel, straight alpha, sRGB
        // A 16-bit file without a gamma chunk holds sRGB values, as WIC reads it, not linear ones.
        image.flags |= PNG_IMAGE_FLAG_16BIT_sRGB;
        Image& pixels = out.image;
        pixels.width = image.width;
        pixels.height = image.height;
        pixels.bgra.resize(PNG_IMAGE_SIZE(image));
        if (!png_image_finish_read(&image, nullptr, pixels.bgra.data(), 0, nullptr))
        {
            error = L"PNG: " + Widen(image.message);
            png_image_free(&image);
            return kBadImage;
        }
        ReadResolution(bytes, out);
        return S_OK;
    }

    HRESULT EncodePng(const Image& source, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error)
    {
        if (source.Empty())
        {
            error = L"PNG: empty picture";
            return E_UNEXPECTED;
        }
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        image.width = source.width;
        image.height = source.height;
        // No alpha channel in the file when no pixel is transparent: the same pixels, a smaller file.
        const bool opaque = source.Opaque();
        std::vector<uint8_t> bgr;
        if (opaque)
        {
            bgr.resize(static_cast<size_t>(source.width) * source.height * 3);
            for (size_t i = 0, o = 0; i < source.bgra.size(); i += 4, o += 3)
                std::memcpy(&bgr[o], &source.bgra[i], 3);
        }
        image.format = opaque ? PNG_FORMAT_BGR : PNG_FORMAT_BGRA;
        const void* pixels = opaque ? static_cast<const void*>(bgr.data()) : source.bgra.data();
        // Written once, into room for the largest PNG this picture can make (compressing twice, to
        // learn the size first, would double the time of every try of compress-to-target).
        std::vector<uint8_t> png(PNG_IMAGE_PNG_SIZE_MAX(image));
        png_alloc_size_t size = png.size();
        if (!png_image_write_to_memory(&image, png.data(), &size, 0, pixels, 0, nullptr))
        {
            error = L"PNG: " + Widen(image.message);
            return E_FAIL;
        }
        png.resize(size);

        // The resolution, as a pHYs chunk right after IHDR (8 bytes of signature, 25 of IHDR).
        out.clear();
        if (SaneDpi(dpiX) > 0 && SaneDpi(dpiY) > 0 && png.size() > 33)
        {
            out.assign(png.begin(), png.begin() + 33);
            std::vector<uint8_t> chunk = { 'p', 'H', 'Y', 's' };
            PutBe32(chunk, static_cast<uint32_t>(std::lround(dpiX / 0.0254)));
            PutBe32(chunk, static_cast<uint32_t>(std::lround(dpiY / 0.0254)));
            chunk.push_back(1);   // per metre
            PutBe32(out, 9);
            out.insert(out.end(), chunk.begin(), chunk.end());
            PutBe32(out, static_cast<uint32_t>(crc32(0, chunk.data(), static_cast<uInt>(chunk.size()))));
            out.insert(out.end(), png.begin() + 33, png.end());
        }
        else
            out = std::move(png);
        return S_OK;
    }
}
