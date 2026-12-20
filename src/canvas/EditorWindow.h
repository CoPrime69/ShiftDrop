#pragma once
#include "canvas/Editor.h"

namespace sd::canvas
{
    // The picture editor's window: what the app registers for OpenEditorWindow (Editor.h). The window
    // deletes itself when it closes. False when it could not be made.
    bool OpenPictureEditor(EditorRequest request);
}
