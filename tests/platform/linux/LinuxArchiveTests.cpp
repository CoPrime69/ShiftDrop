// Archives as Linux has them: names Windows couldn't hold, files that can be run, links and pipes. And the
// worker's seal (platform/linux/Seal.cpp): what a parser that was taken over could still do.
#include "ArchiveTestUtil.h"
#include "Ask.h"
#include "Utf.h"
#include "archive/ArchiveSource.h"
#include "archive/ArchiveWriter.h"
#include "archive/Entries.h"
#include "archive/Sinks.h"
#include "platform/Files.h"
#include "sandbox/ArchiveWorker.h"
#include "sandbox/Worker.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <dirent.h>
#include <fcntl.h>
#include <format>
#include <netinet/in.h>
#include <sstream>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace sd;
using namespace sd::archive;
using namespace sd::test;

namespace sd::test
{
    // In the worker (LinuxTestMain.cpp): tries what a hostile parser would try, and reports each error number.
    int Probe(const std::vector<std::wstring>& args)
    {
        if (!sandbox::PrepareWorker(args))
            return 4;
        platform::File out;
        std::string path, made;
        int port = 0;
        for (size_t i = 1; i + 1 < args.size(); i += 2)
        {
            if (args[i] == L"--out") out = platform::File(std::stoi(args[i + 1]));
            else if (args[i] == L"--path") path = Narrow(args[i + 1]);
            else if (args[i] == L"--made") made = Narrow(args[i + 1]);
            else if (args[i] == L"--port") port = std::stoi(args[i + 1]);
            else if (args[i] == L"--wait")
                for (char byte;;)   // until it is ended: nothing comes
                    if (size_t n = 0; !out.Read(&byte, 1, n) || n == 0)
                        return 0;
        }
        std::string said;
        const auto say = [&](const char* what, bool worked) { said += std::format("{} {}\n", what, worked ? 0 : errno); };
        say("open", open(path.c_str(), O_RDONLY) >= 0);
        say("create", open(made.c_str(), O_WRONLY | O_CREAT, 0600) >= 0);
        say("list", opendir("/") != nullptr);
        const int s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<uint16_t>(port));
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        say("connect", s >= 0 && connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0);
        const pid_t child = fork();
        if (child == 0)
            _exit(0);
        say("fork", child > 0);
        say("signal", kill(getppid(), 0) == 0);
        say("code", mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED);
        char* const nothing[] = { nullptr };
        execve("/no/such/program", nothing, nothing);
        say("run", false);
        return out.Write(said.data(), said.size()) ? 0 : 3;
    }
}

namespace
{
    constexpr sandbox::Limits kLimits{ 2ull << 30, 60, true, true };

    // What the probe says, sealed or not.
    std::map<std::string, int> ProbeSays(const TempDir& dir, bool sealed, int port, bool& held)
    {
        const auto secret = dir / L"secret.txt";
        WriteText(secret, "private");
        auto input = platform::OpenToRead(secret, true);
        sandbox::ArchiveWorker worker;
        const auto rest = std::format(L"--path {} --made {} --port {}", secret, dir / (sealed ? L"made-sealed" : L"made-plain"), port);
        EXPECT_EQ(worker.Start(sd::ThisExe(), input, rest, kLimits, sealed, L"probe"), sandbox::ArchiveWorker::Started::Yes) << Narrow(worker.Error());
        held = worker.Sandboxed();
        std::string said;
        char buffer[512];
        for (size_t n = 0; worker.Pipe().Read(buffer, sizeof(buffer), n) && n > 0;)
            said.append(buffer, n);
        std::map<std::string, int> results;
        std::istringstream lines(said);
        std::string what;
        for (int number; lines >> what >> number;)
            results[what] = number;
        return results;
    }

    struct Listener
    {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), port = 0;
        Listener()
        {
            sockaddr_in at{};
            at.sin_family = AF_INET;
            at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            socklen_t size = sizeof(at);
            EXPECT_EQ(bind(fd, reinterpret_cast<sockaddr*>(&at), sizeof(at)), 0);
            EXPECT_EQ(listen(fd, 4), 0);
            EXPECT_EQ(getsockname(fd, reinterpret_cast<sockaddr*>(&at), &size), 0);
            port = ntohs(at.sin_port);
        }
        ~Listener() { close(fd); }
    };

    unsigned Mode(const std::wstring& path)
    {
        struct stat st{};
        EXPECT_EQ(lstat(Narrow(path).c_str(), &st), 0) << Narrow(path);
        return st.st_mode & 07777;
    }

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    constexpr bool kSealable = false;   // Seal.cpp
#else
    constexpr bool kSealable = true;
#endif
}

TEST(LinuxArchive, AnUnsealedWorkerReachesWhatTheSealForbids)
{
    TempDir dir;
    const Listener listener;
    bool held = true;
    const auto says = ProbeSays(dir, false, listener.port, held);
    EXPECT_FALSE(held);
    for (const char* what : { "open", "create", "list", "connect", "fork", "signal", "code" })
        EXPECT_EQ(says.at(what), 0) << what << ": else the next test proves nothing";
    EXPECT_EQ(says.at("run"), ENOENT);
}

TEST(LinuxArchive, TheSealedWorkerCanDoNothingButReadAndWrite)
{
    if (!kSealable)
        GTEST_SKIP() << "not in a build with a sanitizer";
    TempDir dir;
    const Listener listener;
    bool held = false;
    const auto says = ProbeSays(dir, true, listener.port, held);
    EXPECT_TRUE(held);
    for (const char* what : { "open", "create", "list", "connect", "fork", "signal", "code", "run" })
        EXPECT_EQ(says.at(what), EPERM) << what;
    EXPECT_FALSE(std::filesystem::exists(dir / L"made-sealed"));
}

TEST(LinuxArchive, TheWorkerEndsWithItsOwner)
{
    TempDir dir;
    WriteText(dir / L"in.txt", "x");
    auto input = platform::OpenToRead(dir / L"in.txt", true);
    while (waitpid(-1, nullptr, WNOHANG) > 0)
    {
    }   // what tests before this one left
    const auto began = std::chrono::steady_clock::now();
    {
        sandbox::ArchiveWorker worker;
        ASSERT_EQ(worker.Start(sd::ThisExe(), input, L"--wait 1", kLimits, true, L"probe"), sandbox::ArchiveWorker::Started::Yes) << Narrow(worker.Error());
        worker.Kill();
        worker.Wait();
        // A password for one that has ended is an error, not a signal that ends us.
        const std::string password(1 << 20, 'x');
        EXPECT_FALSE(worker.Pipe().Write(password.data(), password.size()));
    }
    {
        sandbox::ArchiveWorker worker;
        ASSERT_EQ(worker.Start(sd::ThisExe(), input, L"--wait 1", kLimits, true, L"probe"), sandbox::ArchiveWorker::Started::Yes);
    }   // not told anything
    EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
    EXPECT_LE(waitpid(-1, nullptr, WNOHANG), 0) << "one was never waited for";

    sandbox::ArchiveWorker none;
    EXPECT_EQ(none.Start(dir / L"no such worker", input, L"", kLimits, true), sandbox::ArchiveWorker::Started::No);
    EXPECT_NE(none.Error().find(L"cannot start the archive worker"), std::wstring::npos) << Narrow(none.Error());
}

TEST_F(ArchiveTest, ArchivesAreReadInTheSealedWorker)
{
    WriteText(dir / L"in.txt", "hello from the sandbox");
    const auto zip = dir / L"in.zip";
    ASSERT_TRUE(Compress({ dir / L"in.txt" }, WriteFormat::Zip, zip, {}, {}).ok());
    const auto out = dir / L"out";
    std::filesystem::create_directories(out);
    ExtractSink sink(out);
    GuardSink guard(sink, sd::archive::Limits{}, std::filesystem::file_size(zip));
    ReadMode mode = ReadMode::InProcess;
    const auto r = ReadEntries(zip, Kind::Zip, sd::archive::Limits{}, guard, {}, {}, &mode);
    ASSERT_TRUE(r.ok()) << Narrow(r.message);
    EXPECT_EQ(mode, kSealable ? ReadMode::Sandboxed : ReadMode::Worker);
    EXPECT_EQ(ReadAll(In(out, L"in.txt")), "hello from the sandbox");
}

TEST_F(ArchiveTest, NamesStayAsTheyAre)
{
    const auto tar = dir / L"names.tar";
    const std::string longName = std::string(300, 'n') + ".txt";
    WriteCrafted(tar, "tar", { { "README", "upper" }, { "readme", "lower" }, { "con.txt", "device" }, { "ab:c?.txt", "colon" }, { "C:/x.txt", "folder" }, { "back\\slash", "one name" },
                               { "dots...", "dots" }, { "new\nline", "odd" }, { longName, "long" } });
    const auto r = Run("archive-extract", tar);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    const std::map<std::wstring, std::string> expected{ { L"README", "upper" }, { L"readme", "lower" }, { L"con.txt", "device" }, { L"ab:c?.txt", "colon" }, { L"C:/", "" },
                                                        { L"C:/x.txt", "folder" }, { L"back\\slash", "one name" }, { L"dots...", "dots" }, { L"new\nline", "odd" },
                                                        { std::wstring(245, L'n') + L".txt", "long" } };
    EXPECT_EQ(Tree(r.output), expected);
}

TEST(LinuxArchive, NamesAreAlwaysOnesAFileCanHave)
{
    // A worker that was taken over can send any number as a character: none may stop the job.
    std::vector<std::wstring> parts;
    std::wstring why;
    const std::wstring odd{ L'a', static_cast<wchar_t>(0x110000), static_cast<wchar_t>(-5), static_cast<wchar_t>(0xD800), L'b' };
    ASSERT_TRUE(SafeParts(odd, parts, &why));
    EXPECT_EQ(parts.at(0), L"a\uFFFD\uFFFD\uFFFDb");
    EXPECT_EQ(Narrow(parts.at(0)), "a\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd" "b");
}

TEST_F(ArchiveTest, LongNamesCutToOneAreKeptApart)
{
    // 300 bytes each, the same for the first 280: both are cut, and the second still gets a number of its own.
    const std::string common(280, 'n');
    const auto tar = dir / L"long.tar";
    WriteCrafted(tar, "tar", { { common + std::string(16, 'a') + ".txt", "first" }, { common + std::string(16, 'b') + ".txt", "second" } });
    const auto r = Run("archive-extract", tar);
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    const auto tree = Tree(r.output);
    ASSERT_EQ(tree.size(), 2u);
    for (const auto& [name, data] : tree)
        EXPECT_LE(Narrow(name).size(), 255u) << data;
}

TEST_F(ArchiveTest, AFolderWhoseNameIsntUtf8StopsThePacking)
{
    const auto root = dir / L"Photos";
    std::filesystem::create_directories(root);
    WriteText(In(root, L"a.txt"), "a");
    ASSERT_EQ(mkdir((Narrow(root) + "/\xe9t\xe9").c_str(), 0700), 0);   // Latin-1, as an old disk may have it
    ASSERT_EQ(close(open((Narrow(root) + "/\xe9t\xe9/inside.txt").c_str(), O_WRONLY | O_CREAT, 0600)), 0);
    const auto packed = Batch("archive-folder-zip", { root });
    EXPECT_FALSE(packed.ok) << "it would leave a folder out and say it was done";
    EXPECT_NE(packed.error.find(L"its name isn't in this system's text"), std::wstring::npos) << Narrow(packed.error);
    EXPECT_EQ(CountFiles(dir, L".zip"), 0u);
    EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u);
}

TEST_F(ArchiveTest, WhatCanBeRunStillCan)
{
    const auto root = dir / L"Tool";
    std::filesystem::create_directories(root);
    WriteText(In(root, L"run.sh"), "#!/bin/sh\n");
    WriteText(In(root, L"notes.txt"), "read me");
    ASSERT_EQ(chmod(Narrow(In(root, L"run.sh")).c_str(), 0755), 0);
    for (const char* id : { "archive-folder-zip", "archive-folder-targz", "archive-folder-7z" })
    {
        const auto packed = Batch(id, { root });
        ASSERT_TRUE(packed.ok) << id << ": " << Narrow(packed.error);
        const auto converted = Run(std::string_view(id) == "archive-folder-zip" ? "archive-to-targz" : "archive-to-zip", packed.output);
        ASSERT_TRUE(converted.ok) << id << ": " << Narrow(converted.error);
        for (const auto& archive : { packed.output, converted.output })
        {
            const auto unpacked = Run("archive-extract", archive);
            ASSERT_TRUE(unpacked.ok) << id << ": " << Narrow(unpacked.error);
            EXPECT_TRUE(Mode(In(unpacked.output, L"run.sh")) & S_IXUSR) << id;
            EXPECT_FALSE(Mode(In(unpacked.output, L"notes.txt")) & S_IXUSR) << id;
        }
    }
    // But never as someone else (set-user-id), nor writable by everyone.
    WriteCrafted(dir / L"root.tar", "tar", { { "a", "a", AE_IFREG, "", 06777 }, { "b", "b" } });
    const auto r = Run("archive-extract", dir / L"root.tar");
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    const mode_t mask = umask(0);
    umask(mask);
    EXPECT_EQ(Mode(In(r.output, L"a")), 0777u & ~mask);
}

TEST_F(ArchiveTest, LinksAndPipesAreLeftOutWhenPacking)
{
    const auto root = dir / L"Mixed";
    std::filesystem::create_directories(In(root, L"sub"));
    WriteText(In(root, L"a.txt"), "a");
    WriteText(dir / L"outside.txt", "outside");
    std::filesystem::create_symlink(dir / L"outside.txt", In(root, L"link"));
    std::filesystem::create_directory_symlink(root, In(root, L"sub/loop"));
    ASSERT_EQ(mkfifo(Narrow(In(root, L"pipe")).c_str(), 0600), 0);
    const auto packed = Batch("archive-folder-zip", { root });
    ASSERT_TRUE(packed.ok) << Narrow(packed.error);
    const auto unpacked = Run("archive-extract", packed.output);
    ASSERT_TRUE(unpacked.ok) << Narrow(unpacked.error);
    const std::map<std::wstring, std::string> expected{ { L"a.txt", "a" }, { L"sub/", "" } };
    EXPECT_EQ(Tree(unpacked.output), expected);
}

TEST_F(ArchiveTest, AesZipsOpenWithTheirPassword)
{
    // libarchive has a crypto library from the distribution here, which the sealed worker can't load any more
    // once it reads: it has it ready before (Worker.cpp).
    const auto zip = dir / L"aes.zip";
    WriteCrafted(zip, "zip", { { "a.txt", "alpha" }, { "b.txt", std::string(200000, 'b') } }, false, "s3cret", "aes256");
    int asked = 0;
    ask::SetAnswers({}, [&](const ask::PasswordRequest& request, Secret& password) {
        ++asked;
        return password.Assign(request.wrong ? L"s3cret" : L"wrong");
    });
    const auto r = Run("archive-extract", zip);
    ask::SetAnswers({}, {});
    ASSERT_TRUE(r.ok) << Narrow(r.error);
    EXPECT_EQ(asked, 2);
    const std::map<std::wstring, std::string> expected{ { L"a.txt", "alpha" }, { L"b.txt", std::string(200000, 'b') } };
    EXPECT_EQ(Tree(r.output), expected);
}
