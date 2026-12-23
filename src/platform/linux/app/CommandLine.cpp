// The Linux app's command line (CommandLine.h).
#include "platform/linux/app/CommandLine.h"

#include <glib.h>

#include <cstring>
#include <filesystem>
#include <string_view>

namespace sd::linuxapp
{
    namespace
    {
        // "https://..." is an address; "a:b.png" is a file name with a colon in it.
        bool IsUri(const std::string& arg)
        {
            gchar* scheme = g_uri_parse_scheme(arg.c_str());
            const bool uri = scheme && arg.compare(strlen(scheme), 3, "://") == 0;
            g_free(scheme);
            return uri;
        }

        // Without the slash a folder may come with ("album/"): its name is what is after the last one.
        std::string Whole(std::string path)
        {
            while (path.size() > 1 && path.ends_with('/'))
                path.pop_back();
            return path;
        }
    }

    CommandLine ParseCommandLine(const std::vector<std::string>& args, const std::string& cwd)
    {
        CommandLine out;
        bool onlyFiles = false;   // after "--": everything is a file, even "--quit"
        for (const auto& arg : args)
        {
            if (!onlyFiles && arg == "--")
                onlyFiles = true;
            else if (!onlyFiles && arg == "--autostart")
                out.autostart = true;
            else if (!onlyFiles && arg == "--quit")
                out.quit = true;
            else if (!onlyFiles && arg == "--drag")
                out.drag = true;
            else if (!onlyFiles && arg == "--shelf")
                out.shelf = true;
            else if (!onlyFiles && arg == "--wheel")
                continue;   // the files follow; a file alone means the same
            else if (!onlyFiles && arg.starts_with("--"))
            {
                out.error = "unknown option " + arg;
                return out;
            }
            else if (arg.starts_with("file://"))
            {
                // Another computer's file (file://server/...) isn't one this one can open by its path.
                gchar* host = nullptr;
                gchar* path = g_filename_from_uri(arg.c_str(), &host, nullptr);
                const bool local = !host || std::string_view(host) == "localhost";
                g_free(host);
                if (!path || !local)
                {
                    g_free(path);
                    out.error = "not a local file: " + arg;
                    return out;
                }
                out.files.push_back(Whole(path));
                g_free(path);
            }
            else if (IsUri(arg))
            {
                out.error = "not a local file: " + arg;   // a web address, say: nothing here to convert
                return out;
            }
            else if (!arg.empty())
            {
                const std::filesystem::path p(arg);
                out.files.push_back(Whole((p.is_absolute() ? p : std::filesystem::path(cwd) / p).lexically_normal().string()));
            }
        }
        return out;
    }
}
