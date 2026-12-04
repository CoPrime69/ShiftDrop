#include "FileIo.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "StagedOutput.h"
#include "TestUtil.h"

#include <filesystem>
#include <format>
#include <string_view>

using namespace sd;
using namespace sd::test;

TEST(OutputPath, NamesFollowThePattern)
{
    EXPECT_EQ(OutputName(L"photo", L"converted", 1, L".png"), L"photo (converted).png");
    EXPECT_EQ(OutputName(L"photo", L"converted", 2, L".png"), L"photo (converted 2).png");
    EXPECT_EQ(OutputName(L"my.photo", L"edited", 10, L".jpg"), L"my.photo (edited 10).jpg");
}

TEST(OutputPath, EveryNamingStyle)
{
    EXPECT_EQ(OutputName(OutputNaming::Parentheses, L"photo", L"converted", 1, L".png"), L"photo (converted).png");
    EXPECT_EQ(OutputName(OutputNaming::Dash, L"photo", L"converted", 1, L".png"), L"photo-converted.png");
    EXPECT_EQ(OutputName(OutputNaming::Dash, L"photo", L"converted", 3, L".png"), L"photo-converted-3.png");
    EXPECT_EQ(OutputName(OutputNaming::Underscore, L"photo", L"converted", 1, L".png"), L"photo_converted.png");
    EXPECT_EQ(OutputName(OutputNaming::Underscore, L"photo", L"converted", 2, L".png"), L"photo_converted_2.png");
    EXPECT_EQ(OutputName(OutputNaming::Subfolder, L"photo", L"converted", 1, L".png"), L"photo.png");
    EXPECT_EQ(OutputName(OutputNaming::Subfolder, L"photo", L"converted", 2, L".png"), L"photo (2).png");
    // A suffix with a space takes the style's separator; a folder output has no extension.
    EXPECT_EQ(OutputName(OutputNaming::Dash, L"song", L"no metadata", 1, L".mp3"), L"song-no-metadata.mp3");
    EXPECT_EQ(OutputName(OutputNaming::Underscore, L"clip", L"frames", 1, L""), L"clip_frames");
    // No suffix (a zip of several items): the name alone, then numbered in the style's way.
    EXPECT_EQ(OutputName(OutputNaming::Parentheses, L"Archive", L"", 1, L".zip"), L"Archive.zip");
    EXPECT_EQ(OutputName(OutputNaming::Parentheses, L"Archive", L"", 2, L".zip"), L"Archive (2).zip");
    EXPECT_EQ(OutputName(OutputNaming::Dash, L"Archive", L"", 3, L".zip"), L"Archive-3.zip");
    EXPECT_EQ(OutputName(OutputNaming::Underscore, L"Archive", L"", 2, L".7z"), L"Archive_2.7z");
    EXPECT_EQ(OutputName(OutputNaming::Subfolder, L"Archive", L"", 2, L".zip"), L"Archive (2).zip");
    // The current style is the default one until Settings changes it.
    EXPECT_EQ(CurrentOutputNaming(), OutputNaming::Parentheses);
    EXPECT_EQ(OutputName(L"photo", L"edited", 1, L".jpg"), L"photo (edited).jpg");
}

// The never-overwrite rule through the path every engine writes by (ReserveStaging, then the file by its
// path), on every platform. Windows' tests of the stream it gives the WIC encoders are in
// tests/platform/win/WinOutputPathTests.cpp.
namespace
{
    // Reserves a staging file for `source`, writes `text` into it by its path and commits it.
    std::wstring CommitByPath(const std::wstring& source, std::string_view text)
    {
        std::wstring staging, final;
        if (FAILED(ReserveStaging(source, staging)) || !WriteFileBytes(staging, text, WriteMode::Existing) ||
            FAILED(CommitStaging(staging, source, L"converted", L".png", final)))
            return {};
        return final;
    }

    std::wstring In(const TempDir& dir, const wchar_t* folder, const wchar_t* name)
    {
        return (dir.path() / folder / name).wstring();
    }
}

TEST(OutputPath, ReservedStagingNeverOverwrites)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    WriteText(dir / L"a (converted).png", "earlier output");

    std::wstring staging;
    ASSERT_TRUE(SUCCEEDED(ReserveStaging(source, staging)));
    EXPECT_TRUE(FileName(staging).starts_with(L"~a."));
    EXPECT_EQ(std::filesystem::path(staging).extension(), L".sdpart");
    EXPECT_EQ(FileSize(staging), 0u);   // reserved: there, and empty
    ASSERT_TRUE(WriteFileBytes(staging, std::string_view("new"), WriteMode::Existing));

    std::wstring final;
    ASSERT_TRUE(SUCCEEDED(CommitStaging(staging, source, L"converted", L".png", final)));
    EXPECT_EQ(FileName(final), L"a (converted 2).png");
    EXPECT_EQ(ReadAll(dir / L"a (converted).png"), "earlier output");
    EXPECT_EQ(ReadAll(final), "new");
    EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u);
}

TEST(OutputPath, ReservedStagingNeverOverwritesInAnyStyle)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    for (const auto naming : { OutputNaming::Dash, OutputNaming::Underscore })
    {
        NamingScope scope(naming);
        const wchar_t sep = naming == OutputNaming::Dash ? L'-' : L'_';
        const auto taken = dir / std::format(L"a{}converted.png", sep);
        WriteText(taken, "earlier output");
        const auto final = CommitByPath(source, "new");
        EXPECT_EQ(FileName(final), std::format(L"a{0}converted{0}2.png", sep));
        EXPECT_EQ(ReadAll(taken), "earlier output");
        EXPECT_EQ(ReadAll(final), "new");
    }
    EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u);
}

TEST(OutputPath, ReservedStagingInTheSubfolderStyle)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    NamingScope scope(OutputNaming::Subfolder);
    EXPECT_EQ(OutputFolder(source), dir / L"ShiftDrop");

    const auto first = CommitByPath(source, "one");
    EXPECT_EQ(first, In(dir, L"ShiftDrop", L"a.png"));
    const auto second = CommitByPath(source, "two");   // the name is taken now: numbered, the first untouched
    EXPECT_EQ(second, In(dir, L"ShiftDrop", L"a (2).png"));
    EXPECT_EQ(ReadAll(first), "one");
    EXPECT_EQ(ReadAll(source), "source");
    // A file already in a ShiftDrop folder is numbered next to itself.
    EXPECT_EQ(CommitByPath(first, "three"), In(dir, L"ShiftDrop", L"a (3).png"));
    EXPECT_EQ(ReadAll(first), "one");
}

TEST(OutputPath, ReservedStagingNeverReplacesAFileNamedShiftDrop)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    WriteText(dir / L"ShiftDrop", "a file, not a folder");
    NamingScope scope(OutputNaming::Subfolder);
    std::wstring staging;
    EXPECT_TRUE(FAILED(ReserveStaging(source, staging)));
    EXPECT_EQ(ReadAll(dir / L"ShiftDrop"), "a file, not a folder");
}

TEST(OutputPath, ReservedStagingLeavesNoEmptyFolderAfterAFailure)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    NamingScope scope(OutputNaming::Subfolder);
    std::wstring staging;
    ASSERT_TRUE(SUCCEEDED(ReserveStaging(source, staging)));
    EXPECT_TRUE(std::filesystem::is_directory(dir.path() / L"ShiftDrop"));
    EXPECT_TRUE(RemoveStaging(staging));   // what a failed job does with its staging file
    EXPECT_FALSE(std::filesystem::exists(dir.path() / L"ShiftDrop"));
}

TEST(OutputPath, StagedOutputCommitsWithoutOverwriting)
{
    TempDir dir;
    const auto source = dir / L"a.png";
    WriteText(source, "source");
    WriteText(dir / L"a (converted).png", "earlier output");
    StagedOutput out(nullptr, 0, source);
    ASSERT_TRUE(out.Ready()) << Narrow(out.Error());
    ASSERT_TRUE(WriteFileBytes(out.Path(), std::string_view("new"), WriteMode::Existing));
    const auto result = out.Commit(L"converted", L".png");
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    EXPECT_EQ(FileName(result.output), L"a (converted 2).png");
    EXPECT_EQ(result.size, 3u);
    EXPECT_EQ(ReadAll(result.output), "new");
    EXPECT_EQ(ReadAll(dir / L"a (converted).png"), "earlier output");
    EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u);
}
