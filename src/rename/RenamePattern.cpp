#include "rename/RenamePattern.h"
#include "PathUtil.h"
#include "Strings.h"
#include "platform/FileNames.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <format>
#include <map>

namespace sd::rename
{
    namespace
    {
        constexpr wchar_t kUse[] = L"Use {name}, {n}, {n:000}, {date}, {ext} or {folder}.";

        bool SameText(std::wstring_view a, std::wstring_view b, bool matchCase)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (matchCase ? a[i] != b[i] : std::towlower(a[i]) != std::towlower(b[i]))
                    return false;
            return true;
        }

        std::wstring ReplaceAll(std::wstring text, std::wstring_view find, std::wstring_view with, bool matchCase)
        {
            if (find.empty())
                return text;
            for (size_t at = 0; at + find.size() <= text.size();)
            {
                if (SameText(std::wstring_view(text).substr(at, find.size()), find, matchCase))
                {
                    text.replace(at, find.size(), with);
                    at += with.size();
                }
                else
                {
                    ++at;
                }
            }
            return text;
        }

        bool DiskHas(const std::wstring& path)
        {
            return PathExists(path);
        }
    }

    std::wstring Expand(const Pattern& pattern, const Item& item, size_t n, std::wstring& error)
    {
        const std::filesystem::path path(item.path);
        std::wstring name, ext;
        if (item.folder)
            name = ReplaceAll(path.filename().wstring(), pattern.find, pattern.replace, pattern.matchCase);
        else if (pattern.change == Change::NameAndExtension)
        {
            // Find and replace on the whole name; {name} and {ext} are its parts afterwards.
            // Split by hand, not as a path: a slash typed into Replace must stay in the name, where
            // NameProblem refuses it.
            name = ReplaceAll(path.filename().wstring(), pattern.find, pattern.replace, pattern.matchCase);
            if (const size_t dot = name.rfind(L'.'); dot != std::wstring::npos && dot > 0)
            {
                ext = name.substr(dot);
                name.resize(dot);
            }
        }
        else
        {
            name = ReplaceAll(path.stem().wstring(), pattern.find, pattern.replace, pattern.matchCase);
            ext = path.extension().wstring();
        }
        const long long number = static_cast<long long>(pattern.start) + static_cast<long long>(n);

        std::wstring out;
        const std::wstring_view text = pattern.text;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const wchar_t c = text[i];
            if (c == L'}')
            {
                if (i + 1 < text.size() && text[i + 1] == L'}')
                {
                    out += L'}';
                    ++i;
                    continue;
                }
                error = L"A “}” has no “{” before it. Type }} for the brace itself.";
                return {};
            }
            if (c != L'{')
            {
                out += c;
                continue;
            }
            if (i + 1 < text.size() && text[i + 1] == L'{')
            {
                out += L'{';
                ++i;
                continue;
            }
            const size_t close = text.find(L'}', i + 1);
            if (close == std::wstring_view::npos)
            {
                error = std::format(L"A “{{” is not closed. {}", kUse);
                return {};
            }
            const std::wstring_view field = text.substr(i + 1, close - i - 1);
            i = close;
            if (field == L"name")
                out += name;
            else if (field == L"ext")
            {
                if (!ext.empty())
                    out += ext.substr(1);
                else if (i >= field.size() + 2 && text[i - field.size() - 2] == L'.' && !out.empty() && out.back() == L'.')
                    out.pop_back();   // "{name}.{ext}" of a folder or a file without one: no lone dot
            }
            else if (field == L"date")
                out += item.date;
            else if (field == L"folder")
                out += path.parent_path().filename().wstring();
            else if (field == L"n")
                out += std::to_wstring(number);
            else if (field.starts_with(L"n:") && field.size() > 2 && field.size() <= 12 &&
                     field.find_first_not_of(L'0', 2) == std::wstring_view::npos)
                out += std::format(L"{:0{}}", number, field.size() - 2);
            else
            {
                error = std::format(L"{{{}}} is not a field. {}", field, kUse);
                return {};
            }
        }
        return pattern.change == Change::NameAndExtension && !item.folder ? out : out + ext;
    }

    std::wstring PatternFor(Change to, std::wstring_view text)
    {
        constexpr std::wstring_view kExt = L".{ext}";
        if (to == Change::NameAndExtension)
            return text.ends_with(kExt) ? std::wstring(text) : std::wstring(text) + std::wstring(kExt);
        return std::wstring(text.ends_with(kExt) ? text.substr(0, text.size() - kExt.size()) : text);
    }

    std::wstring NameProblem(std::wstring_view name)
    {
        return platform::NameProblem(name);
    }

    Plan MakePlan(const Pattern& pattern, const std::vector<Item>& items, const Exists& exists)
    {
        Plan plan;
        const Exists& has = exists ? exists : Exists(DiskHas);
        plan.items.reserve(items.size());
        for (size_t i = 0; i < items.size(); ++i)
        {
            std::wstring error;
            const auto name = Expand(pattern, items[i], i, error);
            if (!error.empty())
            {
                plan.items.clear();
                plan.error = std::move(error);
                return plan;
            }
            Planned p;
            p.from = items[i].path;
            p.to = (std::filesystem::path(items[i].path).parent_path() / name).wstring();
            p.problem = NameProblem(name);   // a slash in it is a problem too, so `to` stays in the folder
            plan.items.push_back(std::move(p));
        }

        // Two items given one name: both are marked, so it is clear which ones clash.
        std::map<std::wstring, std::vector<size_t>> targets;
        for (size_t i = 0; i < plan.items.size(); ++i)
            targets[platform::NameKey(plan.items[i].to)].push_back(i);
        for (auto& [key, indices] : targets)
            if (indices.size() > 1)
                for (const size_t i : indices)
                    if (plan.items[i].problem.empty())
                        plan.items[i].problem = L"another file gets the same name";

        for (auto& p : plan.items)
        {
            // Taken by something else: never overwritten. The item itself (the same name, or only its
            // case changed) is not in the way.
            if (p.problem.empty() && !platform::SameItem(p.from, p.to) && has(p.to))
                p.problem = std::format(L"“{}” is already in this folder", FileName(p.to));
            if (!p.problem.empty())
                ++plan.problems;
            else if (p.to != p.from)
                ++plan.changes;
        }

        // A new extension is allowed, but said: Windows picks the app that opens a file by it.
        for (size_t i = 0; i < plan.items.size(); ++i)
        {
            auto& p = plan.items[i];
            if (items[i].folder || !p.problem.empty())
                continue;
            const auto before = std::filesystem::path(p.from).extension().wstring();
            const auto after = std::filesystem::path(p.to).extension().wstring();
            if (EqualsNoCase(before, after))
                continue;
            p.warning = before.empty()  ? std::format(L"it gets the extension {}", after)
                        : after.empty() ? std::format(L"the extension {} is removed", before)
                                        : std::format(L"the extension changes from {} to {}", before, after);
            ++plan.warnings;
        }
        return plan;
    }

    std::span<const Field> Fields()
    {
        static constexpr Field kAll[] = {
            { L"{name}", L"the name" },
            { L"{n}", L"a number, {n:000} for three digits" },
            { L"{date}", L"the modified date" },
            { L"{ext}", L"the extension" },
            { L"{folder}", L"the folder's name" },
        };
        return kAll;
    }

    std::wstring Note(const Planned& item)
    {
        if (!item.problem.empty())
            return item.problem;
        if (!item.warning.empty())
            return item.warning;
        return item.to == item.from ? L"unchanged" : L"";
    }

    Summary Summarise(const Plan& plan, size_t items)
    {
        Summary s;
        s.attention = !plan.error.empty() || plan.problems > 0 || plan.warnings > 0;
        if (!plan.error.empty())
            s.status = plan.error;
        else if (plan.problems > 0)
        {
            const auto first = std::find_if(plan.items.begin(), plan.items.end(), [](const Planned& p) { return !p.problem.empty(); });
            s.status = plan.problems == 1 ? std::format(L"1 name can't be used: {}", first->problem)
                                          : std::format(L"{} names can't be used, such as: {}", plan.problems, first->problem);
        }
        else if (plan.changes == 0)
            s.status = L"No name changes yet";
        else if (plan.warnings > 0)
        {
            const auto first = std::find_if(plan.items.begin(), plan.items.end(), [](const Planned& p) { return !p.warning.empty(); });
            s.status = plan.warnings == 1 ? std::format(L"Careful: {}, so it may not open the same way", first->warning)
                                          : std::format(L"Careful: {} extensions change, so those files may not open the same way", plan.warnings);
        }
        else if (items == 1)
            s.status = L"Ready to rename";
        else if (plan.changes == items)
            s.status = std::format(L"All {} items get a new name", items);
        else
            s.status = std::format(L"{} of {} items get a new name", plan.changes, items);

        const auto files = items == 1 ? std::wstring(L"1 file") : std::format(L"{} files", items);
        s.count = plan.problems > 0 ? std::format(L"{} \u00B7 {} can\u2019t be used", files, plan.problems)
                                    : std::format(L"{} \u00B7 {} changing", files, plan.changes);
        s.button = items == 1 ? L"Rename" : std::format(L"Rename {} files", items);
        return s;
    }
}
