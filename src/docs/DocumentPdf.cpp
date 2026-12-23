// Layout and printing in one step (PdfPrint.h's DocumentToPdf), the same on every system: only the
// measuring and the printing are each system's own.
#include "docs/PdfPrint.h"
#include "Log.h"
#include "docs/Paper.h"

namespace sd::docs
{
    bool DocumentToPdf(const Document& doc, const std::wstring& title, bool landscape, float bodySize, std::stop_token stop,
                       const ProgressFn& progress, std::string& pdf, std::wstring& error)
    {
        if (!FindPdfPrinter(nullptr, &error))
            return false;
        auto measure = MakeDirectWriteMeasure(error);
        if (!measure)
            return false;
        const auto paper = DefaultPaper();
        LayoutOptions o;
        o.bodySize = bodySize;
        o.page.width = landscape ? paper.heightPt : paper.widthPt;
        o.page.height = landscape ? paper.widthPt : paper.heightPt;
        const auto pages = LayoutDocument(doc, o, *measure);
        if (progress)
            progress(0.1);
        if (stop.stop_requested())
        {
            error = L"cancelled";
            return false;
        }
        log::Info(L"docs: printing {} page(s) to PDF", pages.size());
        return PrintPagesToPdf(pages, doc, o.page, paper.letter, landscape, title, stop, progress, pdf, error);
    }
}
