#include "Engine.h"
#include "archive/ArchiveModule.h"
#include "officebridge/OfficeModule.h"

// The feature modules the Linux build has so far; src/Modules.cpp is Windows' list. A module joins
// this list in the pull request that ports it, with its sources in src/platform/linux/Linux.cmake.
namespace sd
{
    const std::vector<FeatureModule>& FeatureModules()
    {
        static const std::vector<FeatureModule> modules{
            office::Module(),   // Office bridge: exact PDFs by LibreOffice, when it is installed (src/officebridge)
            archive::Module(),   // Zip, Extract, convert archives; parsed in the sealed worker (src/archive, src/sandbox)
        };
        return modules;
    }
}
