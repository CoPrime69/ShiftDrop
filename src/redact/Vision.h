#pragma once
#include "canvas/Raster.h"
#include "redact/Pii.h"

#include <string>
#include <vector>

// What Redact Photos and Share-safe find in a picture with Windows' own engines: text through the
// OCR module (src/ocr, Windows.Media.Ocr) and faces through Windows.Media.FaceAnalysis. Both ship
// with Windows: nothing is bundled or downloaded. The face detector (WinFaces.cpp) is in the WinRT
// object library and plugs itself in when it is linked (the app, and the tests on Windows); without
// it, or without an OCR language, the calls say so.
namespace sd::vision
{
    struct FaceProvider
    {
        bool (*available)();
        // Blocking; call on a worker thread (MTA). Boxes are in the raster's pixels.
        std::vector<canvas::RectD> (*find)(const canvas::Raster& image, std::wstring* error);
    };
    void RegisterFaceProvider(const FaceProvider* provider);

    // Has this system either of them at all? One that is there but can't be used now (no OCR language)
    // is offered dimmed, with the reason; with neither there is nothing to offer.
    bool OffersFinding();
    bool CanReadText();
    bool CanFindFaces();
    // Blocking, on a worker thread. Boxes in the raster's pixels.
    std::vector<redact::OcrLine> ReadText(const canvas::Raster& image, std::wstring* error);
    std::vector<canvas::RectD> FindFaces(const canvas::Raster& image, std::wstring* error);
}
