// The Linux side of canvas/Raster.h, where Windows decodes and encodes with WIC (canvas/Raster.cpp):
// the image pipeline's own codecs (platform/linux/ImageCodecs.h). An edited copy is a brand-new file of
// the pixels and their resolution, so it carries nothing about the person or the device. Linux's
// decoders don't read colour profiles yet, so none is carried either.
#include "canvas/Raster.h"
#include "ErrorText.h"
#include "FileIo.h"
#include "platform/linux/EncodePicture.h"
#include "platform/linux/ImageCodecs.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace sd::canvas
{
    namespace
    {
        // As much as Windows' CopyPixels takes (Wic.h's kMaxPixels).
        constexpr uint64_t kMaxPixels = 0xFFFFFFFFull / 4;

        HRESULT Fail(std::wstring& error, std::wstring_view what, HRESULT hr)
        {
            error = std::format(L"{}: {}", what, HResultText(hr));
            return hr;
        }
    }

    HRESULT LoadRaster(const std::wstring& path, Raster& out, std::wstring& error, UINT maxEdge, uint64_t maxPixels)
    {
        out = {};   // as on Windows: nothing of an earlier picture is left on failure
        formats::Decoded decoded;
        // A JPEG shrunk anyway is decoded at a smaller size, but never smaller than the edge asked for.
        formats::DecodeSize shrink;
        if (maxEdge > 0)
            shrink = [maxEdge](uint32_t w, uint32_t h, int, uint32_t& minW, uint32_t& minH) {
                const double s = static_cast<double>(maxEdge) / std::max(w, h);
                if (s >= 1)
                    return false;
                minW = static_cast<uint32_t>(std::ceil(w * s));
                minH = static_cast<uint32_t>(std::ceil(h * s));
                return true;
            };
        HRESULT hr = formats::DecodeFile(path, decoded, error, shrink);
        if (hr == E_NOTIMPL)
        {
            // A name that says nothing (our own staging files, "~photo.1a2b.sdpart"): what the bytes are,
            // as WIC tells it.
            std::vector<uint8_t> bytes;
            std::wstring why;
            if (ReadFileBytes(path, bytes, &why, formats::kMaxImageFileBytes))
            {
                error.clear();
                hr = formats::DecodeBytes(bytes, decoded, error);
            }
        }
        if (FAILED(hr))
        {
            error = error.empty() ? std::format(L"decode: {}", HResultText(hr)) : L"decode: " + error;
            return hr;
        }
        formats::Image image = std::move(decoded.image);
        if (image.Empty())
            return Fail(error, L"decode", E_FAIL);
        // Fitted within maxEdge, then turned upright from EXIF, as Windows does it.
        if (maxEdge > 0 && std::max(image.width, image.height) > maxEdge)
        {
            const double s = static_cast<double>(maxEdge) / std::max(image.width, image.height);
            image = formats::Resize(image, std::max(1u, static_cast<uint32_t>(std::lround(image.width * s))),
                                    std::max(1u, static_cast<uint32_t>(std::lround(image.height * s))));
        }
        formats::MakeUpright(image, decoded.orientation);
        const uint64_t count = uint64_t{ image.width } * image.height;
        if (count > maxPixels || count > kMaxPixels)
            return Fail(error, L"decode", HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));   // refused rather than allocating gigabytes
        out.width = image.width;
        out.height = image.height;
        out.px = std::move(image.bgra);
        out.dpiX = decoded.dpiX;
        out.dpiY = decoded.dpiY;
        out.icc.clear();
        return S_OK;
    }

    HRESULT EncodeRaster(const Raster& image, const ImageFormatInfo& format, int quality, std::vector<uint8_t>& bytes, std::wstring& error)
    {
        if (image.Empty() || image.px.size() < static_cast<size_t>(image.width) * image.height * 4)
            return Fail(error, L"encode", E_INVALIDARG);
        const formats::Image picture{ image.width, image.height, image.px };
        return EncodePicture(picture, format, quality, image.dpiX, image.dpiY, bytes, error);
    }

    HRESULT SaveRasterToFile(const Raster& image, const ImageFormatInfo& format, int quality, const std::wstring& path, std::wstring& error)
    {
        std::vector<uint8_t> bytes;
        if (const HRESULT hr = EncodeRaster(image, format, quality, bytes, error); FAILED(hr))
            return hr;
        // The path is our own staging file (StagedOutput), already created empty.
        if (std::wstring why; !WriteFileBytes(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), WriteMode::Any, &why))
        {
            error = L"write: " + why;
            return E_FAIL;
        }
        return S_OK;
    }
}
