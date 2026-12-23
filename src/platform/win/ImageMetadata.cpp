// The Win32 side of platform/ImageMetadata.h: WIC's metadata query readers.
#include "platform/ImageMetadata.h"
#include "Wic.h"

#include <propvarutil.h>
#include <wincodec.h>
#include <wil/resource.h>
#include <wrl/client.h>

#include <format>

namespace sd::platform
{
    using Microsoft::WRL::ComPtr;

    namespace
    {
        std::wstring PropText(const PROPVARIANT& v)
        {
            if (v.vt == VT_BLOB)
                return std::format(L"({} bytes)", v.blob.cbSize);
            if (v.vt == VT_UNKNOWN || v.vt == VT_EMPTY)
                return {};
            wil::unique_cotaskmem_string text;
            if (SUCCEEDED(PropVariantToStringAlloc(v, &text)) && text)
            {
                std::wstring s = text.get();
                return s.size() > 200 ? s.substr(0, 200) + L"\u2026" : s;
            }
            return L"(value)";
        }

        void Walk(IWICMetadataQueryReader* reader, const std::wstring& prefix, int depth, const std::function<void(const std::wstring&, const PROPVARIANT&)>& visit)
        {
            ComPtr<IEnumString> names;
            if (depth > 8 || FAILED(reader->GetEnumerator(&names)))
                return;
            LPOLESTR raw = nullptr;
            while (names->Next(1, &raw, nullptr) == S_OK)
            {
                const std::wstring name = raw;
                CoTaskMemFree(raw);
                PROPVARIANT value;
                PropVariantInit(&value);
                if (SUCCEEDED(reader->GetMetadataByName(name.c_str(), &value)))
                {
                    const std::wstring full = prefix + name;
                    visit(full, value);
                    ComPtr<IWICMetadataQueryReader> child;
                    if (value.vt == VT_UNKNOWN && value.punkVal && SUCCEEDED(value.punkVal->QueryInterface(IID_PPV_ARGS(&child))))
                        Walk(child.Get(), full, depth + 1, visit);
                }
                PropVariantClear(&value);
            }
        }

        bool WalkFile(const std::wstring& path, const std::function<void(const std::wstring&, const PROPVARIANT&)>& visit)
        {
            const auto factory = wic::Factory();
            ComPtr<IWICBitmapDecoder> decoder;
            if (!factory ||
                FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
                return false;
            ComPtr<IWICMetadataQueryReader> reader;
            if (SUCCEEDED(decoder->GetMetadataQueryReader(&reader)))   // container-level (GIF, some TIFF)
                Walk(reader.Get(), L"", 0, visit);
            ComPtr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetMetadataQueryReader(&reader)))
                Walk(reader.Get(), L"", 0, visit);
            return true;
        }
    }

    bool VisitImageMetadata(const std::wstring& path, const MetadataVisit& visit)
    {
        return WalkFile(path, [&](const std::wstring& full, const PROPVARIANT& value) { visit(full, value.vt == VT_UNKNOWN, PropText(value)); });
    }
}
