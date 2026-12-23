#pragma once
#include "mediaeditor/MediaTools.h"

#include <string>

namespace sd::mediatools
{
    // A picture for the visualizer's preview, flattened onto black, at most `maxSide` across.
    bool LoadPreviewPicture(const std::wstring& path, int maxSide, Frame& out);
}
