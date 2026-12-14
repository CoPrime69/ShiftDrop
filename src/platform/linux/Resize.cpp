// The Linux image pipeline's resampler (ImageCodecs.h): separable, Catmull-Rom cubic, with the filter
// widened by the scale factor when shrinking. The colours are weighted by alpha (premultiplied) while
// they are mixed, so a transparent pixel's colour never shows at an edge.
#include "platform/linux/ImageCodecs.h"

#include <algorithm>
#include <cmath>

namespace sd::formats
{
    namespace
    {
        double Cubic(double x)
        {
            x = std::fabs(x);
            if (x < 1.0)
                return (1.5 * x - 2.5) * x * x + 1.0;
            if (x < 2.0)
                return ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0;
            return 0.0;
        }

        // For each output position along one side: the first source pixel it reads, and the weight of
        // each one from there.
        struct Taps
        {
            std::vector<uint32_t> first;
            std::vector<uint32_t> count;
            std::vector<float> weights;   // `stride` per output position
            uint32_t stride = 0;
        };

        Taps Plan(uint32_t from, uint32_t to)
        {
            const double scale = static_cast<double>(from) / to;
            const double widen = std::max(1.0, scale);
            const double support = 2.0 * widen;
            Taps taps;
            taps.stride = static_cast<uint32_t>(std::ceil(support)) * 2 + 1;
            taps.first.resize(to);
            taps.count.resize(to);
            taps.weights.assign(static_cast<size_t>(to) * taps.stride, 0.0f);
            for (uint32_t i = 0; i < to; ++i)
            {
                const double centre = (i + 0.5) * scale;
                const auto left = static_cast<int64_t>(std::max(0.0, std::floor(centre - support)));
                const auto right = static_cast<int64_t>(std::min<double>(from, std::ceil(centre + support)));
                const auto n = static_cast<uint32_t>(std::min<int64_t>(right - left, taps.stride));
                double sum = 0;
                std::vector<double> w(n);
                for (uint32_t k = 0; k < n; ++k)
                {
                    w[k] = Cubic((left + k + 0.5 - centre) / widen);
                    sum += w[k];
                }
                taps.first[i] = static_cast<uint32_t>(left);
                taps.count[i] = n;
                for (uint32_t k = 0; k < n; ++k)
                    taps.weights[static_cast<size_t>(i) * taps.stride + k] = static_cast<float>(sum != 0 ? w[k] / sum : 0);
            }
            return taps;
        }

        uint8_t Channel(float v) { return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L)); }
    }

    Image Resize(const Image& image, uint32_t width, uint32_t height)
    {
        if (image.Empty() || width == 0 || height == 0 || (width == image.width && height == image.height))
            return image;
        const Taps across = Plan(image.width, width);
        const Taps down = Plan(image.height, height);

        // Source rows resampled across, premultiplied, made as the output rows reach them and dropped
        // once they are behind: only a filter's height of them is ever kept.
        std::vector<std::vector<float>> rows(image.height);
        std::vector<float> source(static_cast<size_t>(image.width) * 4);
        const auto resampleRow = [&](uint32_t y) {
            const uint8_t* p = image.Row(y);
            for (uint32_t x = 0; x < image.width; ++x, p += 4)
            {
                const float a = p[3] / 255.0f;
                source[x * 4 + 0] = p[0] * a;
                source[x * 4 + 1] = p[1] * a;
                source[x * 4 + 2] = p[2] * a;
                source[x * 4 + 3] = p[3];
            }
            auto& row = rows[y];
            row.assign(static_cast<size_t>(width) * 4, 0.0f);
            for (uint32_t x = 0; x < width; ++x)
            {
                const float* w = &across.weights[static_cast<size_t>(x) * across.stride];
                const float* s = &source[static_cast<size_t>(across.first[x]) * 4];
                float b = 0, g = 0, r = 0, a = 0;
                for (uint32_t k = 0; k < across.count[x]; ++k, s += 4)
                {
                    b += s[0] * w[k];
                    g += s[1] * w[k];
                    r += s[2] * w[k];
                    a += s[3] * w[k];
                }
                row[x * 4 + 0] = b;
                row[x * 4 + 1] = g;
                row[x * 4 + 2] = r;
                row[x * 4 + 3] = a;
            }
        };

        Image out;
        out.width = width;
        out.height = height;
        out.bgra.resize(static_cast<size_t>(width) * height * 4);
        uint32_t dropped = 0;
        for (uint32_t y = 0; y < height; ++y)
        {
            const uint32_t first = down.first[y], n = down.count[y];
            for (; dropped < first; ++dropped)
                std::vector<float>().swap(rows[dropped]);
            for (uint32_t k = 0; k < n; ++k)
                if (rows[first + k].empty())
                    resampleRow(first + k);
            const float* w = &down.weights[static_cast<size_t>(y) * down.stride];
            uint8_t* o = out.Row(y);
            for (uint32_t x = 0; x < width; ++x, o += 4)
            {
                float b = 0, g = 0, r = 0, a = 0;
                for (uint32_t k = 0; k < n; ++k)
                {
                    const float* s = &rows[first + k][static_cast<size_t>(x) * 4];
                    b += s[0] * w[k];
                    g += s[1] * w[k];
                    r += s[2] * w[k];
                    a += s[3] * w[k];
                }
                const uint8_t alpha = Channel(a);
                if (alpha == 0)
                {
                    o[0] = o[1] = o[2] = o[3] = 0;
                    continue;
                }
                const float k = 255.0f / a;   // back to straight alpha (a >= 0.5 here)
                o[0] = Channel(b * k);
                o[1] = Channel(g * k);
                o[2] = Channel(r * k);
                o[3] = alpha;
            }
        }
        return out;
    }
}
