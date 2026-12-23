// The Linux side of platform/EntryNames.h.
#include "platform/EntryNames.h"
#include "Utf.h"
#include "platform/CodePages.h"

#include <archive.h>
#include <cstdint>
#include <locale.h>

namespace sd::platform
{
    namespace
    {
        // Of one name, on every usual file system: 255 bytes, less room for " (999)" when two names are cut to one.
        constexpr size_t kMaxNameBytes = 255 - 6;

        // A UTF-8 locale that says nothing else about the world. Every glibc since 2.35 has the first.
        locale_t Utf8Locale()
        {
            static const locale_t locale = [] {
                for (const char* name : { "C.UTF-8", "en_US.UTF-8" })
                    if (const locale_t l = newlocale(LC_CTYPE_MASK, name, locale_t{}))
                        return l;
                return locale_t{};
            }();
            return locale;
        }

        // One character in UTF-8, as a name on disk has it (Utf.h's Narrow).
        size_t Utf8Length(wchar_t c) { return c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4; }
        size_t Utf8Length(std::wstring_view text)
        {
            size_t n = 0;
            for (const wchar_t c : text)
                n += Utf8Length(c);
            return n;
        }
    }

    bool AlsoSeparates(wchar_t) { return false; }   // '\' is a character like any other; libarchive turns the ones DOS wrote in a ZIP
    const wchar_t* LeavesFolder(std::wstring_view) { return nullptr; }

    const wchar_t* MakeFileName(std::wstring& part)
    {
        for (auto& c : part)
        {
            const auto u = static_cast<uint32_t>(c);
            if (c == L'\0')
                c = L'_';   // where the system would take the name to end
            else if (u > 0x10FFFF || (u >= 0xD800 && u < 0xE000))
                c = L'\uFFFD';   // no character at all (a worker can send any number): no name could hold it
        }
        if (Utf8Length(part) > kMaxNameBytes)
        {
            // Keep the extension when a long name is cut.
            const auto dot = part.find_last_of(L'.');
            const std::wstring ext = dot != std::wstring::npos && part.size() - dot <= 16 ? part.substr(dot) : L"";
            part.resize(part.size() - ext.size());
            while (!part.empty() && Utf8Length(part) + Utf8Length(ext) > kMaxNameBytes)
                part.pop_back();
            part += ext;
        }
        return nullptr;
    }

    unsigned OemCodePage() { return 437; }

    bool FromUtf8(std::string_view raw, std::wstring& text)
    {
        text = Widen(raw);
        return Narrow(text) == raw;   // what isn't valid came out as U+FFFD
    }

    bool FromCodePage(unsigned codePage, std::string_view raw, std::wstring& text)
    {
        text.clear();
        for (const char byte : raw)
        {
            wchar_t c = 0;
            if (!CodePageChar(codePage ? codePage : OemCodePage(), byte, c))
                return false;
            text += c;
        }
        return true;
    }

    // Straight into the secret's own buffer.
    bool EncodePassword(PasswordText form, std::wstring_view password, SecretBytes& bytes)
    {
        char* to = bytes.Buffer();
        size_t n = 0;
        for (const wchar_t c : password)
        {
            const auto u = static_cast<uint32_t>(c);
            if (form == PasswordText::Utf8)
            {
                if (u > 0x10FFFF || (u >= 0xD800 && u < 0xE000) || n + 4 > SecretBytes::kCapacity)
                    return false;
                if (u < 0x80)
                    to[n++] = static_cast<char>(u);
                else if (u < 0x800)
                {
                    to[n++] = static_cast<char>(0xC0 | u >> 6);
                    to[n++] = static_cast<char>(0x80 | (u & 0x3F));
                }
                else
                {
                    if (u < 0x10000)
                        to[n++] = static_cast<char>(0xE0 | u >> 12);
                    else
                    {
                        to[n++] = static_cast<char>(0xF0 | u >> 18);
                        to[n++] = static_cast<char>(0x80 | (u >> 12 & 0x3F));
                    }
                    to[n++] = static_cast<char>(0x80 | (u >> 6 & 0x3F));
                    to[n++] = static_cast<char>(0x80 | (u & 0x3F));
                }
                continue;
            }
            int byte = 0;
            wchar_t is = 0;
            while (byte < 256 && !(CodePageChar(form == PasswordText::Ansi ? 1252 : OemCodePage(), static_cast<char>(byte), is) && is == c))
                ++byte;
            if (byte == 256 || n >= SecretBytes::kCapacity)
                return false;
            to[n++] = static_cast<char>(byte);
        }
        bytes.SetSize(n);
        return n > 0;
    }

    ArchiveText::ArchiveText()
    {
        if (const locale_t utf8 = Utf8Locale())
            m_before = uselocale(utf8);
    }
    ArchiveText::~ArchiveText()
    {
        if (m_before)
            uselocale(static_cast<locale_t>(m_before));
    }

    std::string UnflaggedNames() { return {}; }
    int OpenArchiveFile(struct archive* a, const std::wstring& path) { return archive_write_open_filename(a, Narrow(path).c_str()); }
    bool FilesSayRunnable() { return true; }
}
