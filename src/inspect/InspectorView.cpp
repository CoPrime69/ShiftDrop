#include "inspect/InspectorView.h"
#include "PathUtil.h"

#include <format>

namespace sd::inspect
{
    std::wstring WindowTitle(const std::vector<std::wstring>& paths)
    {
        return paths.size() == 1 ? std::format(L"Inspect: {}", FileName(paths.front())) : std::format(L"Inspect: {} files", paths.size());
    }

    std::wstring OneLine(const std::wstring& value)
    {
        std::wstring out;
        out.reserve(value.size());
        for (size_t i = 0; i < value.size(); ++i)
        {
            if (value[i] == L'\r')
                continue;
            if (value[i] == L'\n')
                out += L" ↵ ";
            else
                out += value[i];
        }
        return out;
    }

    std::wstring ListStatus(size_t shown, size_t total, bool searching)
    {
        auto status = !searching ? std::format(L"{} field{}", shown, shown == 1 ? L"" : L"s") : std::format(L"{} of {} fields match", shown, total);
        status += L" · Ctrl+C copies the value";
        return status;
    }

    std::wstring CopyText(const std::vector<const Field*>& rows, CopyKind kind, std::wstring_view newline)
    {
        std::wstring text;
        // One value alone is copied as it is; several rows (or "field and value") as lines.
        if (kind == CopyKind::Value && rows.size() == 1)
            return rows.front()->value;
        std::wstring group;
        for (const auto* r : rows)
        {
            if (kind == CopyKind::All && r->group != group)
            {
                text += (text.empty() ? L"" : std::wstring(newline)) + r->group + std::wstring(newline);
                group = r->group;
            }
            text += kind == CopyKind::Value ? r->value : r->name + L": " + r->value;
            text += newline;
        }
        return text;
    }

    std::wstring CopiedText(const std::vector<const Field*>& rows)
    {
        return rows.size() == 1 ? std::format(L"Copied {}", rows.front()->name) : std::format(L"Copied {} fields", rows.size());
    }
}
