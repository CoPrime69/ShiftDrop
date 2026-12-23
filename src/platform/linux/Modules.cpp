#include "Engine.h"
#include "archive/ArchiveModule.h"
#include "docs/DocsModule.h"
#include "officebridge/OfficeModule.h"
#include "pdf/PdfModule.h"
#include "sheets/SheetsModule.h"

// The feature modules the Linux build has so far; src/Modules.cpp is Windows' list. A module joins
// this list in the pull request that ports it, with its sources in src/platform/linux/Linux.cmake.
namespace sd
{
    const std::vector<FeatureModule>& FeatureModules()
    {
        static const std::vector<FeatureModule> modules{
            pdf::Module(),      // PDF tools, text from PDFs, Share (src/pdf; no OCR and no Share on Linux)
            docs::Module(),     // Documents: DOCX, Markdown, HTML, TXT, RTF, EPUB, PDF (src/docs)
            sheets::Module(),   // Spreadsheets: XLSX, XLS, ODS, CSV, TSV (src/sheets)
            office::Module(),   // Office bridge: exact PDFs by LibreOffice, when it is installed (src/officebridge)
            archive::Module(),   // Zip, Extract, convert archives; parsed in the sealed worker (src/archive, src/sandbox)
        };
        return modules;
    }
}
