#include "platform/linux/Thumbnail.h"
#include "Log.h"
#include "OutputPath.h"
#include "Strings.h"
#include "Utf.h"
#include "platform/linux/ImageCodecs.h"

#include <gio/gio.h>

#include <algorithm>
#include <cmath>

namespace sd::platform
{
    namespace
    {
        constexpr uint64_t kMaxClipboardPixels = 64ull * 1024 * 1024;

        // The thumbnail file managers keep (the desktops' shared cache), when it is up to date.
        std::wstring CachedThumbnail(const std::wstring& path)
        {
            std::wstring out;
            GFile* file = g_file_new_for_path(Narrow(path).c_str());
            if (GFileInfo* info = g_file_query_info(file, G_FILE_ATTRIBUTE_THUMBNAIL_PATH "," G_FILE_ATTRIBUTE_THUMBNAIL_IS_VALID, G_FILE_QUERY_INFO_NONE, nullptr, nullptr))
            {
                const char* thumbnail = g_file_info_get_attribute_byte_string(info, G_FILE_ATTRIBUTE_THUMBNAIL_PATH);
                if (thumbnail && g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_THUMBNAIL_IS_VALID))
                    out = Widen(thumbnail);
                g_object_unref(info);
            }
            g_object_unref(file);
            return out;
        }

        bool IsPicture(const std::wstring& path)
        {
            const auto ext = LowerExtension(path);
            for (const auto& reader : formats::ImageReaders())
                if (HasExtToken(reader.extensions, ext))
                    return true;
            return false;
        }

        // Upright; a JPEG no bigger than it has to be for `px` on its longer side (0: whole).
        bool Read(const std::wstring& path, unsigned px, formats::Image& out, std::wstring& error)
        {
            formats::Decoded decoded;
            const auto shrink = [px](uint32_t width, uint32_t height, int, uint32_t& minWidth, uint32_t& minHeight) {
                if (!px || !width || !height)
                    return false;
                const double k = std::min(1.0, static_cast<double>(px) / std::max(width, height));
                minWidth = static_cast<uint32_t>(std::ceil(width * k));
                minHeight = static_cast<uint32_t>(std::ceil(height * k));
                return true;
            };
            if (FAILED(formats::DecodeFile(path, decoded, error, shrink)) || !decoded.image.width || !decoded.image.height)
                return false;
            formats::MakeUpright(decoded.image, decoded.orientation);
            out = std::move(decoded.image);
            return true;
        }
    }

    theme::Pixels Thumbnail(const std::wstring& path, unsigned px)
    {
        theme::Pixels out;
        formats::Image image;
        std::wstring error;
        const auto cached = CachedThumbnail(path);
        if (!px || !((!cached.empty() && Read(cached, 0, image, error)) || (IsPicture(path) && Read(path, px, image, error))))
            return out;
        if (const uint32_t longer = std::max(image.width, image.height); longer > px)
        {
            const double k = static_cast<double>(px) / longer;
            image = formats::Resize(image, std::max(1u, static_cast<uint32_t>(std::lround(image.width * k))), std::max(1u, static_cast<uint32_t>(std::lround(image.height * k))));
        }
        out.w = image.width;
        out.h = image.height;
        out.px.resize(static_cast<size_t>(image.width) * image.height);
        for (size_t i = 0; i < out.px.size(); ++i)
        {
            const uint8_t* p = image.bgra.data() + i * 4;
            const uint32_t a = p[3];
            const auto over = [a](uint32_t c) { return (c * a + 127) / 255; };
            out.px[i] = a << 24 | over(p[2]) << 16 | over(p[1]) << 8 | over(p[0]);
        }
        return out;
    }

    std::vector<uint8_t> PngOfPicture(const std::wstring& path, std::wstring& error)
    {
        std::vector<uint8_t> png;
        formats::Image image;
        if (!Read(path, 0, image, error))
            return png;
        if (static_cast<uint64_t>(image.width) * image.height > kMaxClipboardPixels)
            error = L"the picture is too large for the clipboard";
        else if (FAILED(formats::EncodePng(image, 0, 0, png, error)))
            png.clear();
        return png;
    }
}
