#include "platform/linux/app/FileManagerMenu.h"
#include "Log.h"
#include "Settings.h"
#include "Utf.h"
#include "platform/Ini.h"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>

namespace sd::linuxapp
{
    namespace
    {
        // In every file of ours: how one is told from a script of the user's own.
        constexpr char kOurs[] = "# Made by ShiftDrop (Settings > Right-click menu entry), which also removes it.";

        // A line of GNOME Files' scripts-accels: the keys, and the script's name.
        constexpr char kShortcut[] = "<Control><Alt>space ShiftDrop";

        // The selected files are the arguments, as names in the folder the script runs in.
        std::string Script(const std::string& program)
        {
            gchar* quoted = g_shell_quote(program.c_str());
            const auto text = std::string("#!/bin/sh\n") + kOurs + "\n[ $# -gt 0 ] || exit 0\nexec " + quoted + " --wheel -- \"$@\"\n";
            g_free(quoted);
            return text;
        }

        // A desktop entry quotes the program itself, and then escapes the line once more.
        std::string ServiceMenu(const std::string& program)
        {
            std::string exec = "\"";
            for (const char c : program)
            {
                if (strchr("\"`$\\", c))
                    exec += "\\\\";
                exec += c;
                if (c == '\\')
                    exec += '\\';
                if (c == '%')
                    exec += '%';
            }
            exec += "\" --wheel %F";
            return std::string("[Desktop Entry]\n") + kOurs + "\nType=Service\nMimeType=application/octet-stream;inode/directory;\nActions=shiftdrop\n\n"
                   "[Desktop Action shiftdrop]\nName=ShiftDrop…\nIcon=io.github.CoPrime69.ShiftDrop\nExec=" + exec + "\n";
        }

        bool Read(const std::string& path, std::string& text)
        {
            gchar* data = nullptr;
            gsize size = 0;
            if (!g_file_get_contents(path.c_str(), &data, &size, nullptr))
                return false;
            text.assign(data, size);
            g_free(data);
            return true;
        }

        bool Ours(const std::string& path)
        {
            std::string text;
            return Read(path, text) && text.find(kOurs) != std::string::npos;
        }
    }

    FileManagerMenu::FileManagerMenu(std::string data, std::string config, std::function<bool(const char*)> installed)
        : m_entries{
              { data + "/nautilus/scripts/ShiftDrop", true, installed("nautilus") },
              { data + "/nemo/scripts/ShiftDrop", true, installed("nemo") },
              { config + "/caja/scripts/ShiftDrop", true, installed("caja") },
              { data + "/kio/servicemenus/io.github.CoPrime69.ShiftDrop.desktop", false, installed("dolphin") },
          },
          m_shortcuts(config + "/nautilus/scripts-accels")
    {
    }

    FileManagerMenu FileManagerMenu::OfThisUser()
    {
        return FileManagerMenu(g_get_user_data_dir(), g_get_user_config_dir(), [](const char* program) {
            gchar* path = g_find_program_in_path(program);
            const bool there = path != nullptr;
            g_free(path);
            return there;
        });
    }

    bool FileManagerMenu::HoldInstalled()
    {
        // Where distributions have GNOME Files look for its extensions.
        for (const char* lib : { "/usr/lib64", "/usr/lib", "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu" })
            if (g_file_test((std::string(lib) + "/nautilus/extensions-4/libshiftdrop-files.so").c_str(), G_FILE_TEST_IS_REGULAR))
                return true;
        return false;
    }
    bool FileManagerMenu::HoldOn() { return platform::ReadIniNumber(SettingsPath(), L"Files", L"HoldToOpen", 1) != 0; }
    void FileManagerMenu::SetHold(bool on) { platform::WriteIniValue(SettingsPath(), L"Files", L"HoldToOpen", on ? L"1" : L"0"); }

    bool FileManagerMenu::On() const
    {
        return std::any_of(m_entries.begin(), m_entries.end(), [](const Entry& e) { return Ours(e.path); });
    }

    bool FileManagerMenu::Add(const std::string& program)
    {
        bool added = false;
        for (const auto& e : m_entries)
        {
            if (!e.wanted)
                continue;
            const auto text = e.scripts ? Script(program) : ServiceMenu(program);
            std::string there;
            std::error_code ec;
            const bool exists = std::filesystem::exists(std::filesystem::symlink_status(e.path, ec));
            if (exists && !Ours(e.path))
            {
                log::Warn(L"right-click menu: {} is not ours, so it stays", Widen(e.path));
                continue;
            }
            if (exists && Read(e.path, there) && there == text)
            {
                added = true;
                continue;
            }
            std::filesystem::create_directories(std::filesystem::path(e.path).parent_path(), ec);
            GError* error = nullptr;
            // Both kinds have to be executable: Files runs the script, and Dolphin trusts the entry by it.
            if (g_file_set_contents_full(e.path.c_str(), text.data(), static_cast<gssize>(text.size()), G_FILE_SET_CONTENTS_CONSISTENT, 0755, &error) &&
                g_chmod(e.path.c_str(), 0755) == 0)
            {
                added = true;
                log::Info(L"right-click menu: {}", Widen(e.path));
            }
            else
                log::Warn(L"right-click menu: {}: {}", Widen(e.path), Widen(error ? error->message : g_strerror(errno)));
            g_clear_error(&error);
        }
        if (Ours(m_entries.front().path))
            Shortcut(true);
        if (!added)
            log::Warn(L"right-click menu: no file manager took it");
        return added;
    }

    // Adds our line or takes it out; the others, and a shortcut the user gave the script, stay.
    void FileManagerMenu::Shortcut(bool on)
    {
        std::string text, kept;
        std::error_code ec;
        if (!Read(m_shortcuts, text) && std::filesystem::exists(std::filesystem::symlink_status(m_shortcuts, ec)))
        {
            log::Warn(L"right-click menu: {} can't be read, so it stays as it is", Widen(m_shortcuts));
            return;
        }
        bool has = false, taken = false;
        for (size_t at = 0; at < text.size();)
        {
            const size_t end = std::min(text.find('\n', at), text.size());
            const auto line = text.substr(at, end - at);
            at = end + 1;
            if (line == kShortcut)
                has = true;
            else
            {
                taken = taken || line.ends_with(" ShiftDrop") || line.starts_with("<Control><Alt>space ");
                kept += line + "\n";
            }
        }
        if (on == has || (on && taken))
            return;
        if (on)
            kept += std::string(kShortcut) + "\n";
        std::filesystem::create_directories(std::filesystem::path(m_shortcuts).parent_path(), ec);
        GError* error = nullptr;
        if (kept.empty() ? g_unlink(m_shortcuts.c_str()) != 0 : !g_file_set_contents(m_shortcuts.c_str(), kept.data(), static_cast<gssize>(kept.size()), &error))
            log::Warn(L"right-click menu: {}: {}", Widen(m_shortcuts), Widen(error ? error->message : g_strerror(errno)));
        g_clear_error(&error);
    }

    void FileManagerMenu::Remove()
    {
        if (Ours(m_entries.front().path))
            Shortcut(false);
        for (const auto& e : m_entries)
            if (Ours(e.path) && g_unlink(e.path.c_str()) == 0)
                log::Info(L"right-click menu: removed {}", Widen(e.path));
    }
}
