// The Linux side of mediaeditor/PreviewPicture.h.
#include "mediaeditor/PreviewPicture.h"
#include "canvas/Raster.h"

namespace sd::mediatools
{
    bool LoadPreviewPicture(const std::wstring& path, int maxSide, Frame& out)
    {
        canvas::Raster picture;
        std::wstring error;
        if (FAILED(canvas::LoadRaster(path, picture, error, static_cast<UINT>(maxSide))) || picture.Empty())
            return false;
        out.w = static_cast<int>(picture.width);
        out.h = static_cast<int>(picture.height);
        out.bgra.resize(static_cast<size_t>(out.w) * out.h);
        for (size_t i = 0; i < out.bgra.size(); ++i)
        {
            const uint8_t* p = &picture.px[i * 4];
            const auto over = [&](int c) { return static_cast<uint32_t>((p[c] * p[3] + 127) / 255); };
            out.bgra[i] = 0xFF000000u | over(2) << 16 | over(1) << 8 | over(0);
        }
        return true;
    }
}
