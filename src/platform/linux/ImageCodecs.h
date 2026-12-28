#pragma once
#include "formats/Pixels.h"
#include "platform/WinTypes.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

// The picture codecs and the resampler of the Linux image pipeline (platform/linux/ImagePipeline.cpp),
// in place of WIC: each reads a whole file's bytes into a formats::Image (BGRA, straight alpha) or
// writes one. AVIF and SVG are formats/Avif.h and formats/Svg.h, the same code as on Windows.
namespace sd::formats
{
    // A decoded picture and what the encoders keep from its file: the resolution, in dots per inch
    // (0 when the file doesn't say), and the EXIF orientation it is stored with (1 to 8).
    struct Decoded
    {
        Image image;
        uint32_t width = 0, height = 0;   // the size stored in the file, when `image` was decoded smaller
        double dpiX = 0, dpiY = 0;
        int orientation = 1;
    };

    // The types DecodeFile reads (".jpg.jpeg.jpe.jfif"...), each with what reads it, as WIC lists its
    // decoders.
    struct ImageReader
    {
        const wchar_t* extensions;
        const wchar_t* name;
    };
    std::span<const ImageReader> ImageReaders();

    // Asked, from a JPEG's stored size and orientation, for the smallest size it may be decoded at
    // (DecodeJpeg's minWidth and minHeight); false to decode it whole.
    using DecodeSize = std::function<bool(uint32_t width, uint32_t height, int orientation, uint32_t& minWidth, uint32_t& minHeight)>;
    // A picture file, by its extension: the first frame or page, as it is stored (`orientation` says
    // how to turn it upright; AVIF and SVG come upright already).
    HRESULT DecodeFile(const std::wstring& path, Decoded& out, std::wstring& error, const DecodeSize& shrink = {});

    // A picture in memory, by what its first bytes say it is (JPEG, PNG, WebP, AVIF, TIFF, GIF or BMP):
    // the first frame or page, as it is stored. A document's pictures, which come without a file name.
    HRESULT DecodeBytes(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);

    // The stored size and EXIF orientation from a JPEG's header, without decoding it.
    bool ReadJpegSize(std::span<const uint8_t> bytes, uint32_t& width, uint32_t& height, int& orientation);
    // JPEG (libjpeg-turbo). When `minWidth` and `minHeight` are given, the picture may be decoded
    // smaller, by a power of two down to 1/8 (the DCT scales it at no cost), as long as it stays at
    // least that big: what WIC's decoder does for the first shrink of a recipe.
    HRESULT DecodeJpeg(std::span<const uint8_t> bytes, uint32_t minWidth, uint32_t minHeight, Decoded& out, std::wstring& error);
    HRESULT DecodePng(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);
    HRESULT DecodeWebP(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);
    HRESULT DecodeTiff(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);   // the first page
    HRESULT DecodeGif(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);    // the first frame
    HRESULT DecodeBmp(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error);

    // Every frame of a GIF, one at a time, as the file stores it (formats/Frames.cpp draws them in
    // turn): its pixels, at its own size with its transparent colour see-through, where it goes on the
    // GIF's screen, what becomes of it before the next (2 cleared, 3 put back) and its delay in
    // hundredths of a second. `each` may take the picture; false stops (S_OK).
    struct GifScreen
    {
        uint32_t width = 0, height = 0;   // 0 when the file doesn't say
    };
    struct GifFrame
    {
        Image picture;
        uint32_t left = 0, top = 0;
        int disposal = 0;
        int delay = 0;
    };
    using GifFrameFn = std::function<bool(const GifScreen& screen, GifFrame& frame, uint32_t index)>;
    HRESULT ReadGifFrames(std::span<const uint8_t> bytes, const GifFrameFn& each, std::wstring& error);
    // Can a file of `fileSize` bytes have the canvas its frames are drawn on: its screen, or what its
    // first frame reaches if that is bigger? The limits of a single picture (PlausibleSize).
    bool GifCanvasFits(const GifScreen& screen, const GifFrame& first, size_t fileSize);
    // How many whole frames a GIF has, without decoding them; 0 when it can't be read. A file cut short,
    // or without its end mark (many have none), has the frames before that.
    uint32_t CountGifFrames(std::span<const uint8_t> bytes);

    // Every page of a TIFF, in order, each as DecodeTiff gives the first. False from `each` stops
    // (S_OK).
    using TiffPageFn = std::function<bool(Decoded& page, uint32_t index, uint32_t count)>;
    HRESULT ReadTiffPages(std::span<const uint8_t> bytes, const TiffPageFn& each, std::wstring& error);
    // How many pages a TIFF has; 0 when it can't be read.
    uint32_t CountTiffPages(std::span<const uint8_t> bytes);

    // A multi-page TIFF in memory, a page at a time, each page as EncodeTiff writes one picture.
    class TiffPagesEncoder
    {
    public:
        TiffPagesEncoder();
        ~TiffPagesEncoder();
        TiffPagesEncoder(const TiffPagesEncoder&) = delete;
        TiffPagesEncoder& operator=(const TiffPagesEncoder&) = delete;

        HRESULT Add(const Image& page, std::wstring& error);
        // The whole file, once every page is in.
        HRESULT Finish(std::vector<uint8_t>& out, std::wstring& error);

    private:
        struct State;
        std::unique_ptr<State> m;
    };

    // `quality` is 1..100 for the lossy formats. A picture whose every pixel is opaque is written
    // without an alpha channel.
    HRESULT EncodeJpeg(const Image& image, int quality, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error);
    HRESULT EncodePng(const Image& image, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error);
    HRESULT EncodeWebP(const Image& image, int quality, std::vector<uint8_t>& out, std::wstring& error);
    HRESULT EncodeTiff(const Image& image, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error);
    HRESULT EncodeBmp(const Image& image, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error);

    // The picture resampled to `width` x `height` with a cubic filter that widens with the scale
    // factor when it shrinks, so every source pixel counts (as WIC's HighQualityCubic does).
    // Transparent pixels don't bleed their colour into the ones next to them.
    Image Resize(const Image& image, uint32_t width, uint32_t height);

    // The EXIF orientation (1 to 8) in a TIFF structure ("II*\0" or "MM\0*" first), 1 if none.
    int OrientationOfExif(std::span<const uint8_t> tiff);
    // Turns a picture stored with EXIF orientation `orientation` upright.
    void MakeUpright(Image& image, int orientation);
    // Is a picture stored with this orientation turned on its side (5 to 8)?
    constexpr bool StoredSideways(int orientation) { return orientation >= 5 && orientation <= 8; }

    // Can a file of `bytes` hold a picture of `pixels`? No format here packs more than 65536 pixels
    // into a byte for any picture a camera or an editor makes, so a header that claims more (a 100-byte
    // file "of" 16384 x 16384) is refused before memory is set aside for it.
    constexpr bool PlausibleSize(uint64_t pixels, size_t bytes) { return pixels <= uint64_t{ bytes } * 65536; }

    // A resolution from a file, or 0 when it isn't one a picture can have (above 65535 dpi, which JPEG
    // can't store, or not a number).
    constexpr double SaneDpi(double dpi) { return dpi > 0 && dpi <= 65535 ? dpi : 0; }

    // The codecs' failure, as WIC reports a file it can't read.
    inline constexpr HRESULT kBadImage = WINCODEC_ERR_BADIMAGE;
}
