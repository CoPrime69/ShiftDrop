#pragma once
#include "Painter.h"

#include <cstdint>
#include <string>
#include <vector>

// Small pictures of files, for the Float shelf: what Windows' shell gives its one. On any thread.
namespace sd::platform
{
    // `path`'s picture, at most `px` pixels on its longer side: the desktop's own thumbnail when it has
    // made one since the file last changed, else from the file itself when it is a picture the app reads.
    // Empty when there is neither.
    theme::Pixels Thumbnail(const std::wstring& path, unsigned px);

    // A picture file as a PNG, upright, for the clipboard. Empty, with `error`, when it can't be read or is
    // over 64 megapixels.
    std::vector<uint8_t> PngOfPicture(const std::wstring& path, std::wstring& error);
}
