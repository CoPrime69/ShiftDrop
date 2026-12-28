// The Linux side of platform/Region.h.
#include "platform/Region.h"

#include <langinfo.h>

#include <clocale>
#include <cstdint>
#include <cstdlib>

namespace sd::platform
{
    std::wstring UserLanguageTag()
    {
        // The locale the user's programs speak in ("en_US.UTF-8", or "de_DE@euro"), as a tag: "en-US".
        const char* locale = nullptr;
        for (const char* name : { "LC_ALL", "LC_MESSAGES", "LANG" })
            if (const char* value = std::getenv(name); value && *value)
            {
                locale = value;
                break;
            }
        if (!locale)
            return {};
        std::wstring tag;
        for (const char* c = locale; *c && *c != '.' && *c != '@'; ++c)
            tag.push_back(*c == '_' ? L'-' : static_cast<wchar_t>(static_cast<unsigned char>(*c)));
        return tag == L"C" || tag == L"POSIX" ? std::wstring() : tag;
    }

    bool UsesLetterPaper()
    {
        // LC_PAPER says the paper's width in millimetres: 216 for Letter and Legal, 210 for A4. The
        // process's locale is "C" unless it was set, so the user's is read through a locale of its own.
        if (const locale_t user = newlocale(LC_PAPER_MASK, "", static_cast<locale_t>(nullptr)))
        {
            // A number, handed back in the pointer's place: read the way glibc's own `locale` reads it.
            union
            {
                const char* string;
                unsigned int word;
            } width{};
            width.string = nl_langinfo_l(_NL_PAPER_WIDTH, user);
            freelocale(user);
            return width.word == 216;
        }
        return false;
    }
}
