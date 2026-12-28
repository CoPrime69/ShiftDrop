// The Win32 side of platform/EntryNames.h.
#include "platform/EntryNames.h"

#include <windows.h>
#include <archive.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <format>

namespace sd::platform
{
    namespace
    {
        constexpr size_t kMaxPartLength = 255;   // NTFS's limit for one name

        bool IsForbidden(wchar_t c)
        {
            return c < 32 || c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'|' || c == L'?' || c == L'*';
        }

        // CON, PRN, AUX, NUL, COM0-9, LPT0-9 (also with an extension: "nul.txt" is the NUL device too).
        bool IsDeviceName(const std::wstring& part)
        {
            std::wstring base = part.substr(0, part.find(L'.'));
            while (!base.empty() && base.back() == L' ')
                base.pop_back();
            for (auto& c : base)
                c = static_cast<wchar_t>(std::towupper(c));
            static constexpr std::array kNames{ L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" };
            for (const auto* n : kNames)
                if (base == n)
                    return true;
            if (base.size() == 4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")))
            {
                const wchar_t d = base[3];
                return (d >= L'0' && d <= L'9') || d == 0x00B9 || d == 0x00B2 || d == 0x00B3;   // also COM¹ COM² COM³
            }
            return false;
        }

        bool Decode(UINT codePage, DWORD flags, std::string_view raw, std::wstring& text)
        {
            const int size = static_cast<int>(raw.size());
            const int n = MultiByteToWideChar(codePage, flags, raw.data(), size, nullptr, 0);
            if (n <= 0)
                return false;
            text.assign(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(codePage, flags, raw.data(), size, text.data(), n);
            return true;
        }
    }

    bool AlsoSeparates(wchar_t c) { return c == L'\\'; }

    const wchar_t* LeavesFolder(std::wstring_view name) { return name.size() >= 2 && name[1] == L':' ? L"a drive letter" : nullptr; }

    const wchar_t* MakeFileName(std::wstring& part)
    {
        // Windows drops trailing dots and spaces from a name: ". ." or "..." would end up as "..".
        const bool dotted = part.find_first_not_of(L". ") == std::wstring::npos && std::count(part.begin(), part.end(), L'.') >= 2;
        while (!part.empty() && (part.back() == L'.' || part.back() == L' '))
            part.pop_back();
        if (part.empty())
        {
            if (dotted)
                return L"a dotted name that Windows reads as \"..\"";
            part = L"_";
        }
        for (auto& c : part)
            if (IsForbidden(c))
                c = L'_';   // includes ':' so no name can reach an alternate data stream
        if (IsDeviceName(part))
            part.insert(part.begin(), L'_');
        if (part.size() > kMaxPartLength)
        {
            // Keep the extension when a long name is cut.
            const auto dot = part.find_last_of(L'.');
            const std::wstring ext = dot != std::wstring::npos && part.size() - dot <= 16 ? part.substr(dot) : L"";
            part = part.substr(0, kMaxPartLength - ext.size()) + ext;
        }
        return nullptr;
    }

    unsigned OemCodePage() { return GetOEMCP(); }

    // MB_ERR_INVALID_CHARS makes the UTF-8 attempt fail on anything that is not valid UTF-8.
    bool FromUtf8(std::string_view raw, std::wstring& text) { return Decode(CP_UTF8, MB_ERR_INVALID_CHARS, raw, text); }
    bool FromCodePage(unsigned codePage, std::string_view raw, std::wstring& text) { return Decode(codePage ? codePage : CP_OEMCP, 0, raw, text); }

    bool EncodePassword(PasswordText form, std::wstring_view password, SecretBytes& bytes)
    {
        const UINT codePage = form == PasswordText::Utf8 ? CP_UTF8 : form == PasswordText::Ansi ? CP_ACP : CP_OEMCP;
        BOOL lossy = FALSE;
        const int n = WideCharToMultiByte(codePage, codePage == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS, password.data(),
                                          static_cast<int>(password.size()), bytes.Buffer(), static_cast<int>(SecretBytes::kCapacity), nullptr,
                                          codePage == CP_UTF8 ? nullptr : &lossy);
        if (n <= 0 || lossy)
            return false;
        bytes.SetSize(static_cast<size_t>(n));
        return true;
    }

    ArchiveText::ArchiveText() = default;   // libarchive's wide names need no locale here
    ArchiveText::~ArchiveText() = default;

    // ZIP names without the UTF-8 flag were written in the OEM code page (CP437 in the US, CP850 in
    // Western Europe...). Entries that have the flag are read as UTF-8 whatever this says.
    std::string UnflaggedNames() { return std::format("CP{}", GetOEMCP()); }

    int OpenArchiveFile(struct archive* a, const std::wstring& path) { return archive_write_open_filename_w(a, path.c_str()); }

    bool FilesSayRunnable() { return false; }
}
