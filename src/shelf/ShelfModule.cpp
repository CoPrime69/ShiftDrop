#include "shelf/ShelfModule.h"

namespace sd
{
    namespace
    {
        void RegisterActions(ActionRegistry& registry)
        {
            // "file." so the core treats it like Copy and Copy path: instant, on the UI thread, any
            // file or folder, nothing written next to the originals.
            registry.Add(ActionDescriptor{ "file.float", L"Float", StepKind::FileAction, {} });
        }
    }

    FeatureModule ShelfModule()
    {
        return FeatureModule{ "shelf", &RegisterActions, nullptr, nullptr };
    }
}
