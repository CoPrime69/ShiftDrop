// The PDF editors' windows on Windows (canvas/ViewWindow.h), with the shared page view (PageView.h) or Merge's
// list (MergeView.h) in them. Here are the menu, the file dialog and the question before closing.
#include "Ask.h"
#include "FileMove.h"
#include "canvas/ViewWindow.h"
#include "pdf/PageEditors.h"

#include <cmath>
#include <memory>

namespace sd::pdf
{
    namespace
    {
        HMENU MakeMenu(const std::vector<MenuItem>& items)
        {
            HMENU menu = CreatePopupMenu();
            for (const auto& item : items)
            {
                const UINT grey = item.enabled ? 0 : MF_GRAYED;
                if (item.text.empty())
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                else if (item.items.empty())
                    AppendMenuW(menu, MF_STRING | grey, static_cast<UINT_PTR>(item.id), item.text.c_str());
                else
                    AppendMenuW(menu, MF_POPUP | grey, reinterpret_cast<UINT_PTR>(MakeMenu(item.items)), item.text.c_str());
            }
            return menu;
        }

        class PageWindow final : public canvas::ViewWindow<PageHost>
        {
        public:
            explicit PageWindow(PageViewRequest request) : m_small(request.kind == PageViewKind::Organize) { m_view = MakePageView(std::move(request), *this); }
            explicit PageWindow(MergeRequest request) : m_list(true), m_shown(!request.edit) { m_view = MakeMergeView(std::move(request), *this); }

            bool Open()
            {
                const auto title = m_view->Title();
                if (!(m_list ? Create(title, 560, 460, 380, 300, m_shown) : m_small ? Create(title, 900, 640, 560, 400) : Create(title, 1240, 820, 760, 500)))
                    return false;
                m_view->Start();
                return true;
            }

        private:
            int Menu(const std::vector<MenuItem>& items, D2D1_POINT_2F at) override
            {
                POINT p{ std::lround(at.x * Scale()), std::lround(at.y * Scale()) };
                ClientToScreen(Hwnd(), &p);
                const HMENU menu = MakeMenu(items);
                const int picked = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, Hwnd(), nullptr);
                DestroyMenu(menu);   // and the submenus with it
                return picked;
            }
            bool PickPdfs(std::vector<std::wstring>& files) override { return PickFiles(Hwnd(), L"Add PDFs", L"PDF files", L"*.pdf", files); }
            bool ConfirmDiscard(const std::wstring& title) override
            {
                ask::Question q;
                q.title = title;
                q.heading = L"Close without saving?";
                q.text = L"Your changes to the pages will be lost.";
                q.choices = { { 1, L"Close without saving", L"" } };
                return ask::ChooseNow(Hwnd(), q) == 1;   // modal over the window
            }
            void Beep() override { MessageBeep(MB_OK); }
            D2D1_SIZE_F DragDistance() const override
            {
                return { static_cast<float>(GetSystemMetrics(SM_CXDRAG)) / Scale(), static_cast<float>(GetSystemMetrics(SM_CYDRAG)) / Scale() };
            }
            void Enable(bool on) override
            {
                EnableWindow(Hwnd(), on);
                if (on)
                    SetForegroundWindow(Hwnd());
            }
            void Show(bool inFront) override
            {
                if (inFront)
                    Present();
                else
                    ShowWindow(Hwnd(), SW_SHOWNORMAL);
            }
            void Hide() override { ShowWindow(Hwnd(), SW_HIDE); }
            bool OpenPages(PageViewRequest request) override { return OpenPageView(std::move(request)); }

            bool m_small = false, m_list = false, m_shown = true;
        };

        template <class Request>
        bool Open(Request request)
        {
            auto window = std::make_unique<PageWindow>(std::move(request));
            if (!window->Open())
                return false;
            window.release();   // owns itself now
            return true;
        }
    }

    bool OpenPageView(PageViewRequest request) { return Open(std::move(request)); }
    bool OpenMergeList(MergeRequest request) { return Open(std::move(request)); }
}
