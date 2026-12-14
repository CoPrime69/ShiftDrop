// The Linux image pipeline's codecs (src/platform/linux/ImageCodecs.h) on the libraries that do what
// WIC does on Windows: libjpeg-turbo, libpng, libwebp, libtiff and giflib, and the shared libavif code.
// Lossless formats must give back every pixel; lossy ones each channel within a tolerance.
#include "TestUtil.h"
#include "formats/Avif.h"
#include "formats/Svg.h"
#include "platform/linux/ImageCodecs.h"

#include <fontconfig/fontconfig.h>
#include <gif_lib.h>
#include <tiffio.h>
#include <turbojpeg.h>
#include <webp/decode.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <random>
#include <zlib.h>

using namespace sd;
using namespace sd::formats;
using namespace sd::test;

namespace
{
    // A gradient with every channel moving, and alpha from 0 to 255 when `alpha`.
    Image Gradient(uint32_t w, uint32_t h, bool alpha)
    {
        Image image;
        image.width = w;
        image.height = h;
        image.bgra.resize(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                uint8_t* p = image.Row(y) + x * 4;
                p[0] = static_cast<uint8_t>(x * 255 / std::max(1u, w - 1));
                p[1] = static_cast<uint8_t>(y * 255 / std::max(1u, h - 1));
                p[2] = static_cast<uint8_t>((x + y) * 255 / std::max(1u, w + h - 2));
                p[3] = alpha ? static_cast<uint8_t>(x * 255 / std::max(1u, w - 1)) : 255;
            }
        return image;
    }

    // The largest difference of any colour channel, between pixels that are visible in both.
    int ColourError(const Image& a, const Image& b)
    {
        int worst = 0;
        for (size_t i = 0; i < a.bgra.size() && i < b.bgra.size(); i += 4)
            if (a.bgra[i + 3] == 255 && b.bgra[i + 3] == 255)
                for (int c = 0; c < 3; ++c)
                    worst = std::max(worst, std::abs(a.bgra[i + c] - b.bgra[i + c]));
        return worst;
    }

    // Every way of cutting `bytes` short, and random damage: the decoder may fail, never crash (the
    // sanitizer builds run this too).
    template <class Decode>
    void SurvivesDamage(const std::vector<uint8_t>& bytes, Decode decode)
    {
        std::wstring error;
        for (size_t cut = 0; cut < bytes.size(); cut += std::max<size_t>(1, bytes.size() / 97))
        {
            Decoded d;
            decode(std::span(bytes.data(), cut), d, error);
        }
        std::mt19937 random(7);
        for (int i = 0; i < 300; ++i)
        {
            auto damaged = bytes;
            for (int k = 0; k < 4; ++k)
                damaged[8 + random() % (damaged.size() - 8)] = static_cast<uint8_t>(random());
            Decoded d;
            decode(damaged, d, error);
        }
    }

    // A JPEG with an EXIF block that says `orientation`, put in right after the start marker.
    std::vector<uint8_t> WithOrientation(std::vector<uint8_t> jpeg, uint8_t orientation)
    {
        const std::vector<uint8_t> tiff = { 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, orientation, 0, 0, 0, 0, 0, 0, 0 };
        std::vector<uint8_t> app1 = { 0xFF, 0xE1, 0, 0, 'E', 'x', 'i', 'f', 0, 0 };
        app1.insert(app1.end(), tiff.begin(), tiff.end());
        const size_t length = app1.size() - 2;
        app1[2] = static_cast<uint8_t>(length >> 8);
        app1[3] = static_cast<uint8_t>(length);
        jpeg.insert(jpeg.begin() + 2, app1.begin(), app1.end());
        return jpeg;
    }
}

TEST(LinuxCodecs, PngIsLossless)
{
    std::wstring error;
    const Image image = Gradient(37, 23, true);
    std::vector<uint8_t> png;
    ASSERT_EQ(EncodePng(image, 300, 300, png, error), S_OK) << Narrow(error);
    Decoded back;
    ASSERT_EQ(DecodePng(png, back, error), S_OK) << Narrow(error);
    EXPECT_EQ(back.image.width, 37u);
    EXPECT_EQ(back.image.height, 23u);
    EXPECT_EQ(back.image.bgra, image.bgra);
    EXPECT_EQ(back.dpiX, 300);
    EXPECT_EQ(back.dpiY, 300);

    // An opaque picture is written without an alpha channel (IHDR colour type 2: RGB), as WIC does.
    const Image opaque = Gradient(20, 10, false);
    ASSERT_EQ(EncodePng(opaque, 0, 0, png, error), S_OK);
    ASSERT_GT(png.size(), 26u);
    EXPECT_EQ(png[25], 2);
    ASSERT_EQ(DecodePng(png, back, error), S_OK);
    EXPECT_EQ(back.image.bgra, opaque.bgra);

    SurvivesDamage(png, [](std::span<const uint8_t> b, Decoded& d, std::wstring& e) { return DecodePng(b, d, e); });
}

TEST(LinuxCodecs, JpegKeepsColoursResolutionAndOrientation)
{
    std::wstring error;
    const Image image = Gradient(64, 48, false);
    std::vector<uint8_t> jpeg;
    ASSERT_EQ(EncodeJpeg(image, 95, 72, 144, jpeg, error), S_OK) << Narrow(error);
    Decoded back;
    ASSERT_EQ(DecodeJpeg(jpeg, 0, 0, back, error), S_OK) << Narrow(error);
    EXPECT_EQ(back.image.width, 64u);
    EXPECT_EQ(back.image.height, 48u);
    EXPECT_LE(ColourError(image, back.image), 16);
    EXPECT_EQ(back.dpiX, 72);
    EXPECT_EQ(back.dpiY, 144);
    EXPECT_EQ(back.orientation, 1);

    // A transparent pixel is written as if on white: JPEG has no alpha.
    Image clear = Gradient(16, 16, false);
    for (size_t i = 0; i < clear.bgra.size(); i += 4)
        clear.bgra[i + 3] = 0;
    ASSERT_EQ(EncodeJpeg(clear, 95, 0, 0, jpeg, error), S_OK);
    ASSERT_EQ(DecodeJpeg(jpeg, 0, 0, back, error), S_OK);
    EXPECT_GE(back.image.bgra[0], 245);
    EXPECT_GE(back.image.bgra[1], 245);
    EXPECT_GE(back.image.bgra[2], 245);

    // The EXIF orientation comes with the header.
    ASSERT_EQ(EncodeJpeg(image, 90, 0, 0, jpeg, error), S_OK);
    const auto turned = WithOrientation(jpeg, 6);
    uint32_t w = 0, h = 0;
    int orientation = 0;
    ASSERT_TRUE(ReadJpegSize(turned, w, h, orientation));
    EXPECT_EQ(w, 64u);
    EXPECT_EQ(h, 48u);
    EXPECT_EQ(orientation, 6);
    ASSERT_EQ(DecodeJpeg(turned, 0, 0, back, error), S_OK);
    EXPECT_EQ(back.orientation, 6);

    SurvivesDamage(jpeg, [](std::span<const uint8_t> b, Decoded& d, std::wstring& e) { return DecodeJpeg(b, 0, 0, d, e); });
}

TEST(LinuxCodecs, JpegDecodesSmallerWhenItCan)
{
    std::wstring error;
    std::vector<uint8_t> jpeg;
    ASSERT_EQ(EncodeJpeg(Gradient(400, 300, false), 90, 0, 0, jpeg, error), S_OK);
    Decoded d;
    // 1/4 is the smallest that still covers 100 x 75; one pixel more needs 1/2.
    ASSERT_EQ(DecodeJpeg(jpeg, 100, 75, d, error), S_OK);
    EXPECT_EQ(d.image.width, 100u);
    EXPECT_EQ(d.image.height, 75u);
    EXPECT_EQ(d.width, 400u);   // the stored size is still known
    EXPECT_EQ(d.height, 300u);
    ASSERT_EQ(DecodeJpeg(jpeg, 101, 75, d, error), S_OK);
    EXPECT_EQ(d.image.width, 200u);
    ASSERT_EQ(DecodeJpeg(jpeg, 10, 10, d, error), S_OK);
    EXPECT_EQ(d.image.width, 50u);   // 1/8 at most
    ASSERT_EQ(DecodeJpeg(jpeg, 400, 300, d, error), S_OK);
    EXPECT_EQ(d.image.width, 400u);
}

TEST(LinuxCodecs, CmykJpegsReadAsPhotoshopWritesThem)
{
    // Inks stored inverted, as Photoshop writes them: 255 is no ink. White, then cyan.
    std::vector<uint8_t> cmyk(16 * 8 * 4, 255);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 8; x < 16; ++x)
            cmyk[(y * 16 + x) * 4] = 0;   // full cyan ink
    tjhandle c = tj3Init(TJINIT_COMPRESS);
    ASSERT_NE(c, nullptr);
    tj3Set(c, TJPARAM_QUALITY, 100);
    tj3Set(c, TJPARAM_SUBSAMP, TJSAMP_444);
    unsigned char* jpeg = nullptr;
    size_t size = 0;
    ASSERT_EQ(tj3Compress8(c, cmyk.data(), 16, 0, 8, TJPF_CMYK, &jpeg, &size), 0) << tj3GetErrorStr(c);
    const std::vector<uint8_t> bytes(jpeg, jpeg + size);
    tj3Free(jpeg);
    tj3Destroy(c);

    Decoded d;
    std::wstring error;
    ASSERT_EQ(DecodeJpeg(bytes, 0, 0, d, error), S_OK) << Narrow(error);
    const uint8_t* white = d.image.Row(4) + 2 * 4;
    const uint8_t* cyan = d.image.Row(4) + 12 * 4;
    EXPECT_GE(white[0], 245);
    EXPECT_GE(white[1], 245);
    EXPECT_GE(white[2], 245);
    EXPECT_GE(cyan[0], 245);   // blue
    EXPECT_GE(cyan[1], 245);   // green
    EXPECT_LE(cyan[2], 10);    // no red
}

TEST(LinuxCodecs, WebPKeepsColoursAndAlpha)
{
    std::wstring error;
    const Image image = Gradient(48, 32, true);
    std::vector<uint8_t> webp;
    ASSERT_EQ(EncodeWebP(image, 95, webp, error), S_OK) << Narrow(error);
    Decoded back;
    ASSERT_EQ(DecodeWebP(webp, back, error), S_OK) << Narrow(error);
    ASSERT_EQ(back.image.width, 48u);
    ASSERT_EQ(back.image.height, 32u);
    for (size_t i = 3; i < image.bgra.size(); i += 4)
        ASSERT_NEAR(back.image.bgra[i], image.bgra[i], 2) << "alpha of pixel " << i / 4;

    // An opaque picture has no alpha channel in the file.
    const Image opaque = Gradient(48, 32, false);
    ASSERT_EQ(EncodeWebP(opaque, 95, webp, error), S_OK);
    WebPBitstreamFeatures features{};
    ASSERT_EQ(WebPGetFeatures(webp.data(), webp.size(), &features), VP8_STATUS_OK);
    EXPECT_FALSE(features.has_alpha);
    ASSERT_EQ(DecodeWebP(webp, back, error), S_OK);
    EXPECT_LE(ColourError(opaque, back.image), 24);

    SurvivesDamage(webp, [](std::span<const uint8_t> b, Decoded& d, std::wstring& e) { return DecodeWebP(b, d, e); });
}

TEST(LinuxCodecs, TiffIsLosslessAndKeepsItsOrientation)
{
    std::wstring error;
    for (const bool alpha : { true, false })
    {
        const Image image = Gradient(33, 21, alpha);
        std::vector<uint8_t> tiff;
        ASSERT_EQ(EncodeTiff(image, 200, 100, tiff, error), S_OK) << Narrow(error);
        Decoded back;
        ASSERT_EQ(DecodeTiff(tiff, back, error), S_OK) << Narrow(error);
        ASSERT_EQ(back.image.width, 33u);
        ASSERT_EQ(back.image.height, 21u);
        // Alpha 0 keeps no colour; every visible pixel must come back exactly.
        for (size_t i = 0; i < image.bgra.size(); i += 4)
        {
            ASSERT_EQ(back.image.bgra[i + 3], image.bgra[i + 3]) << i / 4;
            if (image.bgra[i + 3] == 255)
            {
                ASSERT_EQ(back.image.bgra[i], image.bgra[i]) << i / 4;
                ASSERT_EQ(back.image.bgra[i + 1], image.bgra[i + 1]) << i / 4;
                ASSERT_EQ(back.image.bgra[i + 2], image.bgra[i + 2]) << i / 4;
            }
        }
        EXPECT_EQ(back.dpiX, 200);
        EXPECT_EQ(back.dpiY, 100);
        EXPECT_EQ(back.orientation, 1);
        if (alpha)
            SurvivesDamage(tiff, [](std::span<const uint8_t> b, Decoded& d, std::wstring& e) { return DecodeTiff(b, d, e); });
    }

    // A file stored turned (orientation 6) comes back as stored, with its orientation to turn it.
    TempDir dir;
    const auto path = Narrow(dir / L"turned.tif");
    TIFF* t = TIFFOpen(path.c_str(), "w");
    ASSERT_NE(t, nullptr);
    TIFFSetField(t, TIFFTAG_IMAGEWIDTH, 3);
    TIFFSetField(t, TIFFTAG_IMAGELENGTH, 2);
    TIFFSetField(t, TIFFTAG_BITSPERSAMPLE, 8);
    TIFFSetField(t, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(t, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(t, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(t, TIFFTAG_ORIENTATION, ORIENTATION_RIGHTTOP);
    for (uint32_t y = 0; y < 2; ++y)
    {
        uint8_t row[9];
        for (uint32_t x = 0; x < 3; ++x)
        {
            row[x * 3] = static_cast<uint8_t>(x * 100);       // red: the column
            row[x * 3 + 1] = static_cast<uint8_t>(y * 100);   // green: the row
            row[x * 3 + 2] = 0;
        }
        ASSERT_EQ(TIFFWriteScanline(t, row, y, 0), 1);
    }
    TIFFClose(t);
    Decoded turned;
    const auto bytes = ReadAll(dir / L"turned.tif");
    ASSERT_EQ(DecodeTiff(std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()), turned, error), S_OK) << Narrow(error);
    EXPECT_EQ(turned.orientation, 6);
    ASSERT_EQ(turned.image.width, 3u);
    ASSERT_EQ(turned.image.height, 2u);
    EXPECT_EQ(turned.image.Row(1)[2 * 4 + 2], 200);   // as stored: row 1, column 2
    EXPECT_EQ(turned.image.Row(1)[2 * 4 + 1], 100);
}

TEST(LinuxCodecs, GifFirstFrameAtItsOwnSize)
{
    // A 4 x 3 screen; the first frame is 2 x 2 at (1, 1), interlaced, with colour 0 transparent. As
    // WIC gives it: the frame alone, at its own size.
    std::vector<uint8_t> bytes;
    int code = 0;
    GifFileType* gif = EGifOpen(&bytes,
                                [](GifFileType* f, const GifByteType* b, int n) {
                                    auto* out = static_cast<std::vector<uint8_t>*>(f->UserData);
                                    out->insert(out->end(), b, b + n);
                                    return n;
                                },
                                &code);
    ASSERT_NE(gif, nullptr);
    EGifSetGifVersion(gif, true);
    const GifColorType colours[4] = { { 0, 0, 0 }, { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 } };
    ColorMapObject* map = GifMakeMapObject(4, colours);
    ASSERT_EQ(EGifPutScreenDesc(gif, 4, 3, 2, 0, map), GIF_OK);
    GraphicsControlBlock gcb{};
    gcb.TransparentColor = 0;
    GifByteType extension[4];
    const size_t length = EGifGCBToExtension(&gcb, extension);
    ASSERT_EQ(EGifPutExtension(gif, GRAPHICS_EXT_FUNC_CODE, static_cast<int>(length), extension), GIF_OK);
    ASSERT_EQ(EGifPutImageDesc(gif, 1, 1, 2, 2, true, nullptr), GIF_OK);
    // Interlaced, but two rows come in their own order: row 0 in the first pass, row 1 in the last.
    GifPixelType top[2] = { 1, 0 }, bottom[2] = { 2, 3 };
    ASSERT_EQ(EGifPutLine(gif, top, 2), GIF_OK);
    ASSERT_EQ(EGifPutLine(gif, bottom, 2), GIF_OK);
    ASSERT_EQ(EGifCloseFile(gif, &code), GIF_OK);
    GifFreeMapObject(map);

    Decoded d;
    std::wstring error;
    ASSERT_EQ(DecodeGif(bytes, d, error), S_OK) << Narrow(error);
    ASSERT_EQ(d.image.width, 2u);
    ASSERT_EQ(d.image.height, 2u);
    const auto at = [&](uint32_t x, uint32_t y) { return std::vector<uint8_t>(d.image.Row(y) + x * 4, d.image.Row(y) + x * 4 + 4); };
    EXPECT_EQ(at(0, 0), (std::vector<uint8_t>{ 0, 0, 255, 255 }));     // red
    EXPECT_EQ(at(1, 0), (std::vector<uint8_t>{ 0, 0, 0, 0 }));         // the transparent colour
    EXPECT_EQ(at(0, 1), (std::vector<uint8_t>{ 0, 255, 0, 255 }));     // green
    EXPECT_EQ(at(1, 1), (std::vector<uint8_t>{ 255, 0, 0, 255 }));     // blue

    SurvivesDamage(bytes, [](std::span<const uint8_t> b, Decoded& dd, std::wstring& e) { return DecodeGif(b, dd, e); });
}

TEST(LinuxCodecs, AvifThroughTheSharedCode)
{
    std::wstring error;
    const Image image = Gradient(40, 30, true);
    std::vector<uint8_t> avif;
    AvifOptions options;
    options.quality = 90;
    ASSERT_EQ(EncodeAvif(image, options, avif, error), S_OK) << Narrow(error);
    Image back;
    ASSERT_EQ(DecodeAvif(avif.data(), avif.size(), back, error), S_OK) << Narrow(error);
    ASSERT_EQ(back.width, 40u);
    ASSERT_EQ(back.height, 30u);
    EXPECT_LE(ColourError(image, back), 24);
}

TEST(LinuxCodecs, DecodeFilePicksTheDecoderByExtension)
{
    TempDir dir;
    ASSERT_TRUE(SUCCEEDED(WritePng(dir / L"a.png", 30, 20)));
    formats::Image image;
    ASSERT_TRUE(ReadPixels(dir / L"a.png", image));
    EXPECT_EQ(image.width, 30u);
    EXPECT_EQ(image.bgra[3], 0);                      // the transparent left half
    EXPECT_EQ(image.Row(0)[29 * 4 + 3], 255);

    std::wstring error;
    std::vector<uint8_t> jpeg;
    ASSERT_EQ(EncodeJpeg(Gradient(64, 32, false), 90, 0, 0, jpeg, error), S_OK);
    ASSERT_TRUE(WriteFileBytes(dir / L"b.JPEG", std::span<const uint8_t>(jpeg), WriteMode::New));
    Decoded d;
    ASSERT_EQ(DecodeFile(dir / L"b.JPEG", d, error), S_OK) << Narrow(error);   // the extension in any case
    EXPECT_EQ(d.image.width, 64u);
    // Asked to, a JPEG comes smaller; the callback sees the stored size.
    uint32_t seenW = 0;
    ASSERT_EQ(DecodeFile(dir / L"b.JPEG", d, error,
                         [&](uint32_t w, uint32_t, int, uint32_t& minW, uint32_t& minH) {
                             seenW = w;
                             minW = 16;
                             minH = 8;
                             return true;
                         }),
              S_OK);
    EXPECT_EQ(seenW, 64u);
    EXPECT_EQ(d.image.width, 16u);

    EXPECT_EQ(DecodeFile(dir / L"missing.png", d, error), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    ASSERT_TRUE(WriteFileBytes(dir / L"c.heic", std::string_view("not really"), WriteMode::New));
    EXPECT_EQ(DecodeFile(dir / L"c.heic", d, error), E_NOTIMPL);
    EXPECT_FALSE(error.empty());
    ASSERT_TRUE(WriteFileBytes(dir / L"d.png", std::string_view("not a png at all"), WriteMode::New));
    EXPECT_EQ(DecodeFile(dir / L"d.png", d, error), kBadImage);
}

TEST(LinuxCodecs, SvgTextIsDrawnWithTheSystemsFonts)
{
    // lunasvg draws text only in fonts it has been given: fontconfig finds them (platform/linux/SvgFonts.cpp).
    FcPattern* all = FcPatternCreate();
    FcObjectSet* files = FcObjectSetBuild(FC_FILE, nullptr);
    FcFontSet* fonts = FcFontList(nullptr, all, files);
    const bool any = fonts && fonts->nfont > 0;
    if (fonts)
        FcFontSetDestroy(fonts);
    FcObjectSetDestroy(files);
    FcPatternDestroy(all);
    if (!any)
        GTEST_SKIP() << "no fonts installed";

    const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="60">
        <text x="10" y="45" font-family="Arial" font-size="40" fill="#000">Hello</text></svg>)";
    Image image;
    std::wstring error;
    ASSERT_EQ(RenderSvg(svg.data(), svg.size(), image, error), S_OK) << Narrow(error);
    ASSERT_EQ(image.width, 200u);
    size_t inked = 0;
    for (size_t i = 3; i < image.bgra.size(); i += 4)
        inked += image.bgra[i] > 128;
    EXPECT_GT(inked, 200u);   // the word is there, not an empty picture
}

TEST(LinuxCodecs, ALosslessJpegIsNeverDecodedSmaller)
{
    // TurboJPEG ignores the scaling factor for a lossless JPEG: the picture comes whole, in a buffer
    // its full size.
    std::vector<uint8_t> rgb(256 * 256 * 3, 90);
    tjhandle c = tj3Init(TJINIT_COMPRESS);
    ASSERT_NE(c, nullptr);
    tj3Set(c, TJPARAM_LOSSLESS, 1);
    tj3Set(c, TJPARAM_SUBSAMP, TJSAMP_444);
    unsigned char* jpeg = nullptr;
    size_t size = 0;
    ASSERT_EQ(tj3Compress8(c, rgb.data(), 256, 0, 256, TJPF_RGB, &jpeg, &size), 0) << tj3GetErrorStr(c);
    const std::vector<uint8_t> bytes(jpeg, jpeg + size);
    tj3Free(jpeg);
    tj3Destroy(c);
    Decoded d;
    std::wstring error;
    ASSERT_EQ(DecodeJpeg(bytes, 32, 32, d, error), S_OK) << Narrow(error);
    EXPECT_EQ(d.image.width, 256u);
    EXPECT_EQ(d.image.height, 256u);
    EXPECT_EQ(d.image.bgra.size(), 256u * 256 * 4);
}

TEST(LinuxCodecs, AJpegWithEndlessScansStopsEarly)
{
    // A progressive JPEG whose last scan is repeated 600 times: libjpeg would decode every one.
    std::vector<uint8_t> rgb(64 * 64 * 3, 128);
    tjhandle c = tj3Init(TJINIT_COMPRESS);
    tj3Set(c, TJPARAM_PROGRESSIVE, 1);
    tj3Set(c, TJPARAM_QUALITY, 90);
    tj3Set(c, TJPARAM_SUBSAMP, TJSAMP_420);
    unsigned char* jpeg = nullptr;
    size_t size = 0;
    ASSERT_EQ(tj3Compress8(c, rgb.data(), 64, 0, 64, TJPF_RGB, &jpeg, &size), 0);
    std::vector<uint8_t> bytes(jpeg, jpeg + size);
    tj3Free(jpeg);
    tj3Destroy(c);
    size_t lastScan = 0;
    for (size_t i = 0; i + 1 < bytes.size(); ++i)
        if (bytes[i] == 0xFF && bytes[i + 1] == 0xDA)
            lastScan = i;
    ASSERT_GT(lastScan, 0u);
    const std::vector<uint8_t> scan(bytes.begin() + static_cast<ptrdiff_t>(lastScan), bytes.end() - 2);   // up to EOI
    for (int i = 0; i < 600; ++i)
        bytes.insert(bytes.end() - 2, scan.begin(), scan.end());
    Decoded d;
    std::wstring error;
    EXPECT_EQ(DecodeJpeg(bytes, 0, 0, d, error), kBadImage);
    EXPECT_NE(error.find(L"scans"), std::wstring::npos) << Narrow(error);
}

TEST(LinuxCodecs, ADamagedButReadableJpegIsKept)
{
    std::wstring error;
    std::vector<uint8_t> jpeg;
    ASSERT_EQ(EncodeJpeg(Gradient(64, 48, false), 90, 0, 0, jpeg, error), S_OK);
    jpeg.resize(jpeg.size() - 40);   // cut short: libjpeg warns and fills the rest in grey, as WIC does
    Decoded d;
    ASSERT_EQ(DecodeJpeg(jpeg, 0, 0, d, error), S_OK) << Narrow(error);
    EXPECT_EQ(d.image.width, 64u);
    EXPECT_EQ(d.image.height, 48u);
}

TEST(LinuxCodecs, TinyFilesClaimingHugeSizesAreRefusedFirst)
{
    std::wstring error;
    Decoded d;
    // A JPEG's frame header changed to say 16384 x 16384.
    std::vector<uint8_t> jpeg;
    ASSERT_EQ(EncodeJpeg(Gradient(16, 16, false), 90, 0, 0, jpeg, error), S_OK);
    for (size_t i = 0; i + 8 < jpeg.size(); ++i)
        if (jpeg[i] == 0xFF && jpeg[i + 1] == 0xC0)   // SOF0: length, precision, height, width
        {
            jpeg[i + 5] = 0x40, jpeg[i + 6] = 0x00, jpeg[i + 7] = 0x40, jpeg[i + 8] = 0x00;
            break;
        }
    EXPECT_EQ(DecodeJpeg(jpeg, 0, 0, d, error), kBadImage);
    EXPECT_TRUE(d.image.bgra.empty());
    // A PNG whose header says 16384 x 16384, with a few bytes of pixels.
    std::vector<uint8_t> png;
    ASSERT_EQ(EncodePng(Gradient(16, 16, false), 0, 0, png, error), S_OK);
    png[16] = 0, png[17] = 0, png[18] = 0x40, png[19] = 0;   // width
    png[20] = 0, png[21] = 0, png[22] = 0x40, png[23] = 0;   // height
    const uLong crc = crc32(0, &png[12], 17);
    png[29] = static_cast<uint8_t>(crc >> 24), png[30] = static_cast<uint8_t>(crc >> 16), png[31] = static_cast<uint8_t>(crc >> 8), png[32] = static_cast<uint8_t>(crc);
    EXPECT_EQ(DecodePng(png, d, error), kBadImage);
    EXPECT_EQ(error, L"PNG: the file is too small for the size it claims");
}

TEST(LinuxCodecs, A16BitPngWithoutGammaIsSrgb)
{
    // 2 x 1, 16-bit RGB, every sample 128 * 257, and no gAMA, sRGB or iCCP chunk: WIC reads 128.
    std::vector<uint8_t> raw;
    raw.push_back(0);   // filter: none
    for (int i = 0; i < 6; ++i)
    {
        raw.push_back(0x80);
        raw.push_back(0x80);
    }
    uLongf packedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> packed(packedSize);
    ASSERT_EQ(compress(packed.data(), &packedSize, raw.data(), static_cast<uLong>(raw.size())), Z_OK);
    packed.resize(packedSize);
    std::vector<uint8_t> png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        const auto put32 = [&](uint32_t v) { for (int s = 24; s >= 0; s -= 8) png.push_back(static_cast<uint8_t>(v >> s)); };
        put32(static_cast<uint32_t>(data.size()));
        const size_t start = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), data.begin(), data.end());
        put32(static_cast<uint32_t>(crc32(0, &png[start], static_cast<uInt>(png.size() - start))));
    };
    chunk("IHDR", { 0, 0, 0, 2, 0, 0, 0, 1, 16, 2, 0, 0, 0 });
    chunk("IDAT", packed);
    chunk("IEND", {});
    Decoded d;
    std::wstring error;
    ASSERT_EQ(DecodePng(png, d, error), S_OK) << Narrow(error);
    EXPECT_NEAR(d.image.bgra[0], 128, 1);
    EXPECT_NEAR(d.image.bgra[1], 128, 1);
    EXPECT_NEAR(d.image.bgra[2], 128, 1);
}

TEST(LinuxCodecs, PartlyTransparentTiffColoursComeBackExact)
{
    Image image = Gradient(4, 1, false);
    const uint8_t alphas[] = { 1, 10, 64, 200 };
    for (uint32_t x = 0; x < 4; ++x)
    {
        uint8_t* p = image.Row(0) + x * 4;
        p[0] = 123, p[1] = 77, p[2] = 201, p[3] = alphas[x];
    }
    std::vector<uint8_t> tiff;
    std::wstring error;
    ASSERT_EQ(EncodeTiff(image, 0, 0, tiff, error), S_OK);
    Decoded back;
    ASSERT_EQ(DecodeTiff(tiff, back, error), S_OK) << Narrow(error);
    EXPECT_EQ(back.image.bgra, image.bgra);
}
