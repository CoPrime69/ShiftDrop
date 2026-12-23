#pragma once
#include "canvas/EditorView.h"

#include <functional>
#include <memory>

// Fill and sign's signature pad, on every platform: a small window over the picture editor to write a
// signature with the mouse or a pen, or to take it from a photo or scan of one (the paper made
// see-through if the person wants). Nothing leaves the PC. Its window is the platform's (SignaturePad.cpp
// on Windows).
namespace sd::canvas
{
    inline constexpr int kPadWidth = 600, kPadHeight = 420, kPadMinWidth = 460, kPadMinHeight = 340;   // DIPs

    // `done` gets the ink on a transparent background, cropped to it, and whether to remember it, when the
    // window has closed; it isn't called when the pad is cancelled.
    std::unique_ptr<HostedView> MakeSignatureView(bool fromPicture, std::function<void(std::shared_ptr<const Raster> ink, bool remember)> done, ViewHost& host);
}
