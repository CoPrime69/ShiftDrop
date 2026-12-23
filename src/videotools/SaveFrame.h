#pragma once
#include "Action.h"
#include "Ffmpeg.h"

#include <string>

namespace sd::videotools
{
    // A frame ffmpeg wrote as `png`, under its final name `target` in `format`: moved as it is,
    // or encoded by the app's image encoders and the PNG deleted. Never replaces a file.
    FfmpegEngine::Result SaveFrame(const std::wstring& png, const std::wstring& target, const ImageFormatInfo& format);
}
