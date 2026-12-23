#pragma once
#include <array>
#include <span>

// Which of the icon theme's symbols stands for each of Windows' (Segoe Fluent Icons code points, as recipes and
// the editors name theirs). The app draws them (app/WheelIcons.h).
namespace sd::linuxapp
{
    // The theme's name for the symbol Windows has at `icon`, or null for one no theme has or nobody has matched yet.
    const char* IconName(wchar_t icon);

    // One no theme has, as strokes on a square of 16: each runs through its points. Empty for any other.
    struct IconStroke
    {
        std::array<float, 10> at{};   // x, y, x, y...
        int points = 0;
    };
    std::span<const IconStroke> IconStrokes(wchar_t icon);
}
