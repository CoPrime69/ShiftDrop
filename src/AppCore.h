#pragma once
#include "Action.h"
#include "Features.h"
#include "HistoryStore.h"
#include "ImageRecipe.h"
#include "JobQueue.h"
#include "Media.h"
#include "PipelineRunner.h"
#include "RecipeStore.h"
#include "Settings.h"
#include "WheelTypes.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace sd
{
    // A slice's icon (a Segoe Fluent Icons / MDL2 code point). Single-step conversions show only
    // their format name, which says it best; everything else gets an icon above its label.
    struct Look
    {
        wchar_t icon = 0;
        bool mirror = false;
    };
    Look SliceLook(const Recipe& recipe);

    // The app's logic, the same on every platform: what goes on the wheel for the files in hand. Each
    // platform's App (Windows' is in main.cpp) is one of these, with its own windows around it. UI
    // thread only.
    class AppCore
    {
    protected:
        AppCore() = default;
        ~AppCore() = default;   // an App is never deleted through this
        AppCore(const AppCore&) = delete;
        AppCore& operator=(const AppCore&) = delete;

        // The slices of section `ring` for these files, and what the wheel's centre says.
        WheelContent ContentFor(const std::vector<std::wstring>& files, Ring ring) const;
        // The wheel's centre when none of its slices can take the dragged files.
        std::wstring NothingHereText(const std::vector<std::wstring>& files) const;

        // The wheel's sections that are on, in scroll order; m_sections[i] is what ring i of the
        // overlay and the top panel shows.
        std::vector<WheelRing> BuildRings();
        Ring SectionAt(int index) const;
        // Where a section sits on the wheel, or -1 when it is turned off.
        int SectionIndex(Ring ring) const;
        // The wheel keys by place on the wheel, for the click-mode wheel (KeyboardController).
        std::array<UINT, kRingCount> SectionKeys() const;

        Settings m_settings;
        Features m_features;                 // what Settings turned off
        std::vector<Ring> m_sections;        // the sections on the wheel, in order (BuildRings)
        // Members are destroyed in reverse order: the job queues (declared after the runner and the
        // history they use) go first, so no worker outlives what it points at.
        ActionRegistry m_registry;
        RecipeStore m_recipes;
        std::shared_ptr<const ImageCodecs> m_codecs;
        std::unique_ptr<HistoryStore> m_history;
        std::shared_ptr<const FfmpegEngine> m_media;
        std::unique_ptr<PipelineRunner> m_runner;
        std::unique_ptr<JobLanes> m_lanes;
    };
}
