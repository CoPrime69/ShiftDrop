// The Office bridge's rules, the same on every system: which app a file goes to, the LibreOffice
// arguments, and slides' file names and sizes. Finding the apps is OfficeBridge.cpp (Windows) and
// platform/linux/OfficeBridge.cpp; running LibreOffice is LibreOffice.cpp.
#include "officebridge/OfficeBridge.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "Utf.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace sd::office
{
    Family FamilyOf(std::wstring_view path)
    {
        const auto ext = LowerExtension(path);
        for (const wchar_t* e : { L".doc", L".docx", L".docm", L".dotx", L".dotm", L".odt", L".rtf" })
            if (ext == e)
                return Family::Word;
        for (const wchar_t* e : { L".xls", L".xlsx", L".xlsm", L".xlsb", L".ods" })
            if (ext == e)
                return Family::Excel;
        for (const wchar_t* e : { L".ppt", L".pptx", L".pptm", L".pps", L".ppsx", L".odp" })
            if (ext == e)
                return Family::PowerPoint;
        return Family::None;
    }

    Backend Choose(const Apps& apps, Family family, std::string_view target)
    {
        if (target == "png" || target == "jpg")
            return family == Family::PowerPoint && apps.powerpoint ? Backend::PowerPoint : Backend::None;
        if (target != "pdf" || family == Family::None)
            return Backend::None;
        if (family == Family::Word && apps.word)
            return Backend::Word;
        if (family == Family::Excel && apps.excel)
            return Backend::Excel;
        if (family == Family::PowerPoint && apps.powerpoint)
            return Backend::PowerPoint;
        return apps.soffice.empty() ? Backend::None : Backend::LibreOffice;
    }

    const wchar_t* BackendName(Backend backend)
    {
        switch (backend)
        {
        case Backend::Word: return L"Word";
        case Backend::Excel: return L"Excel";
        case Backend::PowerPoint: return L"PowerPoint";
        case Backend::LibreOffice: return L"LibreOffice";
        default: return L"no office app";
        }
    }

    std::wstring FileUrl(std::wstring_view path)
    {
        std::wstring p(path);
        std::replace(p.begin(), p.end(), L'\\', L'/');
        std::wstring prefix = L"file:///";
        if (p.starts_with(L"//"))
            prefix = L"file:";      // a server's share on Windows
        else if (p.starts_with(L'/'))
            prefix = L"file://";    // a Linux path, whose first slash is the URL's third
        std::wstring out = prefix;
        for (const unsigned char c : Narrow(p))
        {
            if (std::isalnum(c) || c == '/' || c == ':' || c == '-' || c == '.' || c == '_' || c == '~')
                out += static_cast<wchar_t>(c);
            else
                out += std::format(L"%{:02X}", static_cast<unsigned>(c));
        }
        return out;
    }

    std::vector<std::wstring> LibreOfficeArguments(const std::wstring& profileUrl, const std::wstring& outDir, const std::wstring& source)
    {
        return { L"--headless", L"--invisible", L"--norestore", L"--nologo", L"--nodefault", L"--nolockcheck", L"--nofirststartwizard",
                 L"-env:UserInstallation=" + profileUrl, L"--convert-to", L"pdf", L"--outdir", outDir, source };
    }

    std::wstring SlideFileName(int index, int count, std::wstring_view extension)
    {
        const int width = std::max(2, static_cast<int>(std::to_wstring(std::max(count, 1)).size()));
        return std::format(L"Slide {:0{}}{}", index, width, extension);
    }

    SIZE SlidePixels(float slideWidth, float slideHeight)
    {
        if (!(slideWidth > 0) || !(slideHeight > 0))
            return { 1920, 1080 };
        constexpr float kLong = 1920.f;
        if (slideWidth >= slideHeight)
            return { static_cast<LONG>(kLong), std::max<LONG>(1, std::lround(kLong * slideHeight / slideWidth)) };
        return { std::max<LONG>(1, std::lround(kLong * slideWidth / slideHeight)), static_cast<LONG>(kLong) };
    }
}
