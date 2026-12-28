#pragma once

// Whether this system has the editors' windows yet. Windows has them all (canvas/EditorWindow.cpp and
// the others, in the app). Linux's come later: until then, the tools that are their window are dimmed
// on the wheel rather than saving the file unchanged.
namespace sd::platform
{
    bool HasPictureEditor();   // Crop, Redact and the photo tools (canvas/EditorWindow.cpp)
    bool HasPageEditor();      // PDF Pages and Edit (pdf/OrganizeWindow.cpp, pdf/MergeWindow.cpp)
}
