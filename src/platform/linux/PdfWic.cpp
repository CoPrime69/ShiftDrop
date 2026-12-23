// The Linux side of pdf/Wic.h, which Windows fills in with WIC (pdf/Wic.cpp): the PDF tools' pictures
// through the image pipeline's own codecs (platform/linux/ImageCodecs.h) and libjpeg-turbo and libpng
// directly where the PDF needs gray or RGB samples as they are.
#include "pdf/Wic.h"
#include "FileIo.h"
#include "platform/linux/ImageCodecs.h"

#include <png.h>
#include <turbojpeg.h>

#include <algorithm>
#include <cstring>

namespace sd::pdf
{
    namespace
    {
        // The samples as a BGRA picture, for the resampler.
        formats::Image ToImage(const Samples& s)
        {
            formats::Image image;
            image.width = s.width;
            image.height = s.height;
            image.bgra.resize(static_cast<size_t>(s.width) * s.height * 4);
            for (size_t i = 0, o = 0; o < image.bgra.size(); i += s.channels, o += 4)
            {
                const uint8_t* p = &s.data[i];
                image.bgra[o] = s.channels >= 3 ? p[2] : p[0];
                image.bgra[o + 1] = s.channels >= 3 ? p[1] : p[0];
                image.bgra[o + 2] = p[0];
                image.bgra[o + 3] = s.channels == 4 ? p[3] : 255;
            }
            return image;
        }

        Samples FromImage(const formats::Image& image, uint32_t channels)
        {
            Samples s{ image.width, image.height, channels, {} };
            s.data.resize(static_cast<size_t>(image.width) * image.height * channels);
            for (size_t i = 0, o = 0; i < image.bgra.size(); i += 4, o += channels)
            {
                const uint8_t* p = &image.bgra[i];
                if (channels == 1)
                    s.data[o] = p[2];
                else
                {
                    s.data[o] = p[2];
                    s.data[o + 1] = p[1];
                    s.data[o + 2] = p[0];
                    if (channels == 4)
                        s.data[o + 3] = p[3];
                }
            }
            return s;
        }

        struct Tj
        {
            tjhandle h;
            explicit Tj(int kind) : h(tj3Init(kind)) {}
            ~Tj() { tj3Destroy(h); }
            Tj(const Tj&) = delete;
            Tj& operator=(const Tj&) = delete;
        };

        bool Fits(const Samples& s, std::initializer_list<uint32_t> channels)
        {
            return std::find(channels.begin(), channels.end(), s.channels) != channels.end() && s.width && s.height &&
                   s.data.size() == static_cast<size_t>(s.width) * s.height * s.channels;
        }
    }

    bool DecodeImageFile(const std::wstring& path, Bitmap& out, std::wstring& error)
    {
        formats::Decoded decoded;
        if (FAILED(formats::DecodeFile(path, decoded, error)))
            return false;
        // Over 400 megapixels is refused, as on Windows.
        if (static_cast<uint64_t>(decoded.image.width) * decoded.image.height > 400'000'000)
        {
            error = L"the picture is too large";
            return false;
        }
        formats::MakeUpright(decoded.image, decoded.orientation);
        out.width = decoded.image.width;
        out.height = decoded.image.height;
        out.bgra = std::move(decoded.image.bgra);
        return true;
    }

    bool ReadResolution(const std::wstring& path, double& dpiX, double& dpiY)
    {
        formats::Decoded decoded;
        std::wstring error;
        if (FAILED(formats::DecodeFile(path, decoded, error)))
            return false;
        dpiX = decoded.dpiX;
        dpiY = decoded.dpiY;
        return dpiX > 1 && dpiY > 1;
    }

    int ReadOrientation(const std::wstring& path)
    {
        std::vector<uint8_t> bytes;
        uint32_t w = 0, h = 0;
        int orientation = 1;
        if (ReadFileBytes(path, bytes, nullptr, formats::kMaxImageFileBytes) && formats::ReadJpegSize(bytes, w, h, orientation))
            return orientation;
        formats::Decoded decoded;
        std::wstring error;
        return SUCCEEDED(formats::DecodeFile(path, decoded, error)) ? decoded.orientation : 1;
    }

    HRESULT EncodeImageFile(const Bitmap& image, const std::wstring& path, bool jpeg, int quality, double dpi)
    {
        if (image.Empty())
            return E_INVALIDARG;
        // Rendered pages are opaque: 24-bit output is smaller and opens everywhere.
        formats::Image opaque{ image.width, image.height, image.bgra };
        for (size_t i = 3; i < opaque.bgra.size(); i += 4)
            opaque.bgra[i] = 255;
        std::vector<uint8_t> bytes;
        std::wstring error;
        const HRESULT hr = jpeg ? formats::EncodeJpeg(opaque, quality, dpi, dpi, bytes, error) : formats::EncodePng(opaque, dpi, dpi, bytes, error);
        if (FAILED(hr))
            return hr;
        return WriteFileBytes(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), WriteMode::Any) ? S_OK : E_FAIL;
    }

    HRESULT DecodeJpeg(const std::string& bytes, Samples& out)
    {
        Tj d(TJINIT_DECOMPRESS);
        if (!d.h || bytes.empty() || tj3DecompressHeader(d.h, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()) != 0)
            return E_FAIL;
        const int space = tj3Get(d.h, TJPARAM_COLORSPACE);
        if (space == TJCS_CMYK || space == TJCS_YCCK)
            return E_FAIL;
        Samples s;
        s.width = static_cast<uint32_t>(tj3Get(d.h, TJPARAM_JPEGWIDTH));
        s.height = static_cast<uint32_t>(tj3Get(d.h, TJPARAM_JPEGHEIGHT));
        s.channels = space == TJCS_GRAY ? 1 : 3;
        s.data.resize(static_cast<size_t>(s.width) * s.height * s.channels);
        if (tj3Decompress8(d.h, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), s.data.data(), 0, s.channels == 1 ? TJPF_GRAY : TJPF_RGB) != 0 &&
            tj3GetErrorCode(d.h) != TJERR_WARNING)
            return E_FAIL;
        out = std::move(s);
        return S_OK;
    }

    HRESULT EncodeJpeg(const Samples& in, int quality, std::string& out)
    {
        if (!Fits(in, { 1, 3 }))
            return E_INVALIDARG;
        Tj c(TJINIT_COMPRESS);
        if (!c.h)
            return E_FAIL;
        tj3Set(c.h, TJPARAM_QUALITY, std::clamp(quality, 1, 100));
        tj3Set(c.h, TJPARAM_SUBSAMP, in.channels == 1 ? TJSAMP_GRAY : TJSAMP_420);
        unsigned char* jpeg = nullptr;
        size_t size = 0;
        if (tj3Compress8(c.h, in.data.data(), static_cast<int>(in.width), 0, static_cast<int>(in.height), in.channels == 1 ? TJPF_GRAY : TJPF_RGB, &jpeg,
                         &size) != 0)
        {
            tj3Free(jpeg);
            return E_FAIL;
        }
        out.assign(reinterpret_cast<const char*>(jpeg), size);
        tj3Free(jpeg);
        return S_OK;
    }

    HRESULT EncodePng(const Samples& in, std::string& out)
    {
        if (!Fits(in, { 1, 3, 4 }))
            return E_INVALIDARG;
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        image.width = in.width;
        image.height = in.height;
        image.format = in.channels == 1 ? PNG_FORMAT_GRAY : in.channels == 3 ? PNG_FORMAT_RGB : PNG_FORMAT_RGBA;
        std::string png(PNG_IMAGE_PNG_SIZE_MAX(image), '\0');
        png_alloc_size_t size = png.size();
        if (!png_image_write_to_memory(&image, png.data(), &size, 0, in.data.data(), 0, nullptr))
            return E_FAIL;
        png.resize(size);
        out = std::move(png);
        return S_OK;
    }

    HRESULT ResizeSamples(Samples& samples, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0 || !Fits(samples, { 1, 3, 4 }))
            return E_INVALIDARG;
        samples = FromImage(formats::Resize(ToImage(samples), width, height), samples.channels);
        return S_OK;
    }
}
