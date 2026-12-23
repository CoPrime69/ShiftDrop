// canvas::Raster on Linux (platform/linux/Raster.cpp): pictures as the editors open them, upright and
// fitted, and the edited copies they write, which carry only the pixels and the resolution.
#include "TestUtil.h"
#include "Utf.h"
#include "canvas/Raster.h"
#include "platform/linux/ImageCodecs.h"

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::test;

namespace
{
    // A 40 x 20 JPEG at 300 dpi: the left half dark, the right half light.
    std::vector<uint8_t> HalfAndHalf()
    {
        formats::Image image;
        image.width = 40;
        image.height = 20;
        image.bgra.resize(40 * 20 * 4);
        for (uint32_t y = 0; y < 20; ++y)
            for (uint32_t x = 0; x < 40; ++x)
            {
                uint8_t* p = image.Row(y) + x * 4;
                p[0] = p[1] = p[2] = x < 20 ? 30 : 220;
                p[3] = 255;
            }
        std::vector<uint8_t> jpeg;
        std::wstring error;
        EXPECT_TRUE(SUCCEEDED(formats::EncodeJpeg(image, 95, 300, 300, jpeg, error))) << Narrow(error);
        return jpeg;
    }

    std::wstring Write(const TempDir& dir, const std::wstring& name, const std::vector<uint8_t>& bytes)
    {
        const auto path = dir / name;
        EXPECT_TRUE(WriteFileBytes(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), WriteMode::New));
        return path;
    }
}

TEST(LinuxRaster, OpensUprightAtItsResolution)
{
    TempDir dir;
    // EXIF says turn it a quarter clockwise: 40 x 20 stored, 20 x 40 shown, the dark half on top.
    const auto path = Write(dir, L"turned.jpg", WithOrientation(HalfAndHalf(), 6));
    canvas::Raster r;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(canvas::LoadRaster(path, r, error))) << Narrow(error);
    EXPECT_EQ(r.width, 20u);
    EXPECT_EQ(r.height, 40u);
    EXPECT_LT(r.At(10, 5)[0], 80);
    EXPECT_GT(r.At(10, 35)[0], 170);
    EXPECT_NEAR(r.dpiX, 300, 0.5);
    EXPECT_NEAR(r.dpiY, 300, 0.5);
}

TEST(LinuxRaster, FitsAPreviewAndRefusesTooManyPixels)
{
    TempDir dir;
    const auto path = Write(dir, L"turned.jpg", WithOrientation(HalfAndHalf(), 6));
    canvas::Raster r;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(canvas::LoadRaster(path, r, error, 10))) << Narrow(error);
    EXPECT_EQ(r.width, 5u);   // the longer side is 10, still upright
    EXPECT_EQ(r.height, 10u);

    canvas::Raster big;
    EXPECT_EQ(canvas::LoadRaster(path, big, error, 0, 100), HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
    EXPECT_TRUE(error.starts_with(L"decode: ")) << Narrow(error);
    EXPECT_TRUE(big.Empty());

    EXPECT_TRUE(FAILED(canvas::LoadRaster(dir / L"missing.png", big, error)));
    EXPECT_FALSE(error.empty());
}

TEST(LinuxRaster, APreviewIsResizedToFit)
{
    // A PNG has no smaller decode: the resampler fits it.
    TempDir dir;
    formats::Image image{ 400, 100, std::vector<uint8_t>(400 * 100 * 4, 200) };
    std::vector<uint8_t> png;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(formats::EncodePng(image, 0, 0, png, error)));
    const auto path = Write(dir, L"wide.png", png);
    canvas::Raster r;
    ASSERT_TRUE(SUCCEEDED(canvas::LoadRaster(path, r, error, 40))) << Narrow(error);
    EXPECT_EQ(r.width, 40u);
    EXPECT_EQ(r.height, 10u);
    // A failed load leaves nothing of the last picture.
    EXPECT_TRUE(FAILED(canvas::LoadRaster(dir / L"missing.png", r, error)));
    EXPECT_TRUE(r.Empty());
}

TEST(LinuxRaster, EditedCopiesHoldOnlyThePixels)
{
    TempDir dir;
    const auto source = Write(dir, L"photo.jpg", WithOrientation(HalfAndHalf(), 6));
    canvas::Raster r;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(canvas::LoadRaster(source, r, error))) << Narrow(error);

    // A JPEG stays a JPEG: upright now, so with no EXIF block at all, and still at 300 dpi.
    const auto target = dir / L"staging.jpg";
    WriteText(target, "");
    const ImageFormatInfo* format = nullptr;
    ASSERT_TRUE(SUCCEEDED(canvas::SaveEdited(r, source, target, error, &format))) << Narrow(error);
    EXPECT_STREQ(format->id, "jpg");
    const auto bytes = ReadAll(target);
    EXPECT_EQ(bytes.find("Exif"), std::string::npos);
    formats::Decoded back;
    ASSERT_TRUE(SUCCEEDED(formats::DecodeFile(target, back, error))) << Narrow(error);
    EXPECT_EQ(back.image.width, 20u);
    EXPECT_EQ(back.orientation, 1);
    EXPECT_NEAR(back.dpiX, 300, 0.5);

    // PNG keeps transparency exactly; a JPEG of it is flattened on white.
    canvas::Raster clear;
    ASSERT_TRUE(clear.Allocate(4, 4));
    for (size_t i = 0; i < clear.px.size(); i += 4)
        clear.px[i + 2] = 255, clear.px[i + 3] = (i / 4) % 2 ? 0 : 255;   // red, every other one transparent
    std::vector<uint8_t> png, jpg;
    ASSERT_TRUE(SUCCEEDED(canvas::EncodeRaster(clear, *FindImageFormat("png"), 100, png, error))) << Narrow(error);
    ASSERT_TRUE(SUCCEEDED(formats::DecodePng(png, back, error)));
    EXPECT_EQ(back.image.bgra, clear.px);
    ASSERT_TRUE(SUCCEEDED(canvas::EncodeRaster(clear, *FindImageFormat("jpg"), 92, jpg, error))) << Narrow(error);
    ASSERT_TRUE(SUCCEEDED(formats::DecodeJpeg(jpg, 0, 0, back, error)));
    EXPECT_GT(back.image.bgra[4 * 1 + 1], 150);   // the transparent pixel: white, not black
}

TEST(LinuxRaster, TheFormatOfAnEditedCopy)
{
    EXPECT_STREQ(canvas::EditedFormatFor(L".png").id, "png");
    EXPECT_STREQ(canvas::EditedFormatFor(L".webp").id, "webp");
    EXPECT_STREQ(canvas::EditedFormatFor(L".cr2").id, "jpg");   // a camera's raw file
    EXPECT_STREQ(canvas::EditedFormatFor(L".gif").id, "png");
    EXPECT_EQ(canvas::EditedQuality(*FindImageFormat("jpg")), 92);
}
