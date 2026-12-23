#include "TestUtil.h"
#include "Utf.h"
#include "platform/linux/ImageCodecs.h"
#include "platform/linux/Thumbnail.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <sys/stat.h>

// What the Float shelf shows of a file (platform/linux/Thumbnail.h).
using namespace sd;
using namespace sd::test;

namespace
{
    // `w` x `h` of one colour, see-through as `alpha` says.
    void WritePicture(const std::wstring& path, uint32_t w, uint32_t h, uint8_t alpha = 255)
    {
        formats::Image image;
        image.width = w;
        image.height = h;
        for (uint32_t i = 0; i < w * h; ++i)
            image.bgra.insert(image.bgra.end(), { 40, 100, 200, alpha });
        std::vector<uint8_t> png;
        std::wstring error;
        ASSERT_EQ(formats::EncodePng(image, 0, 0, png, error), S_OK) << Narrow(error);
        WriteText(path, std::string(png.begin(), png.end()));
    }
}

TEST(LinuxThumbnail, APictureIsShrunkAndKeepsItsShape)
{
    TempDir dir;
    WritePicture(dir / L"wide.png", 400, 100);
    const auto wide = platform::Thumbnail(dir / L"wide.png", 80);
    EXPECT_EQ(wide.w, 80u);
    EXPECT_EQ(wide.h, 20u);
    ASSERT_EQ(wide.px.size(), 1600u);
    EXPECT_EQ(wide.px[800], 0xFFC86428u);   // ARGB: the colour it was
    // One that is small already stays as it is, and colours are premultiplied.
    WritePicture(dir / L"small.png", 10, 30, 128);
    const auto small = platform::Thumbnail(dir / L"small.png", 80);
    EXPECT_EQ(small.w, 10u);
    EXPECT_EQ(small.h, 30u);
    EXPECT_EQ(small.px[0], 0x80643214u);
}

TEST(LinuxThumbnail, OtherFilesHaveNone)
{
    TempDir dir;
    WriteText(dir / L"notes.txt", "words");
    WriteText(dir / L"broken.png", "not a picture");
    EXPECT_TRUE(platform::Thumbnail(dir / L"notes.txt", 80).px.empty());
    EXPECT_TRUE(platform::Thumbnail(dir / L"broken.png", 80).px.empty());
    EXPECT_TRUE(platform::Thumbnail(dir / L"not there.png", 80).px.empty());
    EXPECT_TRUE(platform::Thumbnail(dir.path().wstring(), 80).px.empty());
}

// A file manager's thumbnail, of a file the app has no reader for.
TEST(LinuxThumbnail, TheDesktopsOwnIsUsedWhileItIsUpToDate)
{
    TempDir dir;
    const auto video = dir / L"clip.mkv";
    WriteText(video, "not really");
    struct stat info{};
    ASSERT_EQ(stat(Narrow(video).c_str(), &info), 0);
    GFile* file = g_file_new_for_path(Narrow(video).c_str());
    gchar* uri = g_file_get_uri(file);
    gchar* sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
    const auto folder = std::filesystem::path(g_get_user_cache_dir()) / "thumbnails" / "normal";
    ASSERT_NE(folder.string().find("/tmp"), std::string::npos) << "not the throwaway home: " << folder;
    std::filesystem::create_directories(folder);
    const auto thumbnail = (folder / (std::string(sum) + ".png")).string();
    GdkPixbuf* picture = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 128, 72);
    gdk_pixbuf_fill(picture, 0x2080C0FF);
    const auto save = [&](long long changed) {
        GError* error = nullptr;
        gdk_pixbuf_save(picture, thumbnail.c_str(), "png", &error, "tEXt::Thumb::URI", uri, "tEXt::Thumb::MTime", std::to_string(changed).c_str(), nullptr);
        EXPECT_EQ(error, nullptr) << (error ? error->message : "");
        g_clear_error(&error);
    };
    save(info.st_mtime);
    const auto pixels = platform::Thumbnail(video, 64);
    EXPECT_EQ(pixels.w, 64u);
    EXPECT_EQ(pixels.h, 36u);
    ASSERT_FALSE(pixels.px.empty());
    EXPECT_EQ(pixels.px[0], 0xFF2080C0u);
    save(info.st_mtime - 60);   // of an older version of the file
    EXPECT_TRUE(platform::Thumbnail(video, 64).px.empty());
    std::filesystem::remove(thumbnail);
    g_object_unref(picture);
    g_free(sum);
    g_free(uri);
    g_object_unref(file);
}

TEST(LinuxThumbnail, APictureForTheClipboard)
{
    TempDir dir;
    WritePicture(dir / L"a.png", 60, 40);
    std::wstring error;
    const auto png = platform::PngOfPicture(dir / L"a.png", error);
    formats::Decoded back;
    ASSERT_EQ(formats::DecodePng(png, back, error), S_OK) << Narrow(error);
    EXPECT_EQ(back.image.width, 60u);
    EXPECT_EQ(back.image.height, 40u);
    EXPECT_TRUE(platform::PngOfPicture(dir / L"not there.png", error).empty());
    EXPECT_FALSE(error.empty());
}
