// WebP for the Linux image pipeline (ImageCodecs.h), through libwebp, with the settings Windows uses
// (src/ImagePipeline.cpp: DecodeWebP, EncodeWebP): the default preset at the recipe's quality, and an
// opaque picture imported as BGR so the file has no alpha channel.
#include "platform/linux/ImageCodecs.h"

#include <webp/decode.h>
#include <webp/encode.h>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;
    }

    HRESULT DecodeWebP(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error)
    {
        int w = 0, h = 0;
        if (!WebPGetInfo(bytes.data(), bytes.size(), &w, &h) || w <= 0 || h <= 0 || static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxPixels ||
            !PlausibleSize(static_cast<uint64_t>(w) * static_cast<uint64_t>(h), bytes.size()))
        {
            error = L"WebP: not a WebP picture this can read";
            return kBadImage;
        }
        Image& image = out.image;
        image.width = static_cast<uint32_t>(w);
        image.height = static_cast<uint32_t>(h);
        image.bgra.resize(static_cast<size_t>(w) * h * 4);
        if (!WebPDecodeBGRAInto(bytes.data(), bytes.size(), image.bgra.data(), image.bgra.size(), w * 4))
        {
            error = L"WebP: the picture is damaged, or animated";
            return kBadImage;
        }
        return S_OK;
    }

    HRESULT EncodeWebP(const Image& image, int quality, std::vector<uint8_t>& out, std::wstring& error)
    {
        if (image.Empty() || image.width > WEBP_MAX_DIMENSION || image.height > WEBP_MAX_DIMENSION)
        {
            error = L"WebP: the picture is too big for WebP (16383 pixels a side at most)";
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        }
        WebPConfig config;
        WebPPicture picture;
        if (!WebPConfigPreset(&config, WEBP_PRESET_DEFAULT, static_cast<float>(quality)) || !WebPPictureInit(&picture))
        {
            error = L"WebP: libwebp could not start";
            return E_FAIL;
        }
        config.thread_level = 1;
        picture.width = static_cast<int>(image.width);
        picture.height = static_cast<int>(image.height);
        WebPMemoryWriter memory;
        WebPMemoryWriterInit(&memory);
        picture.writer = WebPMemoryWrite;
        picture.custom_ptr = &memory;
        int imported;
        if (image.Opaque())
        {
            std::vector<uint8_t> bgr(static_cast<size_t>(image.width) * image.height * 3);
            for (size_t i = 0, o = 0; i < image.bgra.size(); i += 4, o += 3)
            {
                bgr[o] = image.bgra[i];
                bgr[o + 1] = image.bgra[i + 1];
                bgr[o + 2] = image.bgra[i + 2];
            }
            imported = WebPPictureImportBGR(&picture, bgr.data(), static_cast<int>(image.width * 3));
        }
        else
            imported = WebPPictureImportBGRA(&picture, image.bgra.data(), static_cast<int>(image.width * 4));
        const bool ok = imported && WebPEncode(&config, &picture) && memory.size > 0;
        if (ok)
            out.assign(memory.mem, memory.mem + memory.size);
        WebPPictureFree(&picture);
        WebPMemoryWriterClear(&memory);
        if (!ok)
        {
            error = L"WebP: encoding failed";
            return E_FAIL;
        }
        return S_OK;
    }
}
