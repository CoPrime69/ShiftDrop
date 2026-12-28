// The platform seams (src/platform/*.h, with their Win32 side in src/platform/win and their Linux side
// in src/platform/linux): what every platform's version must do. The same tests run on Windows and on
// Linux, which holds the two sides to one contract.
#include "ErrorText.h"
#include "Hash.h"
#include "PathUtil.h"
#include "Strings.h"
#include "TestUtil.h"
#include "Utf.h"
#include "platform/Clock.h"
#include "platform/Errors.h"
#include "platform/Ini.h"
#include "platform/Process.h"
#include "platform/CodePages.h"
#include "platform/Staging.h"
#include "platform/StdioFile.h"

#include <cctype>
#include <chrono>
#include <tuple>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace sd;
using namespace sd::test;

// ---- Utf.h, Strings.h -----------------------------------------------------------------------------

TEST(Platform, TextRoundTripsAndNeverFails)
{
    for (const char* text : { "", "photo.jpg", "caf\xC3\xA9", "\xE6\x97\xA5\xE6\x9C\xAC", "\xF0\x9F\x98\x80 smile" })
        EXPECT_EQ(Narrow(Widen(text)), text);
    EXPECT_EQ(Widen("caf\xC3\xA9"), L"café");
    // A byte that can't start UTF-8 and a lone surrogate come out as U+FFFD, never an error.
    EXPECT_EQ(Widen("a\xFF" "b"), L"a�b");
    EXPECT_EQ(Narrow(std::wstring(1, static_cast<wchar_t>(0xD800))), "\xEF\xBF\xBD");
}

TEST(Platform, NamesCompareIgnoringCase)
{
    EXPECT_TRUE(EqualsNoCase(L"Photo.JPG", L"photo.jpg"));
    EXPECT_TRUE(EqualsNoCase(L"Ärger", L"äRGER"));   // not only ASCII
    EXPECT_FALSE(EqualsNoCase(L"photo.jpg", L"photo.jpeg"));
    EXPECT_FALSE(EqualsNoCase(L"straße", L"STRASSE"));   // ordinal: one letter for one letter
}

// ---- ErrorText.h, platform/Errors.h ---------------------------------------------------------------

TEST(Platform, CancelledCodesAndMessages)
{
    EXPECT_TRUE(platform::IsCancelledCode(HRESULT_FROM_WIN32(ERROR_CANCELLED)));
    EXPECT_FALSE(platform::IsCancelledCode(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)));
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_CANCELLED)), L"cancelled");
    EXPECT_EQ(HexCode(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)), L"0x80070002");
    // Every platform has words for a missing file, without the trailing full stop or line break.
    const auto missing = HResultMessage(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    ASSERT_FALSE(missing.empty());
    EXPECT_NE(missing.back(), L'.');
    EXPECT_NE(missing.back(), L'\n');
    EXPECT_FALSE(missing.starts_with(L"error 0x"));
}

// ---- platform/Ini.h -------------------------------------------------------------------------------

TEST(Platform, IniValuesReadBackAsWritten)
{
    TempDir dir;
    const auto ini = dir / L"settings.ini";
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"parentheses", 32), L"parentheses");   // no file yet
    platform::WriteIniValue(ini, L"Output", L"Naming", L"dash");
    platform::WriteIniValue(ini, L"Appearance", L"Size", L"large");
    platform::WriteIniValue(ini, L"Output", L"VirtualFiles", L"ask");
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"", 32), L"dash");
    EXPECT_EQ(platform::ReadIniString(ini, L"OUTPUT", L"naming", L"", 32), L"dash");   // names ignore case
    EXPECT_EQ(platform::ReadIniString(ini, L"Appearance", L"Size", L"", 32), L"large");
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"VirtualFiles", L"", 32), L"ask");
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Missing", L"fallback", 32), L"fallback");

    platform::WriteIniValue(ini, L"output", L"NAMING", L"underscore");   // replaces, whatever the case
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"", 32), L"underscore");
    platform::DeleteIniValue(ini, L"Output", L"Naming");
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"gone", 32), L"gone");
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"VirtualFiles", L"", 32), L"ask");   // the rest stays
}

TEST(Platform, IniReadsTheWayWindowsDoes)
{
    TempDir dir;
    const auto ini = dir / L"settings.ini";
    WriteText(ini, "[FileActions]\r\nTerminalCommand = \"wt -d {folder}\" \r\nLong=abcdefgh\r\n[Appearance]\r\nPanelSize=160\r\n"
                   "Text=wide\r\nNegative=-5\r\nUnit=12px\r\n");
    // Blanks around the value don't count, and enclosing quotes are taken off.
    EXPECT_EQ(platform::ReadIniString(ini, L"FileActions", L"TerminalCommand", L"", 64), L"wt -d {folder}");
    // A read is cut to the caller's buffer: capacity - 1 characters.
    EXPECT_EQ(platform::ReadIniString(ini, L"FileActions", L"Long", L"", 4), L"abc");
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"PanelSize", 100), 160u);
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"Missing", 100), 100u);
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"Text", 100), 0u);   // text reads as 0
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"Unit", 100), 12u);   // the leading digits
    // A negative number comes back cast to unsigned, as Windows returns it (its documentation says 0).
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"Negative", 100), static_cast<unsigned>(-5));
}

// ---- platform/Staging.h ---------------------------------------------------------------------------

TEST(Platform, NewFilesAndFoldersNeverReplaceAnything)
{
    TempDir dir;
    const auto file = dir / L"taken.txt";
    WriteText(file, "keep");
    EXPECT_TRUE(FAILED(platform::CreateNewFile(file)));
    EXPECT_EQ(ReadAll(file), "keep");
    const auto fresh = dir / L"fresh.sdpart";
    ASSERT_TRUE(SUCCEEDED(platform::CreateNewFile(fresh)));
    EXPECT_TRUE(IsFile(fresh));
    EXPECT_EQ(FileSize(fresh), 0u);

    const auto folder = dir / L"ShiftDrop";
    ASSERT_TRUE(platform::CreateNewFolder(folder));
    EXPECT_TRUE(IsFolder(folder));
    EXPECT_FALSE(platform::CreateNewFolder(folder));
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
}

TEST(Platform, RenameNeverReplacesTheTarget)
{
    TempDir dir;
    const auto staging = dir / L"~a.12345678.sdpart";
    const auto taken = dir / L"a (converted).png";
    WriteText(staging, "new");
    WriteText(taken, "earlier output");
    // The rule every output depends on: a name that is taken stays as it is, even if it was free a
    // moment before (another program can create it between any check and the rename).
    EXPECT_FALSE(platform::RenameWithoutReplacing(staging, taken));
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_EQ(ReadAll(taken), "earlier output");
    EXPECT_EQ(ReadAll(staging), "new");

    const auto free = dir / L"a (converted 2).png";
    ASSERT_TRUE(platform::RenameWithoutReplacing(staging, free));
    EXPECT_EQ(ReadAll(free), "new");
    EXPECT_FALSE(PathExists(staging));
}

TEST(Platform, RenamingAFolderNeverReplacesTheTarget)
{
    // Folder outputs (frames, pages) are staged as a folder and renamed into place the same way.
    TempDir dir;
    const auto staging = dir / L"~frames.12345678.sdpart";
    ASSERT_TRUE(platform::CreateNewFolder(staging));
    WriteText((dir.path() / L"~frames.12345678.sdpart" / L"1.png").wstring(), "frame");
    const auto taken = dir / L"frames";
    ASSERT_TRUE(platform::CreateNewFolder(taken));   // even an empty folder keeps its name
    EXPECT_FALSE(platform::RenameWithoutReplacing(staging, taken));
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_TRUE(IsFolder(taken));
    EXPECT_FALSE(PathExists((dir.path() / L"frames" / L"1.png").wstring()));

    const auto free = dir / L"frames 2";
    ASSERT_TRUE(platform::RenameWithoutReplacing(staging, free));
    EXPECT_EQ(ReadAll((dir.path() / L"frames 2" / L"1.png").wstring()), "frame");
    EXPECT_FALSE(PathExists(staging));
}

TEST(Platform, RemovingStagingFilesAndEmptyFolders)
{
    TempDir dir;
    const auto folder = dir / L"ShiftDrop";
    ASSERT_TRUE(platform::CreateNewFolder(folder));
    const auto file = (dir.path() / L"ShiftDrop" / L"~a.sdpart").wstring();
    WriteText(file, "x");
    platform::RemoveFolderIfEmpty(folder);
    EXPECT_TRUE(IsFolder(folder));   // not empty: left alone
    EXPECT_TRUE(platform::RemoveFile(file));
    EXPECT_FALSE(PathExists(file));
    EXPECT_FALSE(platform::RemoveFile(file));
    platform::RemoveFolderIfEmpty(folder);
    EXPECT_FALSE(PathExists(folder));
}

TEST(Platform, CopyFileIntoFillsTheStagingFile)
{
    // File > Duplicate: the source's bytes go into a staging file ReserveStaging made, empty.
    TempDir dir;
    const auto source = dir / L"photo.jpg";
    std::string bytes(300'000, '\0');
    for (size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<char>(i * 7 + i / 251);
    WriteText(source, bytes);
    const auto staging = dir / L"~photo.12345678.sdpart";
    ASSERT_TRUE(SUCCEEDED(platform::CreateNewFile(staging)));
    ASSERT_TRUE(platform::CopyFileInto(source, staging));
    EXPECT_EQ(ReadAll(staging), bytes);
    EXPECT_EQ(ReadAll(source), bytes);
    EXPECT_EQ(std::filesystem::last_write_time(std::filesystem::path(staging)), std::filesystem::last_write_time(std::filesystem::path(source)));

    EXPECT_FALSE(platform::CopyFileInto(dir / L"missing.jpg", staging));
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
}

// ---- platform/StdioFile.h, Clock.h, Process.h -----------------------------------------------------

TEST(Platform, StdioFilesByWidePath)
{
    TempDir dir;
    const auto path = dir / L"café 日本.pdf";
    FILE* out = platform::OpenFileToWrite(path);
    ASSERT_NE(out, nullptr);
    std::fputs("%PDF", out);
    std::fclose(out);
    FILE* in = platform::OpenFileToRead(path);
    ASSERT_NE(in, nullptr);
    char text[8]{};
    EXPECT_EQ(std::fread(text, 1, 4, in), 4u);
    std::fclose(in);
    EXPECT_STREQ(text, "%PDF");
    EXPECT_EQ(platform::OpenFileToRead(dir / L"missing.pdf"), nullptr);
}

TEST(Platform, ClockAndProcess)
{
    const auto a = platform::MonotonicMilliseconds();
    const auto b = platform::MonotonicMilliseconds();
    EXPECT_LE(a, b);
    const auto now = platform::LocalTimeNow();
    EXPECT_GE(now.year, 2024);
    EXPECT_GE(now.month, 1);
    EXPECT_LE(now.month, 12);
    EXPECT_GE(now.day, 1);
    EXPECT_LE(now.day, 31);
    EXPECT_LE(now.hour, 23);
    // UTC, not the local time: the same date and hour as the standard library's clock (taken on both
    // sides, in case an hour turns in between).
    const auto utcHour = [] {
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        const auto day = std::chrono::floor<std::chrono::days>(now);
        const std::chrono::year_month_day date(day);
        return std::tuple(static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                          static_cast<int>(std::chrono::duration_cast<std::chrono::hours>(now - day).count()));
    };
    const auto before = utcHour();
    const auto utc = platform::UtcTimeNow();
    const auto after = utcHour();
    const auto got = std::tuple(static_cast<int>(utc.year), static_cast<unsigned>(utc.month), static_cast<unsigned>(utc.day), static_cast<int>(utc.hour));
    EXPECT_TRUE(got == before || got == after);
    EXPECT_NE(platform::CurrentProcessId(), 0u);

    // A GUID as text: 8-4-4-4-12 lower-case hex digits, new each time.
    const auto guid = platform::NewGuidText();
    ASSERT_EQ(guid.size(), 36u) << guid;
    for (size_t i = 0; i < guid.size(); ++i)
        EXPECT_TRUE(i == 8 || i == 13 || i == 18 || i == 23 ? guid[i] == '-' : std::isxdigit(static_cast<unsigned char>(guid[i])) && !std::isupper(static_cast<unsigned char>(guid[i])))
            << guid;
    EXPECT_NE(guid, platform::NewGuidText());
}

TEST(Platform, TextInTheAnsiCodePage)
{
    // Windows-1252, the ANSI code page of Western Windows (and of GitHub's runners).
    EXPECT_EQ(platform::FromAnsiCodePage("caf\xE9 na\xEFve"), L"café naïve");
    EXPECT_EQ(platform::FromAnsiCodePage(""), L"");

    // One byte at a time, as old PDF fonts are read: Windows-1252 and Mac Roman.
    wchar_t c = 0;
    EXPECT_TRUE(platform::CodePageChar(1252, 'A', c));
    EXPECT_EQ(c, L'A');
    EXPECT_TRUE(platform::CodePageChar(1252, '\x80', c));
    EXPECT_EQ(c, L'\u20AC');
    EXPECT_TRUE(platform::CodePageChar(1252, '\x81', c));   // a gap in the code page: its C1 control code, as Latin-1
    EXPECT_EQ(c, L'\u0081');
    EXPECT_TRUE(platform::CodePageChar(10000, '\x8E', c));
    EXPECT_EQ(c, L'\u00E9');
    EXPECT_TRUE(platform::CodePageChar(10000, '\xD2', c));
    EXPECT_EQ(c, L'\u201C');
}
