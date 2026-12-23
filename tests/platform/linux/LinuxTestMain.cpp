// What TestMain.cpp needs on Linux, and a home of the test program's own.
#include "TestUtil.h"
#include "platform/linux/ClipboardWriter.h"
#include "platform/linux/Pdfium.h"
#include "platform/linux/Tesseract.h"
#include "sandbox/Worker.h"

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <system_error>

namespace sd::test
{
    int Probe(const std::vector<std::wstring>& args);   // LinuxArchiveTests.cpp

    // The archive tests start this program as their worker.
    int RunWorkerIfAsked()
    {
        if (const auto args = sandbox::WorkerArgs(); !args.empty())
            return args[0] == L"probe" ? Probe(args) : sandbox::WorkerMain(args);
        sd::pdf::InstallPdfium();   // as the app does
        ocr::InstallTesseract();
        linuxapp::InstallClipboard([](const std::string& text) {
            TestClipboard() = text;
            return true;
        });
        return -1;
    }
}

namespace
{
    using namespace sd;

    // Before main runs, HOME and the XDG folders point into a throwaway folder in the temporary folder,
    // removed at exit, so no test can reach the user's settings, history, logs or Trash, whatever it
    // calls (GIO reads HOME once, on first use). It is on the same filesystem as each test's TempDir,
    // so the Trash test gets the home Trash there.
    struct ThrowawayHome
    {
        std::filesystem::path path;

        ThrowawayHome()
        {
            if (!sandbox::WorkerArgs().empty())
                return;   // the worker has no use for one, and once sealed could not remove it
            std::error_code ec;
            path = std::filesystem::temp_directory_path(ec) / std::format("sdtest-home-{}", getpid());
            std::filesystem::remove_all(path, ec);
            std::filesystem::create_directories(path, ec);
            setenv("HOME", path.c_str(), 1);
            setenv("XDG_CONFIG_HOME", (path / ".config").c_str(), 1);
            setenv("XDG_DATA_HOME", (path / ".local/share").c_str(), 1);
            setenv("XDG_STATE_HOME", (path / ".local/state").c_str(), 1);
            setenv("XDG_CACHE_HOME", (path / ".cache").c_str(), 1);
            // Nor the user's running desktop: GIO uses only the local filesystem (not the gvfs daemons,
            // which it reaches over the session bus), GSettings keeps its values in memory, and a session
            // bus is looked for at a socket that isn't there. $XDG_RUNTIME_DIR, where GLib would find
            // the real one when the address is unset, is a folder of the test's own as well.
            setenv("GIO_USE_VFS", "local", 1);
            setenv("GSETTINGS_BACKEND", "memory", 1);
            setenv("DBUS_SESSION_BUS_ADDRESS", ("unix:path=" + (path / "no-session-bus").string()).c_str(), 1);
            std::filesystem::create_directories(path / "runtime", ec);
            std::filesystem::permissions(path / "runtime", std::filesystem::perms::owner_all, ec);
            setenv("XDG_RUNTIME_DIR", (path / "runtime").c_str(), 1);
        }
        ~ThrowawayHome()
        {
            std::error_code ec;
            if (!path.empty())
                std::filesystem::remove_all(path, ec);
        }
        ThrowawayHome(const ThrowawayHome&) = delete;
        ThrowawayHome& operator=(const ThrowawayHome&) = delete;
    } g_home;
}
