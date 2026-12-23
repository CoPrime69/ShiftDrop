#include "platform/linux/app/Terminal.h"
#include "Log.h"
#include "Strings.h"
#include "Utf.h"

#include <glib.h>

namespace sd::linuxapp
{
    std::vector<std::vector<std::string>> TerminalCommands(TerminalChoice choice, const std::wstring& custom, const std::wstring& folderW)
    {
        const auto folder = Narrow(folderW);
        if (choice == TerminalChoice::Custom && !Trim(custom).empty())
        {
            gint count = 0;
            gchar** words = nullptr;
            if (g_shell_parse_argv(Narrow(custom).c_str(), &count, &words, nullptr))
            {
                std::vector<std::string> command;
                for (gint i = 0; i < count; ++i)
                {
                    std::string word = words[i];
                    constexpr std::string_view kPlaceholder = "{folder}";
                    for (size_t at = word.find(kPlaceholder); at != std::string::npos; at = word.find(kPlaceholder, at + folder.size()))
                        word.replace(at, kPlaceholder.size(), folder);
                    command.push_back(std::move(word));
                }
                g_strfreev(words);
                return { command };
            }
        }
        return {
            { "xdg-terminal-exec", "--dir=" + folder },
            { "ptyxis", "--new-window", "--working-directory=" + folder },          // Fedora, Ubuntu
            { "kgx", "--working-directory=" + folder },                              // GNOME Console
            { "gnome-terminal", "--working-directory=" + folder },
            { "konsole", "--workdir", folder },
            { "xfce4-terminal", "--working-directory=" + folder },
            { "kitty", "--directory", folder },
            { "alacritty", "--working-directory", folder },
            { "foot", "--working-directory=" + folder },
            { "xterm" },
        };
    }

    bool OpenTerminal(TerminalChoice choice, const std::wstring& custom, const std::wstring& folder)
    {
        for (const auto& command : TerminalCommands(choice, custom, folder))
        {
            std::vector<gchar*> argv;
            for (const auto& word : command)
                argv.push_back(const_cast<gchar*>(word.c_str()));
            argv.push_back(nullptr);
            GError* error = nullptr;
            constexpr auto flags = static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
            if (g_spawn_async(Narrow(folder).c_str(), argv.data(), nullptr, flags, nullptr, nullptr, nullptr, &error))
            {
                log::Info(L"terminal: {} in {}", Widen(command.front()), folder);
                return true;
            }
            if (!g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT))
                log::Warn(L"terminal: {}: {}", Widen(command.front()), Widen(error->message));
            g_error_free(error);
        }
        return false;
    }
}
