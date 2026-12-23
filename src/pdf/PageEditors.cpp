#include "pdf/PageEditors.h"
#include "Log.h"
#include "pdf/PdfEditors.h"

#include <utility>

namespace sd::pdf
{
    namespace
    {
        void OpenOrganize(HWND, const std::vector<std::wstring>& files, std::function<void(PagePlan)> done)
        {
            PageViewRequest request;
            request.kind = PageViewKind::Organize;
            request.files = files;
            request.save = [done = std::move(done)](PageViewResult result) { done(std::move(result.plan)); };
            if (!OpenPageView(std::move(request)))
                log::Warn(L"organize: the window could not open");
        }

        void OpenMerge(HWND, const std::vector<std::wstring>& files, const std::vector<std::wstring>& names, bool pageView,
                       std::function<void(std::vector<std::wstring>, PagePlan)> done)
        {
            if (pageView && files.size() == 1)
            {
                // Edit PDF with one file: straight to its pages; Save writes "name (edited).pdf".
                PageViewRequest request;
                request.kind = PageViewKind::Edit;
                request.files = files;
                request.names = names;
                // Files added there come after it, in the page view's order.
                request.save = [done = std::move(done)](PageViewResult result) {
                    std::vector<std::wstring> ordered;
                    for (const auto f : result.order)
                        ordered.push_back(result.files[f]);
                    done(std::move(ordered), InListOrder(result.plan, result.order));
                };
                if (!OpenPageView(std::move(request)))
                    log::Warn(L"edit: the window could not open");
                return;
            }
            if (!OpenMergeList({ files, names, pageView, std::move(done) }))
                log::Warn(L"merge: the window could not open");
        }
    }

    void InstallEditors()
    {
        Editors().organize = &OpenOrganize;
        Editors().merge = &OpenMerge;
    }
}
