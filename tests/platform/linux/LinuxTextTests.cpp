// Linux's side of the text seams: the code pages as Microsoft's tables have them, file: URLs, and
// pictures in memory told by their first bytes.
#include "TestUtil.h"
#include "platform/CodePages.h"
#include "platform/FileNames.h"
#include "platform/linux/ImageCodecs.h"

#include <gtest/gtest.h>

using namespace sd;

TEST(LinuxText, CodePagesAsMicrosoftsTables)
{
    wchar_t c = 0;
    // Windows-1252 (bestfit1252.txt): every byte has a character, its five gaps their C1 codes.
    for (const char gap : { '\x81', '\x8D', '\x8F', '\x90', '\x9D' })
    {
        ASSERT_TRUE(platform::CodePageChar(1252, gap, c));
        EXPECT_EQ(c, static_cast<wchar_t>(static_cast<uint8_t>(gap)));
    }
    EXPECT_EQ(platform::FromAnsiCodePage("\x80\x81\x9F\xFF"), std::wstring(L"\u20AC\u0081\u0178\u00FF"));
    // Mac Roman, code page 10000 (MICSFT/MAC/ROMAN.TXT): the Ohm sign, the currency sign, no Apple logo.
    ASSERT_TRUE(platform::CodePageChar(10000, '\xBD', c));
    EXPECT_EQ(c, L'\u2126');
    ASSERT_TRUE(platform::CodePageChar(10000, '\xDB', c));
    EXPECT_EQ(c, L'\u00A4');
    EXPECT_FALSE(platform::CodePageChar(10000, '\xF0', c));
    // The first PCs' (437), which names in old ZIPs are in.
    const std::pair<char, wchar_t> dos[] = { { 'A', L'A' }, { '\x81', L'\u00fc' }, { '\xe1', L'\u00df' }, { '\xc4', L'\u2500' }, { '\xff', L'\u00a0' } };
    for (const auto& [byte, is] : dos)
    {
        ASSERT_TRUE(platform::CodePageChar(437, byte, c));
        EXPECT_EQ(c, is);
    }
    EXPECT_FALSE(platform::CodePageChar(850, 'A', c));   // a code page Linux doesn't know
}

TEST(LinuxText, FileUrlsNameLocalFilesOnly)
{
    std::wstring path;
    ASSERT_TRUE(platform::PathFromFileUrl(L"file:///home/me/a%20b.png", path));
    EXPECT_EQ(path, L"/home/me/a b.png");
    ASSERT_TRUE(platform::PathFromFileUrl(L"file://localhost/home/me/c.png", path));
    EXPECT_EQ(path, L"/home/me/c.png");
    EXPECT_FALSE(platform::PathFromFileUrl(L"file://server/share/a.png", path));   // a network share
    EXPECT_FALSE(platform::PathFromFileUrl(L"https://example.org/a.png", path));
}

TEST(LinuxText, PicturesInMemoryByTheirFirstBytes)
{
    formats::Decoded out;
    std::wstring error;
    // "MM" alone is not a TIFF: big-endian TIFF is "MM", 0, 42.
    const std::string mm = "MM is not a picture";
    EXPECT_EQ(formats::DecodeBytes({ reinterpret_cast<const uint8_t*>(mm.data()), mm.size() }, out, error), E_NOTIMPL);
    // A PNG is read as one.
    formats::Image image{ 2, 2, std::vector<uint8_t>(16, 200) };
    std::vector<uint8_t> png;
    ASSERT_TRUE(SUCCEEDED(formats::EncodePng(image, 96, 96, png, error)));
    ASSERT_TRUE(SUCCEEDED(formats::DecodeBytes(png, out, error))) << Narrow(error);
    EXPECT_EQ(out.image.width, 2u);
}
