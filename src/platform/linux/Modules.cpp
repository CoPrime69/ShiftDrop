#include "Engine.h"
#include "archive/ArchiveModule.h"
#include "docs/DocsModule.h"
#include "inspect/InspectModule.h"
#include "mediaeditor/MediaToolsModule.h"
#include "officebridge/OfficeModule.h"
#include "pdf/PdfModule.h"
#include "photo/PhotoModule.h"
#include "sheets/SheetsModule.h"
#include "shelf/ShelfModule.h"

// The feature modules the Linux build has so far; src/Modules.cpp is Windows' list. A module joins
// this list in the pull request that ports it, with its sources in src/platform/linux/Linux.cmake.
namespace sd
{
    const std::vector<FeatureModule>& FeatureModules()
    {
        static const std::vector<FeatureModule> modules{
            ShelfModule(),      // Float shelf (file action), src/shelf
            pdf::Module(),      // PDF tools, text from PDFs, Share (src/pdf; no OCR and no Share on Linux)
            docs::Module(),     // Documents: DOCX, Markdown, HTML, TXT, RTF, EPUB, PDF (src/docs)
            sheets::Module(),   // Spreadsheets: XLSX, XLS, ODS, CSV, TSV (src/sheets)
            office::Module(),   // Office bridge: exact PDFs by LibreOffice, when it is installed (src/officebridge)
            inspect::Module(),  // Tools: Inspect (metadata)
            MediaToolsModule(),   // video tools and audio tools (src/mediaeditor)
            photo::Module(),   // Edit Photos, Annotate, Add a Background, Collage (src/photo)
            archive::Module(),   // Zip, Extract, convert archives; parsed in the sealed worker (src/archive, src/sandbox)
        };
        return modules;
    }
}
