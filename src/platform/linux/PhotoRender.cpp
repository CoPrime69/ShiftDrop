// The Linux side of photo/Render.h: the photo tools draw with cairo, in memory, and the CPU does Edit
// Photos, with the same maths as the GPU's on Windows (photo/Shade.h).
#include "photo/Render.h"
#include "platform/linux/CairoPainter.h"

#include <algorithm>
#include <format>

namespace sd::photo
{
    using canvas::Raster;

    namespace
    {
        struct CpuAdjusted final : AdjustedPicture
        {
            CpuCopy kept;
            Pictures pictures;

            HRESULT Draw(Painter& painter, unsigned, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze) override
            {
                if (photo.Empty())
                    return E_INVALIDARG;
                const auto adjusted = AdjustOnCpu(kept, scale, photo, a, haze);
                pictures.Clear();   // only ever the last
                const auto* picture = pictures.Get(painter, adjusted);
                if (!picture)
                    return E_OUTOFMEMORY;
                painter.DrawPicture(*picture, Painter::Matrix{}, true);
                return S_OK;
            }
            void PictureChanged() override { kept = {}; }
            void DeviceChanged() override {}
        };
    }

    unsigned LargestEdge() { return 32767; }   // cairo's largest image

    HRESULT DrawToRaster(unsigned w, unsigned h, const std::function<HRESULT(Painter&)>& draw, Raster& out, std::wstring& error, std::wstring* device)
    {
        if (std::max(w, h) > LargestEdge())
        {
            error = std::format(L"the result would be {}x{}, larger than the {} pixels that can be drawn", w, h, LargestEdge());
            return E_INVALIDARG;
        }
        cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, static_cast<int>(w), static_cast<int>(h));
        cairo_t* cr = cairo_create(surface);
        HRESULT hr = cairo_status(cr) == CAIRO_STATUS_SUCCESS ? S_OK : E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
        {
            linuxapp::CairoPainter painter("sans-serif");
            painter.SetPixels(1.f);
            painter.Begin(cr);
            hr = draw(painter);
        }
        // An error anywhere in the drawing: part of it would be missing.
        if (SUCCEEDED(hr) && cairo_status(cr) != CAIRO_STATUS_SUCCESS)
            hr = cairo_status(cr) == CAIRO_STATUS_NO_MEMORY ? E_OUTOFMEMORY : E_FAIL;
        cairo_destroy(cr);
        cairo_surface_flush(surface);
        if (SUCCEEDED(hr) && !out.Allocate(w, h))
            hr = E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
        {
            const unsigned char* from = cairo_image_surface_get_data(surface);
            const int stride = cairo_image_surface_get_stride(surface);
            for (unsigned y = 0; y < h; ++y)
            {
                const auto* row = reinterpret_cast<const uint32_t*>(from + static_cast<ptrdiff_t>(y) * stride);
                for (unsigned x = 0; x < w; ++x)
                {
                    uint8_t* p = out.At(x, y);
                    const unsigned a = row[x] >> 24;
                    for (int c = 0; c < 3; ++c)
                        p[c] = static_cast<uint8_t>(a ? std::min(255u, ((row[x] >> (8 * c) & 255u) * 255u + a / 2) / a) : 0);
                    p[3] = static_cast<uint8_t>(a);
                }
            }
            if (device)
                *device = L"cairo";
        }
        else
            error = hr == E_OUTOFMEMORY ? L"there isn't enough memory for the result" : L"drawing failed";
        cairo_surface_destroy(surface);
        return hr;
    }

    std::optional<HRESULT> AdjustOnGpu(const Raster&, const Adjustments&, const HazeModel*, Raster&, std::wstring&, std::wstring&, std::wstring&)
    {
        return std::nullopt;
    }

    std::unique_ptr<AdjustedPicture> MakeAdjustedPicture() { return std::make_unique<CpuAdjusted>(); }
    void PrepareAdjusting() {}
}
