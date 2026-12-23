// The inspector's fields on Linux (platform/linux/MetadataReader.cpp): the file's facts, its type as the
// desktop names it, and a photo's EXIF and GPS under the same groups and names as on Windows.
#include "TestUtil.h"
#include "Utf.h"
#include "inspect/MetadataReader.h"
#include "platform/linux/ImageCodecs.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace sd;
using namespace sd::inspect;
using namespace sd::test;

namespace
{
    const Field* Find(const std::vector<Field>& fields, std::wstring_view group, std::wstring_view name)
    {
        const auto it = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return f.group == group && f.name == name; });
        return it == fields.end() ? nullptr : &*it;
    }
}

TEST(LinuxInspect, AFilesFactsAndAPhotosFields)
{
    TempDir dir;
    // A JPEG turned a quarter by EXIF, 40 x 20 as stored.
    formats::Image image{ 40, 20, std::vector<uint8_t>(40 * 20 * 4, 255) };
    std::vector<uint8_t> jpeg;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(formats::EncodeJpeg(image, 90, 300, 300, jpeg, error)));
    const auto path = dir / L"photo.jpg";
    WriteText(path, std::string(reinterpret_cast<const char*>(WithOrientation(jpeg, 6).data()), WithOrientation(jpeg, 6).size()));

    const auto file = FileFields(path, &error);
    ASSERT_NE(Find(file, L"File", L"Name"), nullptr);
    EXPECT_EQ(Find(file, L"File", L"Name")->value, L"photo.jpg");
    ASSERT_NE(Find(file, L"File", L"Size"), nullptr);
    EXPECT_NE(Find(file, L"File", L"Modified"), nullptr);
    EXPECT_EQ(Find(file, L"File", L"Attributes")->value, L"Normal");
    EXPECT_TRUE(FileFields(dir / L"missing.jpg", &error).empty());
    EXPECT_TRUE(error.starts_with(L"Could not read the file")) << Narrow(error);

    const auto picture = ImageFields(path);
    ASSERT_NE(Find(picture, L"Image", L"Dimensions"), nullptr);
    EXPECT_EQ(Find(picture, L"Image", L"Dimensions")->value, L"40 \u00D7 20 pixels");   // as stored, as WIC says it
    EXPECT_EQ(Find(picture, L"Image", L"Resolution")->value, L"300 DPI");
    ASSERT_NE(Find(picture, L"EXIF", L"Orientation"), nullptr) << "the EXIF block, under the names Windows' inspector uses";

    // ReadMetadata puts it together, and a picture has its type.
    const auto all = ReadMetadata(path, nullptr, {});
    EXPECT_TRUE(all.error.empty());
    EXPECT_NE(Find(all.fields, L"File", L"Type"), nullptr);
    EXPECT_NE(Find(all.fields, L"Image", L"Dimensions"), nullptr);
}
