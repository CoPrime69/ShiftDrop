#pragma once
#include "Painter.h"
#include "canvas/Raster.h"
#include "photo/Adjust.h"
#include "photo/Drawing.h"
#include "photo/Filters.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

// What the photo tools ask of the platform's graphics: a picture drawn off screen, and Edit Photos on the
// GPU where there is a way to (platform/win/PhotoRender.cpp: Direct2D).
namespace sd::photo
{
    // Draws `w` x `h` pixels and gives them back, straight alpha. `device` gets what drew them, for logs.
    HRESULT DrawToRaster(unsigned w, unsigned h, const std::function<HRESULT(Painter&)>& draw, canvas::Raster& out, std::wstring& error,
                         std::wstring* device);

    // The most pixels DrawToRaster can draw along an edge.
    unsigned LargestEdge();

    // The adjusted picture on the GPU, or nothing where there is none: then the CPU does it. `note` says why
    // the CPU did it after all.
    std::optional<HRESULT> AdjustOnGpu(const canvas::Raster& in, const Adjustments& a, const HazeModel* haze, canvas::Raster& out, std::wstring& error,
                                       std::wstring& device, std::wstring& note);

    // Edit Photos' live picture, with what is kept between its drawings.
    class AdjustedPicture
    {
    public:
        virtual ~AdjustedPicture() = default;
        virtual HRESULT Draw(Painter& painter, unsigned device, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze) = 0;
        virtual void PictureChanged() = 0;   // another photo: what was kept of the last is no use
        virtual void DeviceChanged() = 0;
    };
    std::unique_ptr<AdjustedPicture> MakeAdjustedPicture();
    // What takes a while the first time, on a worker.
    void PrepareAdjusting();
}
