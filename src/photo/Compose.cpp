#include "photo/Compose.h"
#include "ErrorText.h"
#include "Log.h"
#include "photo/Gpu.h"

#include <d2d1effects.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>

namespace sd::photo
{
    using canvas::Raster;

    ID2D1Bitmap1* Bitmaps::Get(ID2D1DeviceContext* dc, unsigned device, const std::shared_ptr<const Raster>& raster)
    {
        if (!raster || raster->Empty())
            return nullptr;
        ComPtr<ID2D1Device> current;
        dc->GetDevice(&current);
        if (current != m_device || device != m_generation)
        {
            m_map.clear();
            m_device = current;
            m_generation = device;
        }
        auto& e = m_map[raster.get()];
        if (!e.bitmap || e.raster.lock() != raster)
        {
            HRESULT hr = S_OK;
            e.bitmap = gpu::Upload(dc, *raster, &hr);
            e.raster = raster;
            if (!e.bitmap)
                log::Warn(L"photo: cannot make a {}x{} bitmap ({})", raster->width, raster->height, HexCode(hr));
        }
        return e.bitmap.Get();
    }

    // ---- Edit Photos --------------------------------------------------------------------------------

    HRESULT DrawAdjusted(ID2D1DeviceContext* dc, unsigned device, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze,
                         fx::AdjustGraph& graph, Bitmaps& bitmaps, CpuCopy& cpu)
    {
        if (photo.Empty())
            return E_INVALIDARG;
        const unsigned outW = std::max(1u, unsigned(std::lround(photo.width * scale)));
        const unsigned outH = std::max(1u, unsigned(std::lround(photo.height * scale)));
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (graph.dc != dc)
            graph = fx::AdjustGraph{ dc };
        if (!graph.failed)
        {
            auto* bitmap = bitmaps.Get(dc, device, photo.raster);
            if (!bitmap)
                return E_OUTOFMEMORY;
            fx::PrepareContext(dc);
            ComPtr<ID2D1Image> source = bitmap;
            if (photo.raster->width != outW || photo.raster->height != outH)
            {
                // The graph runs at the output's size, so its radii are in output pixels.
                if (!graph.resample && FAILED(dc->CreateEffect(CLSID_D2D12DAffineTransform, &graph.resample)))
                    graph.resample.Reset();
                if (graph.resample)
                {
                    const auto m = D2D1::Matrix3x2F::Scale(float(outW) / photo.raster->width, float(outH) / photo.raster->height);
                    const UINT32 cubic = 5, hard = D2D1_BORDER_MODE_HARD;   // D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                    graph.resample->SetValue(0, D2D1_PROPERTY_TYPE_ENUM, reinterpret_cast<const BYTE*>(&cubic), 4);
                    graph.resample->SetValue(1, D2D1_PROPERTY_TYPE_ENUM, reinterpret_cast<const BYTE*>(&hard), 4);
                    graph.resample->SetValue(2, D2D1_PROPERTY_TYPE_MATRIX_3X2, reinterpret_cast<const BYTE*>(&m), sizeof(m));
                    graph.resample->SetInput(0, bitmap);
                    graph.resample->GetOutput(&source);
                }
                else
                    graph.failed = true;
            }
            if (!graph.failed)
                if (auto image = fx::Adjust(dc, graph, source.Get(), outW, outH, photo.width, photo.height, scale, a, haze))
                {
                    dc->DrawImage(image.Get());
                    return S_OK;
                }
        }

        // The CPU path, on a copy at the output's size.
        auto* bitmap = bitmaps.Get(dc, device, AdjustOnCpu(cpu, scale, photo, a, haze));
        if (!bitmap)
            return E_OUTOFMEMORY;
        dc->DrawBitmap(bitmap, D2D1::RectF(0, 0, float(outW), float(outH)), 1.f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
        return S_OK;
    }
}
