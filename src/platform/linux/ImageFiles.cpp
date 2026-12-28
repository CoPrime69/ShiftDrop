// Picture files for the Linux image pipeline (ImageCodecs.h): which decoder reads which type, and a
// whole file decoded by its extension, as WIC picks a decoder.
#include "FileIo.h"
#include "OutputPath.h"
#include "Strings.h"
#include "formats/Avif.h"
#include "formats/Svg.h"
#include "platform/Errors.h"
#include "platform/linux/ImageCodecs.h"

#include <format>

namespace sd::formats
{
    namespace
    {
        constexpr ImageReader kReaders[] = {
            { L".jpg.jpeg.jpe.jfif", L"JPEG (libjpeg-turbo)" },
            { L".png", L"PNG (libpng)" },
            { L".webp", L"WebP (libwebp)" },
            { L".avif", L"AVIF (libavif)" },
            { L".svg.svgz", L"SVG (lunasvg)" },
            { L".tif.tiff", L"TIFF (libtiff)" },
            { L".gif", L"GIF (giflib)" },
            { L".bmp.dib", L"BMP" },
        };
    }

    std::span<const ImageReader> ImageReaders() { return kReaders; }

    HRESULT DecodeFile(const std::wstring& path, Decoded& out, std::wstring& error, const DecodeSize& shrink)
    {
        const auto ext = LowerExtension(path);
        if (HasExtToken(L".svg.svgz", ext))
        {
            std::string text;
            if (const HRESULT hr = ReadSvgText(path, text); FAILED(hr))
                return hr;
            return RenderSvg(text.data(), text.size(), out.image, error);
        }
        std::vector<uint8_t> bytes;
        if (std::wstring why; !ReadFileBytes(path, bytes, &why, kMaxImageFileBytes))
        {
            const HRESULT hr = platform::LastErrorCode();
            error = why;
            return FAILED(hr) ? hr : E_FAIL;
        }
        if (HasExtToken(L".jpg.jpeg.jpe.jfif", ext))
        {
            uint32_t w = 0, h = 0, minW = 0, minH = 0;
            int orientation = 1;
            if (shrink && ReadJpegSize(bytes, w, h, orientation) && shrink(w, h, orientation, minW, minH))
                return DecodeJpeg(bytes, minW, minH, out, error);
            return DecodeJpeg(bytes, 0, 0, out, error);
        }
        if (ext == L".png")
            return DecodePng(bytes, out, error);
        if (ext == L".webp")
            return DecodeWebP(bytes, out, error);
        if (ext == L".avif")
            return DecodeAvif(bytes.data(), bytes.size(), out.image, error);   // upright already (irot/imir)
        if (HasExtToken(L".tif.tiff", ext))
            return DecodeTiff(bytes, out, error);
        if (ext == L".gif")
            return DecodeGif(bytes, out, error);
        if (HasExtToken(L".bmp.dib", ext))
            return DecodeBmp(bytes, out, error);
        error = std::format(L"no image decoder for '{}' on this PC", ext);
        return E_NOTIMPL;
    }

    HRESULT DecodeBytes(std::span<const uint8_t> b, Decoded& out, std::wstring& error)
    {
        const auto starts = [&](size_t at, std::string_view magic) {
            return b.size() >= at + magic.size() && std::equal(magic.begin(), magic.end(), b.begin() + static_cast<ptrdiff_t>(at),
                                                               [](char m, uint8_t c) { return static_cast<uint8_t>(m) == c; });
        };
        if (starts(0, "\xFF\xD8\xFF"))
            return DecodeJpeg(b, 0, 0, out, error);
        if (starts(0, "\x89PNG\r\n\x1A\n"))
            return DecodePng(b, out, error);
        if (starts(0, "RIFF") && starts(8, "WEBP"))
            return DecodeWebP(b, out, error);
        if (starts(4, "ftypavif") || starts(4, "ftypavis"))
            return DecodeAvif(b.data(), b.size(), out.image, error);
        if (starts(0, std::string_view("II*\0", 4)) || starts(0, std::string_view("MM\0*", 4)))
            return DecodeTiff(b, out, error);
        if (starts(0, "GIF8"))
            return DecodeGif(b, out, error);
        if (starts(0, "BM"))
            return DecodeBmp(b, out, error);
        error = L"no image decoder for this picture on this PC";
        return E_NOTIMPL;
    }
}
