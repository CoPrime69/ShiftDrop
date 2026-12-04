// The image recipes' size maths, the same whichever library decodes and encodes the pictures.
#include "ImageRecipe.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace sd
{
    bool ShrunkSize(const RecipeStep& step, UINT w, UINT h, UINT& nw, UINT& nh)
    {
        double k = 1.0;
        if (step.action == "image.resize")
        {
            const UINT maxEdge = step.params["maxEdge"].get<UINT>();
            if (std::max(w, h) <= maxEdge)
                return false;
            k = static_cast<double>(maxEdge) / std::max(w, h);
        }
        else if (step.action == "image.scale")
        {
            k = step.params["percent"].get<int>() / 100.0;
            if (k >= 1.0)
                return false;
        }
        else
            return false;
        nw = std::max(1u, static_cast<UINT>(w * k + 0.5));
        nh = std::max(1u, static_cast<UINT>(h * k + 0.5));
        return true;
    }

    bool FirstShrink(const Recipe& recipe, UINT w, UINT h, bool storedSideways, UINT& tw, UINT& th)
    {
        bool sideways = storedSideways;
        for (const auto& step : recipe.steps)
        {
            if (ShrunkSize(step, w, h, tw, th))
            {
                if (sideways)
                    std::swap(tw, th);
                return true;
            }
            if (step.action == "image.rotate" && step.params["degrees"].get<std::string>() != "180")
            {
                std::swap(w, h);
                sideways = !sideways;
            }
        }
        return false;
    }

    int BestQualityUnder(int64_t target, int low, int high, const std::function<int64_t(int)>& sizeAt)
    {
        // Size grows with quality (near enough for JPEG and WebP), so a binary search finds the highest
        // quality that fits in about log2(high - low) encodes.
        int best = -1;
        while (low <= high)
        {
            const int q = (low + high) / 2;
            const int64_t got = sizeAt(q);
            if (got < 0)
                return -1;
            if (got <= target)
            {
                best = q;
                low = q + 1;
            }
            else
            {
                high = q - 1;
            }
        }
        return best;
    }

    double ShrinkFactor(int64_t target, int64_t got)
    {
        // Bytes scale roughly with pixel count, so each side shrinks by the square root, with a margin.
        if (got <= 0 || target <= 0)
            return 1.0;
        return std::clamp(std::sqrt(static_cast<double>(target) / static_cast<double>(got)) * 0.92, 0.1, 0.95);
    }
}
