// The Linux side of platform/Ini.h: settings.ini in UTF-8, read and written with the rules of Windows'
// Private Profile calls that the shared code relies on. Section and key names ignore case; spaces
// around a key or a value don't count; a value enclosed in matching quotes loses them when it is read;
// a read is cut to the caller's buffer size. A change is written to a new file that then replaces the
// old one, so a crash never leaves settings.ini half written; a file that can't be read is never
// replaced, so a change can't lose the settings already in it.
#include "Strings.h"
#include "Utf.h"
#include "platform/Ini.h"
#include "platform/linux/OpenFile.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace sd::platform
{
    namespace
    {
        std::mutex g_mutex;   // one change at a time, whichever thread saves

        std::wstring_view TrimBlanks(std::wstring_view s)
        {
            while (!s.empty() && (s.front() == L' ' || s.front() == L'\t'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == L' ' || s.back() == L'\t'))
                s.remove_suffix(1);
            return s;
        }

        // Windows takes trailing blanks off a default value (and only those).
        std::wstring TrailingBlanksOff(std::wstring_view s)
        {
            while (!s.empty() && (s.back() == L' ' || s.back() == L'\t'))
                s.remove_suffix(1);
            return std::wstring(s);
        }

        // The file's lines: none when there is no file, and nothing at all when it can't be read, so
        // that a change isn't written over settings this can't see (as Windows changes nothing when it
        // can't open the file).
        std::optional<std::vector<std::wstring>> ReadLines(const std::wstring& path)
        {
            std::vector<std::wstring> lines;
            const int fd = OpenRegularFile(Narrow(path), O_RDONLY);
            if (fd < 0)
            {
                if (errno == ENOENT)
                    return lines;
                return std::nullopt;
            }
            std::string text;
            char buffer[4096];
            for (;;)
            {
                const ssize_t n = read(fd, buffer, sizeof(buffer));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n < 0)
                {
                    close(fd);
                    return std::nullopt;
                }
                if (n == 0)
                    break;
                text.append(buffer, static_cast<size_t>(n));
            }
            close(fd);
            if (text.starts_with("\xEF\xBB\xBF"))   // a UTF-8 byte order mark from a text editor
                text.erase(0, 3);
            for (size_t at = 0; at < text.size();)
            {
                const size_t end = std::min(text.find('\n', at), text.size());
                std::string_view line(text.data() + at, end - at);
                if (line.ends_with('\r'))
                    line.remove_suffix(1);
                lines.push_back(Widen(line));
                at = end + 1;
            }
            return lines;
        }

        // Writes the lines to a new file in the same folder, then renames it over `path`. When `path`
        // is a symbolic link (settings kept in a dotfiles folder), the file it points to is the one
        // replaced, so the link stays, as Windows writes through one.
        void WriteLines(const std::wstring& path, const std::vector<std::wstring>& lines)
        {
            std::string text;
            for (const auto& line : lines)
                text += Narrow(line) + '\n';
            std::string target = Narrow(path);
            if (char* real = realpath(target.c_str(), nullptr))
            {
                target = real;
                std::free(real);
            }
            std::string temp = target + ".XXXXXX";
            const int fd = mkostemp(temp.data(), O_CLOEXEC);   // 0600: settings are this user's alone
            if (fd < 0)
                return;   // like Windows, nothing is written when the folder isn't there
            // A file that is there keeps its permissions.
            if (struct stat st{}; stat(target.c_str(), &st) == 0)
                fchmod(fd, st.st_mode & 07777);
            bool ok = true;
            for (size_t done = 0; ok && done < text.size();)
            {
                const ssize_t n = write(fd, text.data() + done, text.size() - done);
                ok = n > 0;
                done += ok ? static_cast<size_t>(n) : 0;
            }
            ok = fsync(fd) == 0 && ok;
            ok = close(fd) == 0 && ok;
            if (!ok || std::rename(temp.c_str(), target.c_str()) != 0)
                unlink(temp.c_str());
        }

        // "[name]" -> name; nothing for any other line.
        std::optional<std::wstring_view> SectionName(std::wstring_view line)
        {
            line = TrimBlanks(line);
            if (!line.starts_with(L'['))
                return std::nullopt;
            const auto close = line.find(L']');
            if (close == std::wstring_view::npos)
                return std::nullopt;
            return TrimBlanks(line.substr(1, close - 1));
        }

        // The key of a "key=value" line; nothing for a line without '='.
        std::optional<std::wstring_view> KeyOf(std::wstring_view line)
        {
            const auto equals = line.find(L'=');
            if (equals == std::wstring_view::npos)
                return std::nullopt;
            return TrimBlanks(line.substr(0, equals));
        }

        // The lines of `section`: [first, end) after its header, or nothing when it isn't there.
        std::optional<std::pair<size_t, size_t>> FindSection(const std::vector<std::wstring>& lines, const wchar_t* section)
        {
            for (size_t i = 0; i < lines.size(); ++i)
                if (const auto name = SectionName(lines[i]); name && EqualsNoCase(*name, section))
                {
                    size_t end = i + 1;
                    while (end < lines.size() && !SectionName(lines[end]))
                        ++end;
                    return std::pair{ i + 1, end };
                }
            return std::nullopt;
        }

        // The line of `key` in `section`, or nothing.
        std::optional<size_t> FindKey(const std::vector<std::wstring>& lines, const wchar_t* section, const wchar_t* key)
        {
            const auto range = FindSection(lines, section);
            if (!range)
                return std::nullopt;
            for (size_t i = range->first; i < range->second; ++i)
                if (const auto name = KeyOf(lines[i]); name && EqualsNoCase(*name, key))
                    return i;
            return std::nullopt;
        }

        std::optional<std::wstring> Value(const std::wstring& path, const wchar_t* section, const wchar_t* key)
        {
            std::scoped_lock lock(g_mutex);
            const auto lines = ReadLines(path).value_or(std::vector<std::wstring>{});
            const auto at = FindKey(lines, section, key);
            if (!at)
                return std::nullopt;
            auto value = TrimBlanks(std::wstring_view(lines[*at]).substr(lines[*at].find(L'=') + 1));
            if (value.size() >= 2 && value.front() == value.back() && (value.front() == L'"' || value.front() == L'\''))
                value = value.substr(1, value.size() - 2);
            return std::wstring(value);
        }
    }

    std::wstring ReadIniString(const std::wstring& path, const wchar_t* section, const wchar_t* key, const wchar_t* fallback, size_t capacity)
    {
        if (capacity == 0)
            return {};
        auto value = Value(path, section, key);
        std::wstring text = value ? std::move(*value) : TrailingBlanksOff(fallback ? fallback : L"");
        if (text.size() > capacity - 1)
            text.resize(capacity - 1);
        return text;
    }

    unsigned ReadIniNumber(const std::wstring& path, const wchar_t* section, const wchar_t* key, int fallback)
    {
        const auto value = Value(path, section, key);
        if (!value)
            return static_cast<unsigned>(fallback);
        // As GetPrivateProfileInt reads it: the leading digits ("12px" is 12), text is 0, and a negative
        // number comes back as it is, cast to unsigned ("-5" is 4294967291; Windows' documentation says 0,
        // but that is not what it does).
        std::wstring_view digits = TrimBlanks(*value);
        const bool negative = digits.starts_with(L'-');
        if (negative || digits.starts_with(L'+'))
            digits.remove_prefix(1);
        unsigned long long n = 0;
        for (size_t i = 0; i < digits.size() && digits[i] >= L'0' && digits[i] <= L'9'; ++i)
            n = std::min(n * 10 + static_cast<unsigned>(digits[i] - L'0'), 0xFFFFFFFFull);
        return static_cast<unsigned>(negative ? 0 - n : n);
    }

    bool IniSectionHasKeys(const std::wstring& path, const wchar_t* section)
    {
        std::scoped_lock lock(g_mutex);
        const auto lines = ReadLines(path).value_or(std::vector<std::wstring>{});
        const auto range = FindSection(lines, section);
        if (!range)
            return false;
        for (size_t i = range->first; i < range->second; ++i)
            if (!TrimBlanks(lines[i]).empty())
                return true;
        return false;
    }

    void WriteIniValue(const std::wstring& path, const wchar_t* section, const wchar_t* key, const wchar_t* value)
    {
        std::scoped_lock lock(g_mutex);
        auto read = ReadLines(path);
        if (!read)
            return;
        auto& lines = *read;
        const std::wstring line = std::wstring(key) + L"=" + value;
        if (const auto at = FindKey(lines, section, key))
            lines[*at] = line;
        else if (const auto range = FindSection(lines, section))
        {
            // After the section's last line that isn't blank, so the blank line before the next
            // section stays where it is.
            size_t end = range->second;
            while (end > range->first && TrimBlanks(lines[end - 1]).empty())
                --end;
            lines.insert(lines.begin() + static_cast<ptrdiff_t>(end), line);
        }
        else
        {
            lines.push_back(L"[" + std::wstring(section) + L"]");
            lines.push_back(line);
        }
        WriteLines(path, lines);
    }

    void DeleteIniValue(const std::wstring& path, const wchar_t* section, const wchar_t* key)
    {
        std::scoped_lock lock(g_mutex);
        auto lines = ReadLines(path);
        if (!lines)
            return;
        if (const auto at = FindKey(*lines, section, key))
        {
            lines->erase(lines->begin() + static_cast<ptrdiff_t>(*at));
            WriteLines(path, *lines);
        }
    }
}
