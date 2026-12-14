// The SVG hook (ImageHooks.h): lunasvg's drawing (formats/Svg.h) in WIC's image pipeline.
#include "ImageHooks.h"
#include "Wic.h"
#include "formats/Svg.h"

namespace sd::formats
{
    namespace
    {
        class Hook final : public IImageFormatHook
        {
        public:
            std::vector<std::wstring> DecodedExtensions() const override { return { L".svg", L".svgz" }; }

            HRESULT Decode(IWICImagingFactory* factory, const std::wstring& path, std::stop_token stop,
                           Microsoft::WRL::ComPtr<IWICBitmapSource>& out, std::wstring& error) const override
            {
                std::string text;
                if (const HRESULT hr = ReadSvgText(path, text); FAILED(hr))
                    return hr;
                if (stop.stop_requested())
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                Image image;
                if (const HRESULT hr = RenderSvg(text.data(), text.size(), image, error); FAILED(hr))
                    return hr;
                return ToWicBitmap(factory, image, out);
            }

            bool ReadSize(const std::wstring& path, uint32_t& width, uint32_t& height) const override
            {
                std::string text;
                return SUCCEEDED(ReadSvgText(path, text)) && ReadSvgSize(text.data(), text.size(), width, height);
            }
        };
    }

    const IImageFormatHook& SvgHook()
    {
        static const Hook hook;
        return hook;
    }
}
