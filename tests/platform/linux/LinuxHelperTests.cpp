// The helper tests for Linux's own rules: POSIX paths ('/' is the only separator, a backslash is part
// of a name, names compare case-sensitively), errno's text and ShiftDrop's XDG folders. Windows' are in
// tests/platform/win/WinHelperTests.cpp; the others are in tests/HelperTests.cpp.
#include "Brand.h"
#include "ErrorText.h"
#include "FileIo.h"
#include "Log.h"
#include "PathUtil.h"
#include "Settings.h"
#include "TempPath.h"
#include "TestUtil.h"
#include "Utf.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

using namespace sd;
using namespace sd::test;

TEST(PathUtil, FileName)
{
    EXPECT_EQ(FileName(L"/home/me/pics/photo.jpg"), L"photo.jpg");
    EXPECT_EQ(FileName(L"photo.jpg"), L"photo.jpg");
    EXPECT_EQ(FileName(L"/"), L"");
    EXPECT_EQ(FileName(L"/home/me/a\\b.jpg"), L"a\\b.jpg");   // a backslash is part of the name
}

TEST(PathUtil, IsWithin)
{
    EXPECT_TRUE(IsWithin(L"/home/me/Pics/a/b.png", L"/home/me/Pics"));
    EXPECT_FALSE(IsWithin(L"/home/me/Pics/a/b.png", L"/home/me/pics"));   // names compare case-sensitively
    EXPECT_FALSE(IsWithin(L"/home/me/Pictures/b.png", L"/home/me/Pic"));
    EXPECT_FALSE(IsWithin(L"/home/me/Pics", L"/home/me/Pics"));
    EXPECT_TRUE(IsWithin(L"/home/me/Pics", L"/home/me/Pics", true));
    EXPECT_TRUE(IsWithin(L"/x.png", L"/"));
    EXPECT_TRUE(IsWithin(L"/home/me/Pics/b.png", L"/home/me/Pics/"));
    EXPECT_FALSE(IsWithin(L"/home/me/Pics\\b.png", L"/home/me/Pics"));   // "\\" doesn't separate folders
}

TEST(PathUtil, FilesAndFolders)
{
    TempDir dir;
    const auto file = dir / L"a.txt";
    WriteText(file, "hello");
    const auto folder = dir.path().wstring();
    const auto missing = dir / L"missing";
    EXPECT_TRUE(PathExists(file));
    EXPECT_TRUE(PathExists(folder));
    EXPECT_FALSE(PathExists(missing));
    EXPECT_TRUE(IsFile(file));
    EXPECT_FALSE(IsFile(folder));
    EXPECT_TRUE(IsFolder(folder));
    EXPECT_FALSE(IsFolder(file));
    EXPECT_FALSE(IsFolder(missing));
    EXPECT_FALSE(IsFile(missing));
    EXPECT_EQ(FileSize(file), 5u);
    EXPECT_EQ(FileSize(folder), 0u);
    EXPECT_EQ(FileSize(missing), 0u);
}

TEST(PathUtil, ThisExeAndEngineExe)
{
    const auto self = ThisExe();
    ASSERT_FALSE(self.empty());
    EXPECT_TRUE(IsFile(self));
    EXPECT_TRUE(self.starts_with(L"/"));

    constexpr wchar_t kVar[] = L"SHIFTDROP_HELPERTESTS_ENGINE";
    setenv("SHIFTDROP_HELPERTESTS_ENGINE", Narrow(self).c_str(), 1);
    EXPECT_EQ(EngineExe(kVar, L"none"), self);
    TempDir dir;
    setenv("SHIFTDROP_HELPERTESTS_ENGINE", Narrow(dir / L"gone").c_str(), 1);
    EXPECT_EQ(EngineExe(kVar, L"none"), L"");   // a path that is not there is not used
    unsetenv("SHIFTDROP_HELPERTESTS_ENGINE");
    EXPECT_EQ(EngineExe(kVar, L"no-such-engine"), L"");
}

TEST(FileIo, ReadFailuresSayWhy)
{
    TempDir dir;
    const auto path = dir / L"big.bin";
    WriteText(path, std::string(4096, 'x'));
    std::string bytes;
    std::wstring error;
    EXPECT_FALSE(ReadFileBytes(path, bytes, &error, 1024));
    EXPECT_EQ(errno, EFBIG);
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(ReadFileBytes(path, bytes, &error, 4096));

    // The message names Windows' code for the same failure, so it reads the same on every platform.
    const auto missing = dir / L"missing.bin";
    EXPECT_FALSE(ReadFileBytes(missing, bytes, &error));
    EXPECT_EQ(error, std::format(L"cannot open {} (error {})", missing, ERROR_FILE_NOT_FOUND));
    EXPECT_EQ(errno, ENOENT);
}

TEST(ErrorText, Codes)
{
    EXPECT_EQ(HexCode(HRESULT_FROM_WIN32(5)), L"0x80070005");
    EXPECT_EQ(HexCode(S_OK), L"0x00000000");
    // Windows' codes read with the system's words for the errno that means the same.
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(5)), L"Permission denied");
    EXPECT_TRUE(HResultText(HRESULT_FROM_WIN32(5)).starts_with(L"0x80070005 Permission denied"));
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_CANCELLED)), L"cancelled");
    EXPECT_EQ(HResultMessage(static_cast<HRESULT>(0xA0001234)), L"error 0xA0001234");   // no system text
    EXPECT_EQ(TrimMessage(L"Permission denied.\n "), L"Permission denied.");
}

TEST(TempPath, NamesAndFolders)
{
    const auto temp = TempDirectory();
    ASSERT_FALSE(temp.empty());
    EXPECT_EQ(temp.back(), L'/');
    EXPECT_TRUE(temp.ends_with(L"/" SD_NAME L"/tmp/")) << Narrow(temp);   // in the cache folder, on disk
    const auto a = TempFilePath(L"office", L".pdf");
    const auto b = TempFilePath(L"office", L".pdf");
    EXPECT_TRUE(a.starts_with(temp + SD_NAME L"-office-")) << Narrow(a);
    EXPECT_TRUE(a.ends_with(L".pdf"));
    EXPECT_NE(a, b);
    EXPECT_FALSE(PathExists(a));   // a name only

    std::wstring kept;
    {
        TempFolder folder;
        ASSERT_TRUE(folder.Ok());
        kept = folder.Path();
        EXPECT_TRUE(IsFolder(kept));
        struct stat st{};
        ASSERT_EQ(stat(Narrow(kept).c_str(), &st), 0);
        EXPECT_EQ(st.st_mode & 0777, 0700u);   // this user's alone
        WriteText(folder.File(L"x.txt"), "x");
        EXPECT_TRUE(IsFile(kept + L"/x.txt"));
    }
    EXPECT_FALSE(PathExists(kept));
}

TEST(Log, FoldersFollowXdg)
{
    // The XDG variables point at a test folder here, and go back when the test ends (with the log, to
    // the test program's own throwaway folders, LinuxTestMain.cpp) for the tests after it, when they
    // all run in one process.
    TempDir dir;
    struct PutBack
    {
        std::vector<std::pair<const char*, std::optional<std::string>>> was;
        PutBack()
        {
            for (const char* name : { "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME" })
                was.emplace_back(name, std::getenv(name) ? std::optional<std::string>(std::getenv(name)) : std::nullopt);
        }
        ~PutBack()
        {
            for (const auto& [name, value] : was)
                value ? setenv(name, value->c_str(), 1) : unsetenv(name);
            log::Init();
        }
    } putBack;
    const auto root = Narrow(dir.path().wstring());
    setenv("XDG_CONFIG_HOME", (root + "/config").c_str(), 1);
    setenv("XDG_DATA_HOME", (root + "/data").c_str(), 1);
    setenv("XDG_STATE_HOME", (root + "/state").c_str(), 1);
    log::Init();
    EXPECT_EQ(log::AppDataFolder(), dir / L"data/" SD_NAME);
    EXPECT_EQ(log::Folder(), dir / L"state/" SD_NAME);
    EXPECT_EQ(SettingsPath(), dir / L"config/" SD_NAME L"/settings.ini");
    for (const auto* sub : { L"config/" SD_NAME, L"data/" SD_NAME, L"state/" SD_NAME })
        EXPECT_TRUE(IsFolder(dir / sub)) << Narrow(sub);
    log::Info(L"hello from the tests");
    size_t logs = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir.path() / L"state" / SD_NAME))
        logs += e.path().filename().string().starts_with("shiftdrop-") && ReadAll(e.path().wstring()).find("hello from the tests") != std::string::npos;
    EXPECT_EQ(logs, 1u);
    // A relative path in a variable is ignored, as the spec says: $HOME's default is used.
    setenv("XDG_CONFIG_HOME", "relative", 1);
    EXPECT_FALSE(SettingsPath().starts_with(L"relative"));
}
