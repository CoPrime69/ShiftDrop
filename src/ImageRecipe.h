#pragma once
#include "Action.h"
#include "Recipe.h"
#include "StagedOutput.h"

#include <cstdint>
#include <functional>
#include <set>
#include <stop_token>
#include <string>

// What the image recipes need that doesn't depend on how pictures are decoded and encoded: which types
// this PC handles, running a recipe into a staging file, and the size maths (ImageRecipe.cpp). Windows
// does the decoding and encoding with WIC (ImagePipeline.h).
namespace sd
{
    // What this PC can decode and encode. Built once at startup: WIC decoders depend on optional
    // Store codecs (HEIC, ...), so the list is read at runtime. WebP (libwebp), AVIF (libavif) and SVG
    // (lunasvg) are always available, whatever Windows has installed (ImageHooks.h).
    class ImageCodecs
    {
    public:
        ImageCodecs();   // needs COM initialised on the calling thread
        bool CanDecode(const std::wstring& lowerExtension) const;
        // An image type the image recipes are meant for, even if this PC can't open it yet (HEIC
        // without Windows' HEIF codec): the wheel then shows its slices dimmed, with the reason.
        bool IsImage(const std::wstring& lowerExtension) const;
        // Why CanDecode is false: what to install, or "no image decoder for '.xyz' on this PC".
        std::wstring WhyNotDecodable(const std::wstring& lowerExtension) const;
        // A short line for the wheel's centre when no slice can take such a file ("Needs HEIF
        // Image Extensions"), or empty.
        std::wstring MissingCodecLabel(const std::wstring& lowerExtension) const;
        bool CanEncode(const ImageFormatInfo& format, std::wstring* why = nullptr) const;
        const std::wstring& Summary() const { return m_summary; }

    private:
        std::set<std::wstring> m_decodable;
        std::wstring m_summary;
    };

    // Runs an image recipe on `source` into `out`'s staging file (ImagePipeline.h has how), with
    // RunImageRecipe's `error` and `format`. Leaves the file closed, ready for Commit or Fail.
    HRESULT RunImageRecipeToFile(const Recipe& recipe, const std::wstring& source, const StagedOutput& out, std::stop_token stop,
                                 std::wstring& error, const ImageFormatInfo* format = nullptr);

    // The size an image.resize or image.scale step makes of a w x h picture; false when it leaves
    // the size alone (neither ever enlarges).
    bool ShrunkSize(const RecipeStep& step, UINT w, UINT h, UINT& nw, UINT& nh);
    // The size of the recipe's first shrink of an upright w x h picture, turned to the way the
    // file stores it (`storedSideways`: EXIF orientation 5 to 8). False when nothing shrinks it.
    bool FirstShrink(const Recipe& recipe, UINT w, UINT h, bool storedSideways, UINT& tw, UINT& th);

    // The highest quality in [low, high] whose encoded size (from `sizeAt`, -1 on error) is at most
    // `target`, or -1 if none fits. Used by image.compress; exposed for tests.
    int BestQualityUnder(int64_t target, int low, int high, const std::function<int64_t(int)>& sizeAt);
    // How much to scale each side by when even the lowest quality came out `got` bytes for `target`.
    double ShrinkFactor(int64_t target, int64_t got);
}
