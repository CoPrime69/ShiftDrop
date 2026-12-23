#include "archive/Entries.h"
#include "platform/EntryNames.h"

#include <algorithm>

namespace sd::archive
{
    namespace
    {
        constexpr size_t kMaxDepth = 128;
    }

    bool SafeParts(std::wstring_view name, std::vector<std::wstring>& parts, std::wstring* why)
    {
        parts.clear();
        const auto refuse = [&](const wchar_t* reason) {
            if (why)
                *why = reason;
            parts.clear();
            return false;
        };
        std::wstring n(name);
        for (auto& c : n)
            if (platform::AlsoSeparates(c))
                c = L'/';
        if (n.starts_with(L'/'))
            return refuse(L"an absolute path");
        if (const wchar_t* out = platform::LeavesFolder(n))
            return refuse(out);

        size_t start = 0;
        while (start <= n.size())
        {
            const size_t end = std::min(n.find(L'/', start), n.size());
            std::wstring part = n.substr(start, end - start);
            start = end + 1;
            if (part.empty() || part == L".")
                continue;
            if (part == L"..")
                return refuse(L"a \"..\" path that leads outside the folder");
            if (const wchar_t* never = platform::MakeFileName(part))
                return refuse(never);
            parts.push_back(std::move(part));
            if (parts.size() > kMaxDepth)
                return refuse(L"a path nested too deeply");
        }
        return true;
    }

    std::wstring JoinParts(const std::vector<std::wstring>& parts, wchar_t separator)
    {
        std::wstring out;
        for (const auto& p : parts)
        {
            if (!out.empty())
                out += separator;
            out += p;
        }
        return out;
    }

    std::wstring DecodeName(std::string_view raw, unsigned codePage)
    {
        std::wstring out;
        if (raw.empty() || platform::FromUtf8(raw, out) || platform::FromCodePage(codePage, raw, out))
            return out;
        return std::wstring(raw.begin(), raw.end());   // byte = code point, as a last resort
    }

    namespace
    {
        constexpr int64_t kUnixEpochTicks = 116444736000000000LL;   // 1970-01-01 in FILETIME ticks
    }

    int64_t TicksFromUnix(int64_t seconds, long nanoseconds)
    {
        return kUnixEpochTicks + seconds * 10'000'000 + nanoseconds / 100;
    }

    void UnixFromTicks(int64_t ticks, int64_t& seconds, long& nanoseconds)
    {
        const int64_t since = ticks - kUnixEpochTicks;
        seconds = since / 10'000'000;
        int64_t rest = since % 10'000'000;
        if (rest < 0)
        {
            rest += 10'000'000;
            --seconds;
        }
        nanoseconds = static_cast<long>(rest * 100);
    }
}
