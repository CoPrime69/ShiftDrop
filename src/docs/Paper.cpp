#include "docs/Paper.h"
#include "platform/Region.h"

namespace sd::docs
{
    Paper A4Paper() { return Paper{ 595.28f, 841.89f, false }; }
    Paper LetterPaper() { return Paper{ 612.f, 792.f, true }; }

    Paper DefaultPaper()
    {
        return platform::UsesLetterPaper() ? LetterPaper() : A4Paper();
    }
}
