// The Linux image pipeline: ImageRecipe.h without WIC. The same steps as src/ImagePipeline.cpp, on a
// formats::Image in memory: decode (a JPEG at a smaller size when the recipe shrinks it anyway), turn
// upright from EXIF, run the steps, flatten on white for a format without alpha, encode, write the
// staging file. The codecs are in ImageCodecs.h; AVIF and SVG are the shared formats/Avif.h and
// formats/Svg.h.
#include "ImageRecipe.h"
#include "ErrorText.h"
#include "FileIo.h"
#include "Log.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "Strings.h"
#include "formats/Avif.h"
#include "platform/Errors.h"
#include "platform/linux/EncodePicture.h"
#include "platform/linux/ImageCodecs.h"

#include <format>

namespace sd
{
    namespace
    {
        bool IsHeic(const std::wstring& ext) { return HasExtToken(L".heic.heif.hif", ext); }

        // `image` in `format`, at `quality` for the lossy ones; the resolution goes with the formats
        // that store one, as WIC's encoders keep it.
        HRESULT Encode(const formats::Image& image, const ImageFormatInfo& format, int quality, double dpiX, double dpiY, std::vector<uint8_t>& out,
                       std::wstring& error)
        {
            const std::string_view id = format.id;
            if (id == "jpg")
                return formats::EncodeJpeg(image, quality, dpiX, dpiY, out, error);
            if (id == "png")
                return formats::EncodePng(image, dpiX, dpiY, out, error);
            if (id == "webp")
                return formats::EncodeWebP(image, quality, out, error);
            if (id == "avif")
            {
                formats::AvifOptions options;
                options.quality = std::clamp(quality, 1, 100);
                return formats::EncodeAvif(image, options, out, error);
            }
            if (id == "tiff")
                return formats::EncodeTiff(image, dpiX, dpiY, out, error);
            if (id == "bmp")
                return formats::EncodeBmp(image, dpiX, dpiY, out, error);
            error = std::format(L"{} can't be written on Linux", format.label);
            return E_NOTIMPL;
        }

        // Every format but HEIC: Linux has no HEVC encoder that isn't GPL.
        bool CanWrite(const ImageFormatInfo& format, std::wstring* why)
        {
            if (std::string_view(format.id) != "heic")
                return true;
            if (why)
                *why = L"HEIC can't be written on Linux";
            return false;
        }

        // image.compress, as CompressToTarget in src/ImagePipeline.cpp: with no target, one encode at
        // `quality` that must come out smaller than the source. With maxKB or percent, the highest
        // quality (40..92) that fits; if even quality 40 is too big, the picture is scaled down and
        // searched again (at most 4 times). Never a result over the target.
        HRESULT CompressToTarget(const formats::Image& decoded, const nlohmann::json& params, int quality, int64_t sourceBytes,
                                 const std::function<HRESULT(const formats::Image&, int, std::vector<uint8_t>&)>& encode, std::vector<uint8_t>& out,
                                 std::stop_token stop, std::wstring& error)
        {
            const int maxKB = params.value("maxKB", 0);
            const int percent = params.value("percent", 0);
            const int64_t target = maxKB > 0 ? static_cast<int64_t>(maxKB) * 1024 : percent > 0 ? sourceBytes * percent / 100 : 0;
            if (maxKB > 0 && sourceBytes > 0 && sourceBytes <= target)
            {
                error = maxKB % 1024 == 0 ? std::format(L"already under {} MB", maxKB / 1024) : std::format(L"already under {} KB", maxKB);
                return E_ABORT;
            }
            const auto encodeToMemory = [&](const formats::Image& image, int q, std::vector<uint8_t>& bytes) -> int64_t {
                return FAILED(encode(image, q, bytes)) ? -1 : static_cast<int64_t>(bytes.size());
            };

            if (target <= 0)
            {
                const int64_t got = encodeToMemory(decoded, quality, out);
                if (got < 0)
                {
                    error = L"encode failed";
                    return E_FAIL;
                }
                if (sourceBytes > 0 && got >= sourceBytes)
                {
                    error = L"already compressed: the result was not smaller";
                    return E_ABORT;
                }
                return S_OK;
            }

            formats::Image scaled;
            const formats::Image* current = &decoded;
            for (int shrink = 0; shrink <= 4; ++shrink)
            {
                if (stop.stop_requested())
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                std::vector<uint8_t> best;
                int64_t smallest = -1;
                const int q = BestQualityUnder(target, 40, 92, [&](int tryQ) {
                    std::vector<uint8_t> bytes;
                    const int64_t got = encodeToMemory(*current, tryQ, bytes);
                    if (got >= 0 && got <= target)
                        best = std::move(bytes);   // the search only moves up after a fit, so the last fit is the best
                    if (got >= 0 && (smallest < 0 || got < smallest))
                        smallest = got;
                    return got;
                });
                if (q >= 0 && !best.empty())
                {
                    log::Info(L"image: compress fit at quality {} and {}x{} ({} bytes, target {})", q, current->width, current->height, best.size(), target);
                    out = std::move(best);
                    return S_OK;
                }
                if (smallest < 0)
                {
                    error = L"encode failed";
                    return E_FAIL;
                }
                const double k = ShrinkFactor(target, smallest);
                const auto nw = static_cast<UINT>(current->width * k), nh = static_cast<UINT>(current->height * k);
                if (nw < 16 || nh < 16)
                    break;
                scaled = formats::Resize(decoded, nw, nh);
                current = &scaled;
            }
            error = L"could not get under the target size";
            return E_ABORT;
        }
    }

    ImageCodecs::ImageCodecs()
    {
        m_summary = L"decoders:";
        for (const auto& reader : formats::ImageReaders())
        {
            for (std::wstring_view all = reader.extensions; !all.empty();)
            {
                const auto next = all.find(L'.', 1);
                m_decodable.insert(std::wstring(all.substr(0, next)));
                all = next == std::wstring_view::npos ? std::wstring_view() : all.substr(next);
            }
            m_summary += std::format(L"\n    {} [{}]", reader.name, reader.extensions);
        }
        m_summary += L"\n  encoders:\n    JPEG, PNG, WebP, AVIF, TIFF, BMP\n    heic unavailable: not on Linux";
    }

    bool ImageCodecs::CanDecode(const std::wstring& ext) const { return m_decodable.contains(ext); }

    bool ImageCodecs::IsImage(const std::wstring& ext) const
    {
        // HEIC is an image type the recipes are for, though Linux can't open it yet.
        return CanDecode(ext) || IsHeic(ext);
    }

    std::wstring ImageCodecs::WhyNotDecodable(const std::wstring& ext) const
    {
        if (IsHeic(ext))
            return L"HEIC photos can't be opened on Linux yet";
        return std::format(L"no image decoder for '{}' on this PC", ext);
    }

    std::wstring ImageCodecs::MissingCodecLabel(const std::wstring& ext) const
    {
        return !CanDecode(ext) && IsHeic(ext) ? L"HEIC isn't supported on Linux yet" : std::wstring();
    }

    bool ImageCodecs::CanEncode(const ImageFormatInfo& format, std::wstring* why) const { return CanWrite(format, why); }

    HRESULT RunImageRecipeToFile(const Recipe& recipe, const std::wstring& source, const StagedOutput& out, std::stop_token stop,
                                 std::wstring& error, const ImageFormatInfo* format)
    {
        auto fail = [&](HRESULT hr, std::wstring_view what) {
            error = std::format(L"{}: {}", what, HResultText(hr));
            return hr;
        };
        if (!format)
            format = recipe.OutputFormatFor(LowerExtension(source));
        if (!format)
        {
            error = L"recipe has no image.encode step";
            return E_INVALIDARG;
        }
        if (out.Path().empty() || out.IsFolderOutput())
            return E_UNEXPECTED;

        // 1. Decode (the first frame or page; converting a GIF or TIFF of many keeps every one through
        // formats/Frames.cpp, before it gets here).
        formats::Decoded decoded;
        {
            // A JPEG is decoded straight at a smaller size that still covers the recipe's first shrink.
            const auto firstShrink = [&](uint32_t storedW, uint32_t storedH, int orientation, uint32_t& minW, uint32_t& minH) {
                const bool sideways = formats::StoredSideways(orientation);
                UINT tw = 0, th = 0;
                if (!FirstShrink(recipe, sideways ? storedH : storedW, sideways ? storedW : storedH, sideways, tw, th))
                    return false;
                minW = tw;
                minH = th;
                return true;
            };
            std::wstring why;
            if (const HRESULT hr = formats::DecodeFile(source, decoded, why, firstShrink); FAILED(hr))
            {
                error = why.empty() ? std::format(L"decode: {}", HResultText(hr)) : L"decode: " + why;
                return hr;
            }
        }
        if (stop.stop_requested())
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        // 2. Orientation. Every step works from the full upright size (`w` x `h`), even when a JPEG was
        // decoded smaller, so the result has exactly the size it has on Windows.
        auto& image = decoded.image;
        UINT w = decoded.width ? decoded.width : image.width, h = decoded.height ? decoded.height : image.height;
        if (formats::StoredSideways(decoded.orientation))
            std::swap(w, h);
        formats::MakeUpright(image, decoded.orientation);

        // 3. The steps, in order.
        for (const auto& step : recipe.steps)
        {
            if (step.action == "image.resize" || step.action == "image.scale")
            {
                UINT nw = 0, nh = 0;
                if (ShrunkSize(step, w, h, nw, nh))   // never upscale
                {
                    image = formats::Resize(image, nw, nh);
                    w = nw;
                    h = nh;
                }
            }
            else if (step.action == "image.rotate")
            {
                // Clockwise, as WIC turns: a quarter turn clockwise is three anti-clockwise.
                const auto deg = step.params["degrees"].get<std::string>();
                formats::RotateAntiClockwise(image, deg == "90" ? 3 : deg == "180" ? 2 : 1);
                if (deg != "180")
                    std::swap(w, h);
            }
            else if (step.action == "image.flip")
                formats::Mirror(image, step.params["axis"].get<std::string>() == "vertical" ? 0 : 1);
            // image.strip_metadata: outputs never carry the source's metadata (the pixels go into a new
            // file), so the step only documents intent, as on Windows.
        }
        if (stop.stop_requested())
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        // 4. Encode. A format without alpha is flattened on white by its encoder; a picture with no
        // transparent pixel is written without an alpha channel.
        if (std::wstring why; !CanWrite(*format, &why))
        {
            error = why;
            return E_NOTIMPL;
        }
        const auto& last = recipe.steps.back();
        const int quality = last.params.value("quality", 90);
        std::wstring encodeError;
        const auto encode = [&](const formats::Image& pixels, int q, std::vector<uint8_t>& bytes) {
            return Encode(pixels, *format, q, decoded.dpiX, decoded.dpiY, bytes, encodeError);
        };
        std::vector<uint8_t> bytes;
        if (last.action == "image.compress")
        {
            if (const HRESULT hr = CompressToTarget(image, last.params, quality, static_cast<int64_t>(FileSize(source)), encode, bytes, stop, error);
                FAILED(hr))
                return hr;
        }
        else if (const HRESULT hr = encode(image, quality, bytes); FAILED(hr))
        {
            if (encodeError.empty())
                return fail(hr, L"encode");
            error = L"encode: " + encodeError;
            return hr;
        }

        // 5. Into the staging file ReserveStaging made.
        if (std::wstring why; !WriteFileBytes(out.Path(), bytes, WriteMode::Existing, &why))
        {
            const HRESULT hr = platform::LastErrorCode();
            error = std::format(L"cannot write next to the source: {}", why);
            return FAILED(hr) ? hr : E_FAIL;
        }
        return S_OK;
    }

    HRESULT EncodePicture(const formats::Image& picture, const ImageFormatInfo& format, int quality, std::vector<uint8_t>& out, std::wstring& error)
    {
        return EncodePicture(picture, format, quality, 0, 0, out, error);
    }

    HRESULT EncodePicture(const formats::Image& picture, const ImageFormatInfo& format, int quality, double dpiX, double dpiY, std::vector<uint8_t>& out,
                          std::wstring& error)
    {
        if (std::wstring why; !CanWrite(format, &why))
        {
            error = why;
            return E_NOTIMPL;
        }
        std::wstring why;
        if (const HRESULT hr = Encode(picture, format, quality, dpiX, dpiY, out, why); FAILED(hr))
        {
            error = why.empty() ? std::format(L"encode: {}", HResultText(hr)) : L"encode: " + why;
            return hr;
        }
        return S_OK;
    }
}
