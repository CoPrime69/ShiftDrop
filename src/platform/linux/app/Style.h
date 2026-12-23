#pragma once
#include "Accent.h"

#include <string>

typedef struct _GdkDisplay GdkDisplay;

// The Linux windows' look: ShiftDrop's sizes for their rows, marks and pills (App Windows page), and
// its accent wherever GTK draws one (a selected row, a default button, focus), as Windows' windows
// take theirs from accent::Current().
namespace sd::linuxapp
{
    // The style sheet for the accent's tones, on a light or a dark theme.
    std::string StyleSheet(const accent::Variants& accent, bool dark);
    // Applies it to every window of the app on `display`, replacing the one applied before, and asks
    // GTK for its light or dark theme to match (ApplyStyle.cpp, in the app: it needs GTK).
    void ApplyStyle(GdkDisplay* display, const accent::Variants& accent, bool dark);
}
