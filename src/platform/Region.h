#pragma once
#include <string>

// What the user's region and language settings decide.
namespace sd::platform
{
    // The user's language as a BCP 47 tag ("en-US"), or empty when the system doesn't say.
    std::wstring UserLanguageTag();

    // US Letter paper (the US, Canada, Mexico and a few others) rather than A4.
    bool UsesLetterPaper();
}
