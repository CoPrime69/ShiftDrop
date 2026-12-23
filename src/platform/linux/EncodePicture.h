#pragma once
#include "Action.h"
#include "formats/Pixels.h"
#include "platform/WinTypes.h"

#include <cstdint>
#include <string>
#include <vector>

// One picture in `format` at `quality`, the way the last step of a Linux image recipe writes it
// (platform/linux/ImagePipeline.cpp): flattened on white for a format without alpha, with no
// resolution, and refused for a format Linux can't write (HEIC). As Windows' EncodePicture
// (ImagePipeline.h), for each frame of a multi-frame conversion; `error` says why it failed.
namespace sd
{
    HRESULT EncodePicture(const formats::Image& picture, const ImageFormatInfo& format, int quality, std::vector<uint8_t>& out, std::wstring& error);
    // The same with its resolution, in dots per inch (0: none), as an edited picture keeps it (canvas::Raster).
    HRESULT EncodePicture(const formats::Image& picture, const ImageFormatInfo& format, int quality, double dpiX, double dpiY, std::vector<uint8_t>& out,
                          std::wstring& error);
}
