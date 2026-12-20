// The Win32 side of videotools/SaveFrame.h: read and written with WIC (ImagePipeline.h).
#include "videotools/SaveFrame.h"
#include "ErrorText.h"
#include "ImagePipeline.h"
#include "PathUtil.h"
#include "Wic.h"
#include "videotools/VideoTools.h"

#include <shlwapi.h>
#include <wrl/client.h>

#include <format>

namespace sd::videotools
{
    using Microsoft::WRL::ComPtr;

    FfmpegEngine::Result SaveFrame(const std::wstring& png, const std::wstring& target, const ImageFormatInfo& format)
    {
        if (std::string_view(format.id) == "png")
        {
            if (!MoveFileExW(png.c_str(), target.c_str(), 0))
                return { false, false, std::format(L"{}: {}", FileName(target), HResultMessage(HRESULT_FROM_WIN32(GetLastError()))) };
            return { true, false, {} };
        }
        std::wstring why;
        HRESULT hr = E_FAIL;
        {
            const auto factory = wic::Factory();
            ComPtr<IWICBitmapDecoder> decoder;
            ComPtr<IWICBitmapFrameDecode> frame;
            ComPtr<IStream> file;
            hr = factory ? factory->CreateDecoderFromFilename(png.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)
                         : REGDB_E_CLASSNOTREG;
            if (SUCCEEDED(hr))
                hr = decoder->GetFrame(0, &frame);
            if (SUCCEEDED(hr))   // a new file in our own new staging folder
                hr = SHCreateStreamOnFileEx(target.c_str(), STGM_WRITE | STGM_SHARE_DENY_WRITE | STGM_FAILIFTHERE, FILE_ATTRIBUTE_NORMAL, TRUE,
                                            nullptr, &file);
            if (SUCCEEDED(hr))
                hr = EncodePicture(frame.Get(), format, FrameQuality(format.id), file.Get(), why);
        }   // the PNG is closed before it is deleted
        DeleteFileW(png.c_str());
        if (FAILED(hr))
            return { false, false, std::format(L"{}: {}", FileName(target), why.empty() ? HResultMessage(hr) : why) };
        return { true, false, {} };
    }
}
