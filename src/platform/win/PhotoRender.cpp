// The Win32 side of photo/Render.h: the photo tools draw on the shared Direct2D device (photo/Gpu.h), the
// GPU's or Windows' software one, and Edit Photos with its effects (photo/Effects.h).
#include "photo/Render.h"
#include "ErrorText.h"
#include "Log.h"
#include "photo/Compose.h"
#include "photo/Gpu.h"
#include "platform/win/D2DPainter.h"
#include "platform/win/MarkText.h"

#include <d2d1_1.h>

#include <algorithm>
#include <format>

namespace sd::photo
{
    using canvas::Raster;

    namespace
    {
        // Draws `w` x `h` on the shared Direct2D device and reads it back; makes the device again once if
        // it was lost.
        HRESULT OnGpu(unsigned w, unsigned h, const std::function<HRESULT(ID2D1DeviceContext*, unsigned attempt)>& draw, Raster& out, std::wstring& error,
                      std::wstring* device)
        {
            for (int attempt = 0; attempt < 2; ++attempt)
            {
                const auto gpu = gpu::Device::Get();
                if (!gpu)
                {
                    error = L"Direct2D isn't available on this PC";
                    return E_NOINTERFACE;
                }
                auto dc = gpu->NewContext();
                if (!dc)
                {
                    error = L"no Direct2D context";
                    return E_FAIL;
                }
                if (std::max(w, h) > gpu::MaxEdge(dc.Get()))
                {
                    error = std::format(L"the result would be {}x{}, larger than the {} pixels the GPU can draw", w, h, gpu::MaxEdge(dc.Get()));
                    return E_INVALIDARG;
                }
                const HRESULT hr = gpu::RenderToRaster(dc.Get(), w, h, [&](ID2D1DeviceContext* on) { return draw(on, static_cast<unsigned>(attempt) + 1); }, out);
                if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET))
                {
                    gpu::Device::Lost(gpu.get());
                    continue;
                }
                if (FAILED(hr))
                    error = L"drawing failed (" + HexCode(hr) + L")";
                if (device)
                    *device = gpu->Name();
                return hr;
            }
            error = L"the GPU was reset twice while drawing";
            return E_FAIL;
        }

        struct Direct2DAdjusted final : AdjustedPicture
        {
            fx::AdjustGraph graph;
            Bitmaps bitmaps;
            CpuCopy cpu;

            HRESULT Draw(Painter& painter, unsigned device, double scale, const Picture& photo, const Adjustments& a, const HazeModel* haze) override
            {
                ComPtr<ID2D1DeviceContext> dc;
                const HRESULT hr = static_cast<D2DPainter&>(painter).Target()->QueryInterface(IID_PPV_ARGS(&dc));
                return FAILED(hr) ? hr : DrawAdjusted(dc.Get(), device, scale, photo, a, haze, graph, bitmaps, cpu);
            }
            void PictureChanged() override { cpu = {}; }
            void DeviceChanged() override
            {
                graph = {};
                cpu = {};
                bitmaps.Clear();
            }
        };
    }

    HRESULT DrawToRaster(unsigned w, unsigned h, const std::function<HRESULT(Painter&)>& draw, Raster& out, std::wstring& error, std::wstring* device)
    {
        return OnGpu(w, h, [&](ID2D1DeviceContext* dc, unsigned attempt) {
            D2DPainter painter(nullptr, WriteFactory(), L"", L"");
            painter.Begin(dc, attempt);   // another attempt is another device: pictures are made again for it
            return draw(painter);
        }, out, error, device);
    }

    unsigned LargestEdge()
    {
        const auto gpu = gpu::Device::Get();
        const auto dc = gpu ? gpu->NewContext() : nullptr;
        return dc ? gpu::MaxEdge(dc.Get()) : 0;
    }

    std::optional<HRESULT> AdjustOnGpu(const Raster& in, const Adjustments& a, const HazeModel* haze, Raster& out, std::wstring& error, std::wstring& device,
                                       std::wstring& note)
    {
        if (!gpu::Device::Get())
            return std::nullopt;
        fx::AdjustGraph graph;
        Bitmaps bitmaps;
        CpuCopy cpu;
        const Picture pic = Picture::Of(std::shared_ptr<const Raster>(&in, [](const Raster*) {}));
        std::wstring name;
        const HRESULT hr = OnGpu(in.width, in.height, [&](ID2D1DeviceContext* dc, unsigned) { return DrawAdjusted(dc, 0, 1.0, pic, a, haze, graph, bitmaps, cpu); },
                                 out, error, &name);
        if (SUCCEEDED(hr))
        {
            device = graph.failed ? std::wstring(L"CPU") : name;
            note = graph.why;
        }
        return hr;
    }

    std::unique_ptr<AdjustedPicture> MakeAdjustedPicture() { return std::make_unique<Direct2DAdjusted>(); }

    void PrepareAdjusting()
    {
        std::wstring error;
        fx::CompileShaders(error);   // once per process
    }
}
