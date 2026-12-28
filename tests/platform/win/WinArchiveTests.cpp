// Names from archives on Windows (platform/EntryNames.h): what Windows can't hold, or would read as something else.
#include "ArchiveTestUtil.h"
#include "Utf.h"
#include "archive/Entries.h"

using namespace sd;
using namespace sd::archive;
using namespace sd::test;

TEST(WinArchive, SafePartsMakesWindowsNames)
{
    std::vector<std::wstring> parts;
    std::wstring why;
    for (const wchar_t* bad : { L"..\\evil.txt", L"\\Windows\\x", L"C:/Windows/x.dll", L"c:evil", L"\\\\server\\share\\x", L"a/.../b", L"a/. ./b", L"a/.. /b" })
        EXPECT_FALSE(SafeParts(bad, parts, &why)) << Narrow(bad);
    ASSERT_TRUE(SafeParts(L"con.txt", parts, &why));
    EXPECT_EQ(parts.at(0), L"_con.txt");
    ASSERT_TRUE(SafeParts(L"LPT1", parts, &why));
    EXPECT_EQ(parts.at(0), L"_LPT1");
    ASSERT_TRUE(SafeParts(L"ab:stream|x?.txt", parts, &why));   // no alternate data streams, no wildcards
    EXPECT_EQ(parts.at(0), L"ab_stream_x_.txt");
    ASSERT_TRUE(SafeParts(L"trailing. /x", parts, &why));
    EXPECT_EQ(JoinParts(parts, L'/'), L"trailing/x");
}

TEST_F(ArchiveTest, WindowsTraversalNamesAreRefused)
{
    for (const char* name : { "C:/evil.txt", "..\\evil.txt" })
    {
        const auto tar = dir / L"bad.tar";
        std::filesystem::remove(tar);
        WriteCrafted(tar, "tar", { { "fine.txt", "fine" }, { name, "gotcha" } });
        const auto r = Run("archive-extract", tar);
        EXPECT_FALSE(r.ok) << name;
        EXPECT_TRUE(r.error.starts_with(L"Blocked:")) << name << ": " << Narrow(r.error);
        EXPECT_FALSE(std::filesystem::exists(dir / L"evil.txt")) << name;
        EXPECT_FALSE(std::filesystem::exists(dir / L"bad (extracted)")) << name << ": nothing half-extracted";
        EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u) << name;
    }
}

TEST_F(ArchiveTest, NamesThatDifferOnlyInCaseAreKeptApart)
{
    const auto tar = dir / L"case.tar";
    WriteCrafted(tar, "tar", { { "README", "upper" }, { "readme", "lower" }, { "con.txt", "device" }, { "ab:c.txt", "stream" } });
    const auto r = Run("archive-extract", tar);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    const std::map<std::wstring, std::string> expected{ { L"README", "upper" }, { L"readme (2)", "lower" }, { L"_con.txt", "device" }, { L"ab_c.txt", "stream" } };
    EXPECT_EQ(Tree(r.output), expected);
}
