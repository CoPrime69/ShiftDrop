// The Win32 side of mediaeditor/PreviewPicture.h: what Windows' imaging component decodes.
#include "mediaeditor/PreviewPicture.h"
#include "Wic.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace sd::mediatools
{
    bool LoadPreviewPicture(const std::wstring& path, int maxSide, Frame& out)
    {
        const auto wic = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (!wic ||
            FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)))
            return false;
        UINT w = 0, h = 0;
        frame->GetSize(&w, &h);
        if (w == 0 || h == 0)
            return false;
        const double scale = std::min(1.0, static_cast<double>(maxSide) / std::max(w, h));
        const UINT sw = std::max(1u, static_cast<UINT>(w * scale)), sh = std::max(1u, static_cast<UINT>(h * scale));
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant)) ||
            FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return false;
        out.w = static_cast<int>(sw);
        out.h = static_cast<int>(sh);
        out.bgra.resize(static_cast<size_t>(sw) * sh);
        if (FAILED(converter->CopyPixels(nullptr, sw * 4, static_cast<UINT>(out.bgra.size() * 4), reinterpret_cast<BYTE*>(out.bgra.data()))))
            return false;
        for (auto& p : out.bgra)
            p |= 0xFF000000u;   // premultiplied over black = the colour channels as they are
        return true;
    }
}
