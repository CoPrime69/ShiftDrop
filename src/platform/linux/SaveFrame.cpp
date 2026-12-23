// The Linux side of videotools/SaveFrame.h: read and written as every picture is (canvas/Raster.h).
#include "videotools/SaveFrame.h"
#include "ErrorText.h"
#include "PathUtil.h"
#include "Utf.h"
#include "canvas/Raster.h"
#include "platform/Errors.h"
#include "videotools/VideoTools.h"

#include <fcntl.h>
#include <stdio.h>

#include <filesystem>
#include <format>

namespace sd::videotools
{
    FfmpegEngine::Result SaveFrame(const std::wstring& png, const std::wstring& target, const ImageFormatInfo& format)
    {
        if (std::string_view(format.id) == "png")
        {
            // In our own new staging folder, on one file system. Not every one of them can refuse to replace a
            // file (RENAME_NOREPLACE), so a name that is taken is looked for as well.
            if (PathExists(target))
                return { false, false, std::format(L"{}: there is a file of this name", FileName(target)) };
            if (renameat2(AT_FDCWD, Narrow(png).c_str(), AT_FDCWD, Narrow(target).c_str(), RENAME_NOREPLACE) != 0 &&
                !((errno == EINVAL || errno == ENOSYS) && rename(Narrow(png).c_str(), Narrow(target).c_str()) == 0))
                return { false, false, std::format(L"{}: {}", FileName(target), HResultMessage(platform::LastErrorCode())) };
            return { true, false, {} };
        }
        std::wstring why;
        canvas::Raster picture;
        HRESULT hr = canvas::LoadRaster(png, picture, why);
        if (SUCCEEDED(hr))
            hr = canvas::SaveRasterToFile(picture, format, FrameQuality(format.id), target, why);
        std::error_code ec;
        std::filesystem::remove(png, ec);
        if (FAILED(hr))
            return { false, false, std::format(L"{}: {}", FileName(target), why.empty() ? HResultMessage(hr) : why) };
        return { true, false, {} };
    }
}
