// GIF for the Linux image pipeline (ImageCodecs.h), read only (no recipe writes GIF), through giflib.
// Only the first frame is read, so a long animation is never all in memory, and at its own size with
// its transparent colour, as WIC's decoder gives a GIF's first frame.
#include "platform/linux/ImageCodecs.h"
#include "Utf.h"

#include <gif_lib.h>

#include <algorithm>
#include <cstring>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;

        struct Source
        {
            std::span<const uint8_t> data;
            size_t at = 0;
        };

        int Read(GifFileType* gif, GifByteType* buffer, int size)
        {
            auto& s = *static_cast<Source*>(gif->UserData);
            const size_t n = std::min(static_cast<size_t>(std::max(size, 0)), s.data.size() - s.at);
            std::memcpy(buffer, s.data.data() + s.at, n);
            s.at += n;
            return static_cast<int>(n);
        }

        HRESULT Bad(std::wstring& error, int code)
        {
            const char* text = GifErrorString(code);
            error = L"GIF: " + Widen(text ? text : "the file is damaged");
            return kBadImage;
        }

        struct Closer
        {
            GifFileType* gif;
            ~Closer()
            {
                if (gif)
                    DGifCloseFile(gif, nullptr);
            }
        };
    }

    HRESULT DecodeGif(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error)
    {
        Source source{ bytes };
        int code = 0;
        GifFileType* gif = DGifOpen(&source, Read, &code);
        if (!gif)
            return Bad(error, code);
        const Closer closer{ gif };
        int transparent = NO_TRANSPARENT_COLOR;
        for (;;)
        {
            GifRecordType type;
            if (DGifGetRecordType(gif, &type) == GIF_ERROR)
                return Bad(error, gif->Error);
            if (type == TERMINATE_RECORD_TYPE)
            {
                error = L"GIF: no picture in the file";
                return kBadImage;
            }
            if (type == EXTENSION_RECORD_TYPE)
            {
                int function = 0;
                GifByteType* data = nullptr;
                if (DGifGetExtension(gif, &function, &data) == GIF_ERROR)
                    return Bad(error, gif->Error);
                if (function == GRAPHICS_EXT_FUNC_CODE && data && data[0] >= 4)
                {
                    GraphicsControlBlock gcb{};
                    if (DGifExtensionToGCB(data[0], data + 1, &gcb) == GIF_OK)
                        transparent = gcb.TransparentColor;
                }
                while (data)
                    if (DGifGetExtensionNext(gif, &data) == GIF_ERROR)
                        return Bad(error, gif->Error);
                continue;
            }
            if (type != IMAGE_DESC_RECORD_TYPE)
                continue;

            if (DGifGetImageDesc(gif) == GIF_ERROR)
                return Bad(error, gif->Error);
            const GifImageDesc& desc = gif->Image;
            const ColorMapObject* colours = desc.ColorMap ? desc.ColorMap : gif->SColorMap;
            if (!colours || desc.Width <= 0 || desc.Height <= 0)
            {
                error = L"GIF: the first frame has no colours";
                return kBadImage;
            }
            const auto frameW = static_cast<uint32_t>(desc.Width), frameH = static_cast<uint32_t>(desc.Height);
            const uint64_t pixels = static_cast<uint64_t>(frameW) * frameH;
            if (pixels > kMaxPixels || !PlausibleSize(pixels, bytes.size()))
            {
                error = L"GIF: unsupported size";
                return kBadImage;
            }
            Image& image = out.image;
            image.width = frameW;
            image.height = frameH;
            image.bgra.assign(static_cast<size_t>(frameW) * frameH * 4, 0);

            // Rows come in order, or interlaced in four passes.
            std::vector<GifPixelType> line(frameW);
            const auto put = [&](uint32_t y) {
                uint8_t* o = image.Row(y);
                for (uint32_t x = 0; x < frameW; ++x, o += 4)
                {
                    const int index = line[x];
                    if (index == transparent || index >= colours->ColorCount)
                        continue;
                    const GifColorType& c = colours->Colors[index];
                    o[0] = c.Blue;
                    o[1] = c.Green;
                    o[2] = c.Red;
                    o[3] = 255;
                }
            };
            if (desc.Interlace)
            {
                constexpr uint32_t start[] = { 0, 4, 2, 1 }, step[] = { 8, 8, 4, 2 };
                for (int pass = 0; pass < 4; ++pass)
                    for (uint32_t y = start[pass]; y < frameH; y += step[pass])
                    {
                        if (DGifGetLine(gif, line.data(), static_cast<int>(frameW)) == GIF_ERROR)
                            return Bad(error, gif->Error);
                        put(y);
                    }
            }
            else
                for (uint32_t y = 0; y < frameH; ++y)
                {
                    if (DGifGetLine(gif, line.data(), static_cast<int>(frameW)) == GIF_ERROR)
                        return Bad(error, gif->Error);
                    put(y);
                }
            return S_OK;
        }
    }
}
