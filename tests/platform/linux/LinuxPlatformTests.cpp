// The platform seams where Linux has more to get right than Windows: symbolic links, named pipes,
// filesystems that can't rename without replacing (NFS) or copy in the kernel, and files the program
// may not read. The contract both platforms keep is in tests/PlatformTests.cpp.
#include "ErrorText.h"
#include "FileIo.h"
#include "Hash.h"
#include "PathUtil.h"
#include "TestUtil.h"
#include "Utf.h"
#include "platform/Errors.h"
#include "platform/Ini.h"
#include "platform/Staging.h"
#include "platform/StdioFile.h"

#include <atomic>
#include <cstdarg>
#include <cerrno>
#include <cstdio>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

using namespace sd;
using namespace sd::test;

namespace
{
    // While set, renameat2 refuses every flag, as NFS and some FUSE filesystems do. This definition
    // takes the place of the C library's for the whole test program; otherwise it calls that one.
    std::atomic<bool> g_noRenameFlags{ false };

    struct NoRenameFlags
    {
        NoRenameFlags() { g_noRenameFlags = true; }
        ~NoRenameFlags() { g_noRenameFlags = false; }
        NoRenameFlags(const NoRenameFlags&) = delete;
        NoRenameFlags& operator=(const NoRenameFlags&) = delete;
    };

    // While set, copy_file_range can't copy between these files, as between two filesystems on older
    // kernels, and the filesystem can't share blocks (FICLONE), as on ext4.
    std::atomic<bool> g_noKernelCopy{ false };

    std::string Bytes(const std::wstring& path) { return Narrow(path); }

    bool CanReadAnything() { return geteuid() == 0; }   // root reads a file whatever its permissions
}

extern "C" int renameat2(int olddirfd, const char* oldpath, int newdirfd, const char* newpath, unsigned int flags) noexcept
{
    if (g_noRenameFlags && flags != 0)
    {
        errno = EINVAL;
        return -1;
    }
    using Fn = int (*)(int, const char*, int, const char*, unsigned int);
    static const auto real = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "renameat2"));
    if (!real)
    {
        errno = ENOSYS;
        return -1;
    }
    return real(olddirfd, oldpath, newdirfd, newpath, flags);
}

extern "C" ssize_t copy_file_range(int infd, off_t* pinoff, int outfd, off_t* poutoff, size_t length, unsigned int flags)
{
    if (g_noKernelCopy)
    {
        errno = EXDEV;
        return -1;
    }
    using Fn = ssize_t (*)(int, off_t*, int, off_t*, size_t, unsigned int);
    static const auto real = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "copy_file_range"));
    if (!real)
    {
        errno = ENOSYS;
        return -1;
    }
    return real(infd, pinoff, outfd, poutoff, length, flags);
}

extern "C" int ioctl(int fd, unsigned long request, ...) noexcept
{
    va_list args;
    va_start(args, request);
    void* arg = va_arg(args, void*);
    va_end(args);
    if (g_noKernelCopy && request == FICLONE)
    {
        errno = EOPNOTSUPP;
        return -1;
    }
    using Fn = int (*)(int, unsigned long, ...);
    static const auto real = reinterpret_cast<Fn>(dlsym(RTLD_NEXT, "ioctl"));
    return real(fd, request, arg);
}

TEST(LinuxPlatform, CopyWithoutTheKernelsHelp)
{
    g_noKernelCopy = true;
    TempDir dir;
    const auto source = dir / L"a.bin";
    std::string bytes(200'000, '\0');
    for (size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<char>(i * 13 + i / 97);
    WriteText(source, bytes);
    ASSERT_EQ(chmod(Bytes(source).c_str(), 0640), 0);
    const auto staging = dir / L"~a.sdpart";
    ASSERT_TRUE(SUCCEEDED(platform::CreateNewFile(staging)));
    const bool copied = platform::CopyFileInto(source, staging);
    g_noKernelCopy = false;
    ASSERT_TRUE(copied);
    EXPECT_EQ(ReadAll(staging), bytes);
    struct stat st{};
    ASSERT_EQ(stat(Bytes(staging).c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0640u);   // the permissions come with the copy

    // Only into the staging file that is there: CopyFileInto never creates a file.
    EXPECT_FALSE(platform::CopyFileInto(source, dir / L"new.bin"));
    EXPECT_FALSE(PathExists(dir / L"new.bin"));
}

TEST(LinuxPlatform, RenameWithoutTheKernelsHelp)
{
    NoRenameFlags nfs;
    TempDir dir;
    // A file goes by a hard link, which also never replaces anything.
    const auto staging = dir / L"~a.sdpart";
    const auto taken = dir / L"a.png";
    WriteText(staging, "new");
    WriteText(taken, "earlier output");
    EXPECT_FALSE(platform::RenameWithoutReplacing(staging, taken));
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_EQ(ReadAll(taken), "earlier output");
    ASSERT_TRUE(platform::RenameWithoutReplacing(staging, dir / L"a 2.png"));
    EXPECT_FALSE(PathExists(staging));
    EXPECT_EQ(ReadAll(dir / L"a 2.png"), "new");

    // A folder can't be hard-linked: it takes the name with an empty folder, then renames over it.
    const auto folder = dir / L"~frames.sdpart";
    ASSERT_TRUE(platform::CreateNewFolder(folder));
    WriteText((dir.path() / L"~frames.sdpart" / L"1.png").wstring(), "frame");
    EXPECT_FALSE(platform::RenameWithoutReplacing(folder, taken));   // a file has the name
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_EQ(ReadAll(taken), "earlier output");
    ASSERT_TRUE(platform::CreateNewFolder(dir / L"frames"));
    EXPECT_FALSE(platform::RenameWithoutReplacing(folder, dir / L"frames"));   // an empty folder has it
    EXPECT_TRUE(IsFolder(dir / L"frames"));
    EXPECT_FALSE(PathExists((dir.path() / L"frames" / L"1.png").wstring()));
    ASSERT_TRUE(platform::RenameWithoutReplacing(folder, dir / L"frames 2"));
    EXPECT_EQ(ReadAll((dir.path() / L"frames 2" / L"1.png").wstring()), "frame");
    EXPECT_FALSE(PathExists(folder));
}

TEST(LinuxPlatform, OnlyRegularFilesAreReadOrWritten)
{
    TempDir dir;
    const auto pipe = dir / L"pipe";
    ASSERT_EQ(mkfifo(Bytes(pipe).c_str(), 0600), 0);
    // A named pipe is there, but it is not a file: nothing waits for a writer that never comes.
    EXPECT_TRUE(PathExists(pipe));
    EXPECT_FALSE(IsFile(pipe));
    EXPECT_EQ(FileSize(pipe), 0u);
    std::string bytes;
    std::wstring error;
    EXPECT_FALSE(ReadFileBytes(pipe, bytes, &error));
    EXPECT_EQ(errno, EINVAL);
    EXPECT_FALSE(WriteFileBytes(pipe, std::string_view("x"), WriteMode::Existing, &error));
    EXPECT_EQ(Sha256File(pipe), "");
    EXPECT_EQ(platform::OpenFileToRead(pipe), nullptr);
    EXPECT_EQ(platform::OpenFileToWrite(pipe), nullptr);

    // A folder fails to open, as on Windows (access denied), rather than when it is read.
    const auto folder = dir.path().wstring();
    EXPECT_FALSE(ReadFileBytes(folder, bytes, &error));
    EXPECT_EQ(error, std::format(L"cannot open {} (error 5)", folder));
    EXPECT_EQ(Sha256File(folder), "");
    EXPECT_EQ(platform::OpenFileToRead(folder), nullptr);
}

TEST(LinuxPlatform, SymbolicLinks)
{
    TempDir dir;
    const auto file = dir / L"a.txt";
    WriteText(file, "hello");
    const auto link = dir / L"link.txt";
    ASSERT_EQ(symlink(Bytes(file).c_str(), Bytes(link).c_str()), 0);
    EXPECT_TRUE(IsFile(link));
    EXPECT_EQ(FileSize(link), 5u);
    std::string bytes;
    EXPECT_TRUE(ReadFileBytes(link, bytes));
    EXPECT_EQ(bytes, "hello");

    // A link to nothing still takes its name, so no output is ever given that name; it isn't a file.
    const auto broken = dir / L"broken.txt";
    ASSERT_EQ(symlink(Bytes(dir / L"gone.txt").c_str(), Bytes(broken).c_str()), 0);
    EXPECT_TRUE(PathExists(broken));
    EXPECT_FALSE(IsFile(broken));
    EXPECT_FALSE(IsFolder(broken));
    EXPECT_TRUE(FAILED(platform::CreateNewFile(broken)));
    EXPECT_FALSE(PathExists(dir / L"gone.txt"));   // nothing was made through the link either
}

TEST(LinuxPlatform, SettingsWriteThroughASymbolicLink)
{
    // settings.ini kept in a dotfiles folder, linked from ~/.config/ShiftDrop (stow and the like).
    TempDir dir;
    std::filesystem::create_directory(dir.path() / "dotfiles");
    const auto real = (dir.path() / "dotfiles" / "settings.ini").wstring();
    WriteText(real, "[Output]\nNaming=dash\n");
    ASSERT_EQ(chmod(Bytes(real).c_str(), 0640), 0);
    const auto ini = dir / L"settings.ini";
    ASSERT_EQ(symlink(Bytes(real).c_str(), Bytes(ini).c_str()), 0);

    platform::WriteIniValue(ini, L"Output", L"Naming", L"underscore");
    struct stat st{};
    ASSERT_EQ(lstat(Bytes(ini).c_str(), &st), 0);
    EXPECT_TRUE(S_ISLNK(st.st_mode));   // the link is still a link
    EXPECT_EQ(ReadAll(real), "[Output]\nNaming=underscore\n");
    ASSERT_EQ(stat(Bytes(real).c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0640u);   // and the file keeps its permissions
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"", 64), L"underscore");
}

TEST(LinuxPlatform, SettingsThatCantBeReadAreNeverReplaced)
{
    if (CanReadAnything())
        GTEST_SKIP() << "running as root, which can read the file whatever its permissions";
    TempDir dir;
    const auto ini = dir / L"settings.ini";
    const std::string text = "[Output]\nNaming=dash\nSize=12\n\n[Theme]\nMode=dark\n";
    WriteText(ini, text);
    ASSERT_EQ(chmod(Bytes(ini).c_str(), 0200), 0);   // written, but not readable
    // Reads give the defaults, as on Windows; a change is not written over the settings it can't see.
    EXPECT_EQ(platform::ReadIniString(ini, L"Output", L"Naming", L"parentheses", 64), L"parentheses");
    platform::WriteIniValue(ini, L"Output", L"Naming", L"underscore");
    platform::DeleteIniValue(ini, L"Theme", L"Mode");
    ASSERT_EQ(chmod(Bytes(ini).c_str(), 0600), 0);
    EXPECT_EQ(ReadAll(ini), text);
}

TEST(LinuxPlatform, EveryCodeTheseBodiesReturnHasText)
{
    // The codes Windows' calls give that Linux reports for its own failures: a taken name, a file
    // where a folder should be.
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS)), L"File exists");
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)), L"File exists");
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_DIRECTORY)), L"Not a directory");
    EXPECT_EQ(HResultMessage(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)), L"No such file or directory");
    // and errno still maps to the first code listed for it
    errno = EEXIST;
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    errno = ENOTDIR;
    EXPECT_EQ(platform::LastErrorCode(), HRESULT_FROM_WIN32(3));
}
