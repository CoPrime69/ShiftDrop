#include "Engine.h"

// The feature modules the Linux build has so far; src/Modules.cpp is Windows' list. A module joins
// this list in the pull request that ports it, with its sources in src/platform/linux/Linux.cmake.
namespace sd
{
    const std::vector<FeatureModule>& FeatureModules()
    {
        static const std::vector<FeatureModule> modules;
        return modules;
    }
}
