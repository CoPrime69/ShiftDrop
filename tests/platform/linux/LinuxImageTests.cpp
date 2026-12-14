// The Linux image pipeline's own pieces (src/platform/linux/ImageCodecs.h): what WIC does on Windows.
#include "platform/linux/ImageCodecs.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>

using namespace sd;
using namespace sd::formats;

namespace
{
    Image Filled(uint32_t w, uint32_t h, uint8_t b, uint8_t g, uint8_t r, uint8_t a = 255)
    {
        Image image;
        image.width = w;
        image.height = h;
        image.bgra.resize(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < image.bgra.size(); i += 4)
        {
            image.bgra[i] = b;
            image.bgra[i + 1] = g;
            image.bgra[i + 2] = r;
            image.bgra[i + 3] = a;
        }
        return image;
    }

    // Each pixel's blue is its x, green its y: where a pixel went is readable afterwards.
    Image Numbered(uint32_t w, uint32_t h)
    {
        Image image = Filled(w, h, 0, 0, 0);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                image.Row(y)[x * 4] = static_cast<uint8_t>(x);
                image.Row(y)[x * 4 + 1] = static_cast<uint8_t>(y);
            }
        return image;
    }

    std::pair<int, int> At(const Image& image, uint32_t x, uint32_t y) { return { image.Row(y)[x * 4], image.Row(y)[x * 4 + 1] }; }

    void Put16(std::vector<uint8_t>& b, size_t at, uint32_t v)
    {
        b[at] = static_cast<uint8_t>(v);
        b[at + 1] = static_cast<uint8_t>(v >> 8);
    }
    void Put32(std::vector<uint8_t>& b, size_t at, uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            b[at + i] = static_cast<uint8_t>(v >> (8 * i));
    }

    // A BMP with a BITMAPINFOHEADER (40 bytes), `extra` bytes after it (masks, palette), then pixels.
    std::vector<uint8_t> BmpFile(int32_t w, int32_t h, uint16_t bpp, uint32_t compression, const std::vector<uint8_t>& extra,
                                 const std::vector<uint8_t>& pixels)
    {
        std::vector<uint8_t> b(54 + extra.size() + pixels.size());
        b[0] = 'B';
        b[1] = 'M';
        Put32(b, 2, static_cast<uint32_t>(b.size()));
        Put32(b, 10, static_cast<uint32_t>(54 + extra.size()));
        Put32(b, 14, 40);
        Put32(b, 18, static_cast<uint32_t>(w));
        Put32(b, 22, static_cast<uint32_t>(h));
        Put16(b, 26, 1);
        Put16(b, 28, bpp);
        Put32(b, 30, compression);
        std::copy(extra.begin(), extra.end(), b.begin() + 54);
        std::copy(pixels.begin(), pixels.end(), b.begin() + 54 + static_cast<ptrdiff_t>(extra.size()));
        return b;
    }
}

TEST(LinuxImage, BmpRoundTrip)
{
    const Image image = Numbered(5, 3);   // 15 bytes a row: padded to 16 in the file
    std::vector<uint8_t> bytes;
    std::wstring error;
    ASSERT_EQ(EncodeBmp(image, 300, 150, bytes, error), S_OK);
    EXPECT_EQ(bytes.size(), 54u + 16 * 3);
    Decoded back;
    ASSERT_EQ(DecodeBmp(bytes, back, error), S_OK) << error;
    EXPECT_EQ(back.image.width, 5u);
    EXPECT_EQ(back.image.height, 3u);
    EXPECT_EQ(back.image.bgra, image.bgra);
    EXPECT_EQ(back.dpiX, 300);
    EXPECT_EQ(back.dpiY, 150);
}

TEST(LinuxImage, BmpKinds)
{
    std::wstring error;
    // 8 bits with a palette, bottom-up: the first row in the file is the bottom one.
    {
        const std::vector<uint8_t> palette = { 255, 0, 0, 0, 0, 0, 255, 0 };   // blue, red
        const std::vector<uint8_t> pixels = { 0, 1, 0, 0, 1, 0, 0, 0 };          // rows of 2, padded to 4
        Decoded d;
        ASSERT_EQ(DecodeBmp(BmpFile(2, 2, 8, 0, palette, pixels), d, error), S_OK) << error;
        EXPECT_EQ(d.image.Row(1)[0], 255);   // bottom left: blue
        EXPECT_EQ(d.image.Row(1)[4 + 2], 255);   // bottom right: red
        EXPECT_EQ(d.image.Row(0)[2], 255);   // top left: red
    }
    // 32 bits with an alpha mask, top-down.
    {
        std::vector<uint8_t> masks(16);
        Put32(masks, 0, 0x00FF0000);
        Put32(masks, 4, 0x0000FF00);
        Put32(masks, 8, 0x000000FF);
        Put32(masks, 12, 0xFF000000);
        const std::vector<uint8_t> pixels = { 10, 20, 30, 128 };
        Decoded d;
        ASSERT_EQ(DecodeBmp(BmpFile(1, -1, 32, 6, masks, pixels), d, error), S_OK) << error;
        EXPECT_EQ(d.image.bgra, (std::vector<uint8_t>{ 10, 20, 30, 128 }));
    }
    // 16 bits, 5-6-5.
    {
        std::vector<uint8_t> masks(12);
        Put32(masks, 0, 0xF800);
        Put32(masks, 4, 0x07E0);
        Put32(masks, 8, 0x001F);
        const std::vector<uint8_t> pixels = { 0x00, 0xF8, 0, 0 };   // pure red, padded to 4
        Decoded d;
        ASSERT_EQ(DecodeBmp(BmpFile(1, 1, 16, 3, masks, pixels), d, error), S_OK) << error;
        EXPECT_EQ(d.image.bgra, (std::vector<uint8_t>{ 0, 0, 255, 255 }));
    }
    // RLE8: a run of 3, end of picture.
    {
        const std::vector<uint8_t> palette = { 0, 0, 0, 0, 0, 255, 0, 0 };   // black, green
        const std::vector<uint8_t> pixels = { 3, 1, 0, 1 };
        Decoded d;
        ASSERT_EQ(DecodeBmp(BmpFile(3, 1, 8, 1, palette, pixels), d, error), S_OK) << error;
        EXPECT_EQ(d.image.Row(0)[4 * 2 + 1], 255);
    }
}

TEST(LinuxImage, BrokenBmpsFailCleanly)
{
    std::wstring error;
    Decoded d;
    const auto good = BmpFile(4, 4, 24, 0, {}, std::vector<uint8_t>(48, 7));
    for (size_t cut = 0; cut < good.size(); ++cut)
        EXPECT_NE(DecodeBmp(std::span(good.data(), cut), d, error), S_OK) << cut;
    auto huge = good;
    Put32(huge, 18, 1u << 20);
    Put32(huge, 22, 1u << 20);
    EXPECT_EQ(DecodeBmp(huge, d, error), kBadImage);
    // Random bytes after a valid start: never a crash (the sanitizer builds run this too).
    std::mt19937 random(1);
    for (int i = 0; i < 2000; ++i)
    {
        auto bytes = good;
        for (int k = 0; k < 6; ++k)
            bytes[random() % bytes.size()] = static_cast<uint8_t>(random());
        bytes[0] = 'B';
        bytes[1] = 'M';
        DecodeBmp(bytes, d, error);
    }
}

TEST(LinuxImage, ResizeKeepsFlatColoursAndSizes)
{
    const Image grey = Filled(301, 199, 90, 120, 200);
    const Image small = Resize(grey, 100, 66);
    ASSERT_EQ(small.width, 100u);
    ASSERT_EQ(small.height, 66u);
    for (size_t i = 0; i < small.bgra.size(); i += 4)
    {
        ASSERT_NEAR(small.bgra[i], 90, 1);
        ASSERT_NEAR(small.bgra[i + 1], 120, 1);
        ASSERT_NEAR(small.bgra[i + 2], 200, 1);
        ASSERT_EQ(small.bgra[i + 3], 255);
    }
    const Image one = Resize(grey, 1, 1);
    EXPECT_NEAR(one.bgra[0], 90, 1);

    // A fine checkerboard shrunk a lot averages out to grey, as every source pixel counts.
    Image checks = Filled(256, 256, 0, 0, 0);
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x)
            if ((x + y) % 2)
                std::memset(checks.Row(y) + x * 4, 255, 3);
    const Image avg = Resize(checks, 16, 16);
    for (size_t i = 0; i < avg.bgra.size(); i += 4)
        ASSERT_NEAR(avg.bgra[i], 128, 3);
}

TEST(LinuxImage, ResizeDoesNotBleedTransparentColour)
{
    // Left half: invisible green. Right half: opaque red. No green may show on the edge.
    Image image = Filled(64, 8, 0, 255, 0, 0);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 32; x < 64; ++x)
        {
            uint8_t* p = image.Row(y) + x * 4;
            p[0] = 0;
            p[1] = 0;
            p[2] = 255;
            p[3] = 255;
        }
    const Image out = Resize(image, 20, 3);
    for (size_t i = 0; i < out.bgra.size(); i += 4)
    {
        if (out.bgra[i + 3] > 0)
        {
            ASSERT_LE(out.bgra[i + 1], 2) << "green at pixel " << i / 4;
        }
    }
}

TEST(LinuxImage, OrientationTurnsUpright)
{
    // 3 wide, 2 high. Orientation 6: stored a quarter turn anti-clockwise, so turned clockwise to show.
    Image image = Numbered(3, 2);
    MakeUpright(image, 6);
    ASSERT_EQ(image.width, 2u);
    ASSERT_EQ(image.height, 3u);
    EXPECT_EQ(At(image, 1, 0), (std::pair{ 0, 0 }));   // the stored top-left is now top-right
    EXPECT_EQ(At(image, 0, 2), (std::pair{ 2, 1 }));   // the stored bottom-right is now bottom-left
    // 8: the other way.
    image = Numbered(3, 2);
    MakeUpright(image, 8);
    EXPECT_EQ(At(image, 0, 2), (std::pair{ 0, 0 }));
    // 5: transposed (x and y swap).
    image = Numbered(3, 2);
    MakeUpright(image, 5);
    for (uint32_t y = 0; y < 3; ++y)
        for (uint32_t x = 0; x < 2; ++x)
            EXPECT_EQ(At(image, x, y), (std::pair{ static_cast<int>(y), static_cast<int>(x) }));
    // 2: mirrored left to right.
    image = Numbered(3, 2);
    MakeUpright(image, 2);
    EXPECT_EQ(At(image, 0, 0), (std::pair{ 2, 0 }));
    // 3: upside down.
    image = Numbered(3, 2);
    MakeUpright(image, 3);
    EXPECT_EQ(At(image, 0, 0), (std::pair{ 2, 1 }));
    // 4: mirrored top to bottom.
    image = Numbered(3, 2);
    MakeUpright(image, 4);
    EXPECT_EQ(At(image, 0, 0), (std::pair{ 0, 1 }));
    // 7: transverse (the other diagonal).
    image = Numbered(3, 2);
    MakeUpright(image, 7);
    ASSERT_EQ(image.width, 2u);
    for (uint32_t y = 0; y < 3; ++y)
        for (uint32_t x = 0; x < 2; ++x)
            EXPECT_EQ(At(image, x, y), (std::pair{ static_cast<int>(2 - y), static_cast<int>(1 - x) }));

    // The orientation tag in a little-endian TIFF structure: one IFD entry, 0x0112 SHORT 1 = 6.
    const std::vector<uint8_t> tiff = { 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0 };
    EXPECT_EQ(OrientationOfExif(tiff), 6);
    EXPECT_EQ(OrientationOfExif(std::span(tiff.data(), 8)), 1);
}
