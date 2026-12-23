#pragma once
#include "pdf/PageMarks.h"
#include "photo/Drawing.h"
#include "photo/Effects.h"

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <string>

// What of the photo tools' results is Windows' own: Edit Photos with Direct2D's effects, and marks as a
// PDF's own text and shapes, with the glyphs DirectWrite lays out. The rest is Drawing.h's.
namespace sd::photo
{
    using Microsoft::WRL::ComPtr;

    // Device bitmaps of the pictures a result uses, made once per device and kept between renders.
    class Bitmaps
    {
    public:
        ID2D1Bitmap1* Get(ID2D1DeviceContext* dc, unsigned device, const std::shared_ptr<const canvas::Raster>& raster);
        void Clear() { m_map.clear(); }

    private:
        struct Entry
        {
            std::weak_ptr<const canvas::Raster> raster;   // a freed raster's address can come back for a new one
            ComPtr<ID2D1Bitmap1> bitmap;
        };
        ComPtr<ID2D1Device> m_device;
        unsigned m_generation = ~0u;
        std::map<const canvas::Raster*, Entry> m_map;
    };

    // ---- Edit Photos ----------------------------------------------------------------------------
    // The adjusted photo. The GPU effects when the device runs them, else the CPU pipeline on a copy
    // (`cpu` caches it between renders of the same settings).
    HRESULT DrawAdjusted(ID2D1DeviceContext* dc, unsigned device, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze,
                         fx::AdjustGraph& graph, Bitmaps& bitmaps, CpuCopy& cpu);
}
