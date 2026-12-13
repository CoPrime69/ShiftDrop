// The AVIF hook (ImageHooks.h): libavif's decoder and encoder (formats/Avif.h) in WIC's image pipeline.
#include "FileIo.h"
#include "ImageHooks.h"
#include "Wic.h"
#include "formats/Avif.h"

#include <algorithm>

namespace sd::formats
{
    namespace
    {
        class Hook final : public IImageFormatHook
        {
        public:
            std::vector<std::wstring> DecodedExtensions() const override { return { L".avif" }; }

            HRESULT Decode(IWICImagingFactory* factory, const std::wstring& path, std::stop_token stop,
                           Microsoft::WRL::ComPtr<IWICBitmapSource>& out, std::wstring& error) const override
            {
                std::vector<uint8_t> bytes;
                if (!ReadFileBytes(path, bytes, nullptr, kMaxImageFileBytes))
                    return HRESULT_FROM_WIN32(GetLastError());
                if (stop.stop_requested())
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                Image image;
                if (const HRESULT hr = DecodeAvif(bytes.data(), bytes.size(), image, error); FAILED(hr))
                    return hr;
                return ToWicBitmap(factory, image, out);
            }

            bool ReadSize(const std::wstring& path, uint32_t& width, uint32_t& height) const override
            {
                std::vector<uint8_t> bytes;
                return ReadFileBytes(path, bytes, nullptr, kMaxImageFileBytes) && ReadAvifSize(bytes.data(), bytes.size(), width, height);
            }

            const char* EncodedFormat() const override { return "avif"; }

            HRESULT Encode(IWICImagingFactory* factory, IWICBitmapSource* pixels, int quality, IStream* out, std::wstring& error) const override
            {
                Image image;
                if (const HRESULT hr = wic::CopyBgra(factory, pixels, image.width, image.height, image.bgra); FAILED(hr))
                    return hr;
                AvifOptions options;
                options.quality = std::clamp(quality, 1, 100);
                std::vector<uint8_t> encoded;
                if (const HRESULT hr = EncodeAvif(image, options, encoded, error); FAILED(hr))
                    return hr;
                ULONG written = 0;
                if (const HRESULT hr = out->Write(encoded.data(), static_cast<ULONG>(encoded.size()), &written); FAILED(hr))
                    return hr;
                return written == encoded.size() ? S_OK : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
            }
        };
    }

    const IImageFormatHook& AvifHook()
    {
        static const Hook hook;
        return hook;
    }
}
