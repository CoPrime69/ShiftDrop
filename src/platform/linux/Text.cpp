// The Linux side of Utf.h and Strings.h. wchar_t holds UTF-32 here, so a wide string is one code point
// per character.
//
// A Linux file name is any bytes, so a name that isn't UTF-8 (Latin-1 from an old archive, say) comes
// out of Widen with U+FFFD in it and Narrow can't give the name back: that file can't be opened. The
// names are not escaped (as Python's surrogateescape does) because std::filesystem, which shared code
// uses, throws on the lone surrogates that would need. So the shell turns such names away where they
// come in (dropped or picked files), with a message rather than a wrong file.
#include "Strings.h"
#include "Utf.h"

#include <glib.h>

#include <clocale>
#include <cwctype>
#include <locale.h>

namespace sd
{
    namespace
    {
        constexpr char32_t kReplacement = 0xFFFD;

        bool Valid(char32_t c) { return c <= 0x10FFFF && (c < 0xD800 || c > 0xDFFF); }

        // Simple upper-case mapping that doesn't depend on the program's locale: C.UTF-8 (glibc 2.35 and
        // later always have it), ASCII alone if it is missing.
        wchar_t Upper(wchar_t c)
        {
            static const locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", static_cast<locale_t>(nullptr));
            if (utf8)
                return static_cast<wchar_t>(towupper_l(static_cast<wint_t>(c), utf8));
            return c >= L'a' && c <= L'z' ? static_cast<wchar_t>(c - L'a' + L'A') : c;
        }
    }

    std::wstring Widen(std::string_view s)
    {
        std::wstring out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();)
        {
            const auto b = static_cast<unsigned char>(s[i]);
            const int length = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
            char32_t c = length == 1 ? b : length == 2 ? b & 0x1F : length == 3 ? b & 0x0F : b & 0x07;
            bool ok = length != 0 && i + length <= s.size();
            for (int k = 1; ok && k < length; ++k)
            {
                const auto next = static_cast<unsigned char>(s[i + k]);
                ok = (next & 0xC0) == 0x80;
                c = (c << 6) | (next & 0x3F);
            }
            // No overlong forms, surrogates or values past U+10FFFF, as MultiByteToWideChar refuses them.
            constexpr char32_t kSmallest[] = { 0, 0, 0x80, 0x800, 0x10000 };
            if (ok && (c < kSmallest[length] || !Valid(c)))
                ok = false;
            if (ok)
            {
                out.push_back(static_cast<wchar_t>(c));
                i += static_cast<size_t>(length);
            }
            else
            {
                // One U+FFFD for the bad byte, then go on from the next one.
                out.push_back(static_cast<wchar_t>(kReplacement));
                ++i;
            }
        }
        return out;
    }

    std::string Narrow(std::wstring_view s)
    {
        std::string out;
        out.reserve(s.size());
        for (const wchar_t w : s)
        {
            auto c = static_cast<char32_t>(w);
            if (!Valid(c))
                c = kReplacement;
            if (c < 0x80)
                out.push_back(static_cast<char>(c));
            else if (c < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (c >> 6)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
            else if (c < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (c >> 12)));
                out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (c >> 18)));
                out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
        }
        return out;
    }

    std::wstring LowerAnyLetter(std::wstring s)
    {
        static const locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", static_cast<locale_t>(nullptr));   // as Upper's
        for (wchar_t& c : s)
            c = static_cast<wchar_t>(utf8 ? towlower_l(static_cast<wint_t>(c), utf8) : towlower(static_cast<wint_t>(c)));
        return s;
    }

    bool EqualsNoCase(std::wstring_view a, std::wstring_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] != b[i] && Upper(a[i]) != Upper(b[i]))
                return false;
        return true;
    }

    bool IsLetter(wchar_t c)
    {
        return g_unichar_isalpha(static_cast<gunichar>(c)) != FALSE;
    }

    bool IsLetterOrDigit(wchar_t c)
    {
        return g_unichar_isalnum(static_cast<gunichar>(c)) != FALSE;
    }

    bool IsLowerCaseLetter(wchar_t c)
    {
        return g_unichar_islower(static_cast<gunichar>(c)) != FALSE;
    }
}
