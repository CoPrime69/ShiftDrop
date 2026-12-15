#pragma once
#include <string>
#include <vector>

// What is on the wheel: its sections and their slices, as the app's logic gives them (AppCore.h) and
// each platform's wheel and top panel draw them. Plain data, on every platform.
namespace sd
{
    struct WheelSlice
    {
        std::wstring label;      // e.g. "PNG"
        std::wstring actionId;   // e.g. "to-png"
        bool enabled = true;     // false: drawn dimmed, dropping on it is refused
        wchar_t icon = 0;        // Segoe Fluent Icons / MDL2 glyph; 0 = text only (format names)
        bool mirrorIcon = false; // e.g. rotate left drawn as a mirrored rotate right
        std::wstring detail;     // shown in the centre while the slice is hovered, e.g. "WebP, quality 85"
        std::wstring headline;   // if set, replaces the centre's big text while hovered (Reduce size: the new size)
    };

    struct WheelContent
    {
        std::vector<WheelSlice> slices;   // slice 0 is at 12 o'clock, then clockwise
        std::wstring centerText;          // e.g. "3 files", or why nothing applies
        // Nothing is enabled, but the slices are meant for these files and the centre says why they
        // can't run (the media engine is missing). Such a wheel is opened and scrolled to like one
        // with actions, so the reason is seen.
        bool explains = false;
    };

    // One of the wheels you can switch between (shown in the top panel and as dots in the centre).
    struct WheelRing
    {
        std::wstring title;   // "Convert"
        std::wstring key;     // "Shift"; empty when no key opens it (still reachable by scrolling)
        wchar_t icon = 0;
        // Opened by this wheel's key but nothing on it applies to the dragged files (a PDF on the image
        // Convert wheel): open the first wheel that has something instead.
        bool fallThrough = false;
    };
}
