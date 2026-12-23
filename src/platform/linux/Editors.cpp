// The Linux side of platform/Editors.h: the app has the picture editor (app/PictureEditorWindow.cpp) and the
// page editor (app/PageWindows.cpp); the tests have neither.
#include "platform/Editors.h"
#include "canvas/Editor.h"
#include "pdf/PdfEditors.h"

namespace sd::platform
{
    bool HasPictureEditor()
    {
        return canvas::HasEditorWindow();
    }

    bool HasPageEditor()
    {
        return pdf::Editors().merge && pdf::Editors().organize;
    }
}
