#include "AppCore.h"
#include "FormatText.h"
#include "TestUtil.h"
#include "Utf.h"

#include <algorithm>

using namespace sd;
using namespace sd::test;

// What goes on the wheel for the files in hand (AppCore.h), the same on every platform. Feature modules
// add slices of their own on Windows, so these look for the slices they mean rather than count them.
namespace
{
    struct Core : AppCore
    {
        // `ffmpeg`: where the media engine is; by default there is none.
        explicit Core(const TempDir& dir, const std::wstring& ffmpeg = {})
        {
            m_recipes.Load(m_registry, dir / L"recipes");
            m_codecs = std::make_shared<const ImageCodecs>();
            m_media = std::make_shared<const FfmpegEngine>(ffmpeg);
            m_runner = std::make_unique<PipelineRunner>(m_codecs, nullptr, m_media);
        }
        using AppCore::BuildRings;
        using AppCore::ContentFor;
        using AppCore::m_features;
        using AppCore::m_settings;
        using AppCore::SectionAt;
        using AppCore::SectionIndex;
        using AppCore::SectionKeys;
    };

    const WheelSlice* Find(const WheelContent& content, std::wstring_view id)
    {
        const auto it = std::find_if(content.slices.begin(), content.slices.end(), [&](const WheelSlice& s) { return s.actionId == id; });
        return it == content.slices.end() ? nullptr : &*it;
    }

    bool AnyEnabled(const WheelContent& content)
    {
        return std::any_of(content.slices.begin(), content.slices.end(), [](const WheelSlice& s) { return s.enabled; });
    }

    std::vector<std::wstring> Titles(const std::vector<WheelRing>& rings)
    {
        std::vector<std::wstring> titles;
        for (const auto& r : rings)
            titles.push_back(r.title);
        return titles;
    }
}

TEST(AppCore, APhotoGetsThePictureFormats)
{
    TempDir dir;
    const Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto content = core.ContentFor({ png }, Ring::Convert);
    EXPECT_EQ(content.centerText, L"1 file");
    EXPECT_FALSE(content.explains);

    const auto* jpg = Find(content, L"to-jpg");
    ASSERT_NE(jpg, nullptr);
    EXPECT_TRUE(jpg->enabled);
    EXPECT_EQ(jpg->label, L"JPG");
    EXPECT_EQ(jpg->detail, L"JPEG, quality 92");
    EXPECT_EQ(jpg->icon, 0) << "a format is its name alone";
    // To PNG on a PNG would do nothing: there, but not to be dropped on.
    const auto* same = Find(content, L"to-png");
    ASSERT_NE(same, nullptr);
    EXPECT_FALSE(same->enabled);
    EXPECT_EQ(Find(content, L"to-mp4"), nullptr) << "video formats are for videos";
    EXPECT_EQ(Find(content, L"rotate-right"), nullptr) << "that is on Tools";

    // With a JPG beside it there is something to do.
    const auto other = dir / L"other.jpg";
    WriteText(other, "x");
    const auto two = core.ContentFor({ png, other }, Ring::Convert);
    EXPECT_EQ(two.centerText, L"2 files");
    ASSERT_NE(Find(two, L"to-png"), nullptr);
    EXPECT_TRUE(Find(two, L"to-png")->enabled);
}

TEST(AppCore, ToolsHaveTheirIcons)
{
    TempDir dir;
    const Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    const auto content = core.ContentFor({ png }, Ring::Tools);
    const auto* right = Find(content, L"rotate-right");
    const auto* left = Find(content, L"rotate-left");
    ASSERT_NE(right, nullptr);
    ASSERT_NE(left, nullptr);
    EXPECT_NE(right->icon, 0);
    EXPECT_EQ(left->icon, right->icon);
    EXPECT_FALSE(right->mirrorIcon);
    EXPECT_TRUE(left->mirrorIcon) << "the same glyph the other way round";
}

TEST(AppCore, WhatSettingsTurnedOffIsNotThere)
{
    TempDir dir;
    Core core(dir);
    const auto png = dir / L"photo.png";
    ASSERT_TRUE(SUCCEEDED(WritePng(png, 8, 8)));
    ASSERT_NE(Find(core.ContentFor({ png }, Ring::Convert), L"to-tiff"), nullptr);
    core.m_features.off.insert("to-tiff");
    const auto content = core.ContentFor({ png }, Ring::Convert);
    EXPECT_EQ(Find(content, L"to-tiff"), nullptr);
    EXPECT_NE(Find(content, L"to-jpg"), nullptr);
}

TEST(AppCore, TheSectionsThatAreOnInOrder)
{
    TempDir dir;
    Core core(dir);
    core.m_settings.keys = { VK_SHIFT, 0, 0, VK_CONTROL };
    core.m_settings.keyNames = { L"Shift", L"off", L"off", L"Ctrl" };
    auto rings = core.BuildRings();
    EXPECT_EQ(Titles(rings), (std::vector<std::wstring>{ L"Convert", L"Tools", L"Reduce size", L"File actions" }));
    EXPECT_EQ(rings[0].key, L"Shift");
    EXPECT_EQ(rings[1].key, L"") << "no key opens it";
    EXPECT_EQ(rings[3].key, L"Ctrl");
    EXPECT_TRUE(rings[0].fallThrough);
    EXPECT_FALSE(rings[3].fallThrough);

    // Tools off: the rest move up, each with its own key.
    core.m_features.sections[static_cast<size_t>(Ring::Tools)] = false;
    rings = core.BuildRings();
    EXPECT_EQ(Titles(rings), (std::vector<std::wstring>{ L"Convert", L"Reduce size", L"File actions" }));
    EXPECT_EQ(core.SectionAt(1), Ring::Reduce);
    EXPECT_EQ(core.SectionIndex(Ring::Files), 2);
    EXPECT_EQ(core.SectionIndex(Ring::Tools), -1);
    EXPECT_EQ(core.SectionKeys(), (std::array<UINT, kRingCount>{ VK_SHIFT, 0, VK_CONTROL, 0 }));
    // Out of range is Convert, never past the end.
    EXPECT_EQ(core.SectionAt(-1), Ring::Convert);
    EXPECT_EQ(core.SectionAt(9), Ring::Convert);
}

TEST(AppCore, AVideoWithNoMediaEngineSaysSo)
{
    TempDir dir;
    const Core core(dir);
    const auto video = dir / L"clip.mov";
    WriteText(video, "x");
    const auto content = core.ContentFor({ video }, Ring::Convert);
    ASSERT_NE(Find(content, L"to-mp4"), nullptr) << "its formats are shown";
    EXPECT_FALSE(AnyEnabled(content));
    EXPECT_EQ(content.centerText, L"Media engine missing");
    EXPECT_TRUE(content.explains) << "the wheel opens, so the reason is seen";
    EXPECT_EQ(Find(content, L"to-jpg"), nullptr);
}

TEST(AppCore, FilesNothingOnTheWheelIsFor)
{
    TempDir dir;
    const Core core(dir);
    const auto a = dir / L"a.nothing", b = dir / L"b.nothing", photo = dir / L"photo.png";
    WriteText(a, "x");
    WriteText(b, "x");
    ASSERT_TRUE(SUCCEEDED(WritePng(photo, 8, 8)));
    // Every slice, dimmed, so the wheel still says what it does.
    const auto one = core.ContentFor({ a }, Ring::Convert);
    EXPECT_NE(Find(one, L"to-jpg"), nullptr);
    EXPECT_FALSE(AnyEnabled(one));
    EXPECT_FALSE(one.explains);
    EXPECT_EQ(one.centerText, L"Not an image");
    EXPECT_EQ(core.ContentFor({ a, b }, Ring::Convert).centerText, L"Not all images");
    // One of them is a photo: the photo's slices, dimmed, as they can't take both.
    const auto mixed = core.ContentFor({ photo, a }, Ring::Convert);
    EXPECT_NE(Find(mixed, L"to-jpg"), nullptr);
    EXPECT_FALSE(AnyEnabled(mixed));
    EXPECT_EQ(mixed.centerText, L"Not all images");
}

TEST(AppCore, ReduceSizeSaysHowBigAndHowBigAfter)
{
    TempDir dir;
    const Core core(dir);
    const auto a = dir / L"a.jpg", b = dir / L"b.jpg";
    WriteText(a, std::string(600'000, 'x'));
    WriteText(b, std::string(400'000, 'x'));
    const auto content = core.ContentFor({ a, b }, Ring::Reduce);
    EXPECT_EQ(content.centerText, SizeText(1'000'000));
    ASSERT_FALSE(content.slices.empty());
    size_t withSize = 0;
    for (const auto& s : content.slices)
        if (!s.headline.empty())
        {
            ++withSize;
            EXPECT_EQ(s.headline.substr(0, 2), L"≈ ") << Narrow(s.headline);
            EXPECT_EQ(s.detail, L"was " + SizeText(1'000'000));
        }
    EXPECT_GT(withSize, 0u);
    const auto half = std::find_if(content.slices.begin(), content.slices.end(), [](const WheelSlice& s) { return s.headline == L"≈ " + SizeText(500'000); });
    EXPECT_NE(half, content.slices.end()) << "one of them halves it";
}

TEST(AppCore, AFolderHasNoSizeOfItsOwn)
{
    TempDir dir;
    const Core core(dir);
    const auto folder = dir / L"folder";
    std::filesystem::create_directories(std::filesystem::path(folder));
    EXPECT_EQ(core.ContentFor({ folder }, Ring::Files).centerText, L"1 file");
    const auto photo = dir / L"a.jpg";
    WriteText(photo, std::string(1000, 'x'));
    const auto content = core.ContentFor({ photo, folder }, Ring::Reduce);
    ASSERT_FALSE(content.slices.empty());
    EXPECT_EQ(content.slices[0].detail, L"was " + SizeText(1000)) << "only the photo is counted";
}
