// The PDF page view (pdf/PageView.h) and Merge's list (pdf/MergeView.h) without a window: what is done to the
// pages is what is handed on. How they look is recorded on Windows (platform/win/WinPagesDrawingTests.cpp).
#include "EditorChrome.h"
#include "PdfTestUtil.h"
#include "TestUtil.h"
#include "TestViewHost.h"
#include "pdf/MergeView.h"
#include "pdf/PageRenderer.h"
#include "pdf/PageView.h"
#include "platform/WinTypes.h"

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::pdf;
using namespace sd::test;

namespace
{
    // Plain pages, so that no PDF renderer is needed.
    struct PlainPages
    {
        RenderHooks before = Renderer();
        PlainPages()
        {
            Renderer().open = [](const std::wstring&, std::wstring&) -> std::unique_ptr<IRenderedPdf> {
                struct Plain final : IRenderedPdf
                {
                    uint32_t PageCount() const override { return 1000; }
                    bool PageSize(uint32_t, double& w, double& h) const override
                    {
                        w = 612;
                        h = 792;
                        return true;
                    }
                    bool Render(uint32_t, uint32_t w, uint32_t h, Bitmap& out, std::wstring&) const override
                    {
                        out.width = w;
                        out.height = h;
                        out.bgra.assign(static_cast<size_t>(w) * h * 4, 255);
                        return true;
                    }
                };
                return std::make_unique<Plain>();
            };
        }
        ~PlainPages() { Renderer() = before; }
    };

    std::wstring Pdf(const TempDir& dir, const wchar_t* name, size_t pages)
    {
        WriteTextPdf(dir / name, std::vector<std::string>(pages, "BT /F1 12 Tf 72 700 Td (A page) Tj ET"));
        return dir / name;
    }

    std::string Said(const PagePlan& plan)
    {
        std::string s;
        for (const auto& ref : plan)
            s += std::format("{}{}.{}{}", s.empty() ? "" : " ", ref.file, ref.page, ref.rotation ? std::format("@{}", ref.rotation) : "");
        return s;
    }

    class Pages final : public TestViewHost<PageHost>
    {
    public:
        explicit Pages(PageViewRequest request) : m_organize(request.kind == PageViewKind::Organize)
        {
            Put(MakePageView(std::move(request), *this), kSize);
        }
        explicit Pages(MergeRequest request) : shown(!request.edit) { Put(MakeMergeView(std::move(request), *this), { 560, 460 }); }

        int Menu(const std::vector<MenuItem>& items, D2D1_POINT_2F) override
        {
            menu.clear();
            for (const auto& item : items)
                menu += item.text + (item.enabled ? L"" : L" (grey)") + (item.items.empty() ? L"" : L" >") + L"; ";
            for (const auto& item : items)
                if (!choose.empty() && item.text.starts_with(choose))
                    return item.id;
            return 0;
        }
        bool PickPdfs(std::vector<std::wstring>& files) override
        {
            files = picks;
            return !files.empty();
        }
        bool ConfirmDiscard(const std::wstring&) override
        {
            ++asked;
            return discard;
        }
        void Beep() override { ++beeps; }
        D2D1_SIZE_F DragDistance() const override { return { 4, 4 }; }
        void Enable(bool) override {}
        void Show(bool) override { shown = true; }
        void Hide() override { shown = false; }
        bool OpenPages(PageViewRequest request) override
        {
            if (!opens)
                return false;
            pages = std::make_unique<Pages>(std::move(request));
            return true;
        }

        void Loaded(const std::wstring& status)
        {
            RunUntil([&] { return Says(status); });
        }
        // The middle of a page in the grid.
        D2D1_POINT_2F Cell(size_t i) const
        {
            const float width = m_organize ? kSize.width - 32 : kSize.width - 32 - (kSize.width - 32) * 0.4f - 12;
            const auto columns = static_cast<size_t>(width / 164);
            return { 16 + (width - static_cast<float>(columns) * 164) / 2 + static_cast<float>(i % columns) * 164 + 82,
                     (m_organize ? 56.f : 78.f) + static_cast<float>(i / columns) * 204 + 80 };
        }

        std::wstring menu, choose;
        std::vector<std::wstring> picks;
        std::unique_ptr<Pages> pages;   // what OpenPages opened
        int asked = 0, beeps = 0;
        bool discard = false, shown = true, opens = true;

    private:
        static constexpr D2D1_SIZE_F kSize{ 1240, 820 };
        bool m_organize = false;
    };

    PageViewRequest Organize(std::vector<std::wstring> files, std::string& saved)
    {
        PageViewRequest request;
        request.files = std::move(files);
        request.save = [&saved](PageViewResult result) { saved = Said(result.plan); };
        return request;
    }
    constexpr wchar_t kFivePages[] = L"5 pages · 1 selected · drag to move · R rotates · Ctrl+D duplicates · Del deletes";
}

TEST(PageView, KeysMoveTurnDuplicateAndLeaveOut)
{
    PlainPages plain;
    TempDir dir;
    std::string saved;
    Pages w(Organize({ Pdf(dir, L"a.pdf", 5) }, saved));
    EXPECT_EQ(w.title, L"Organize pages · a.pdf");
    w.Key(VK_RETURN);   // not read yet
    EXPECT_EQ(w.beeps, 1);
    w.Loaded(kFivePages);
    w.Key('R');                    // 0 turned
    w.Key(VK_RIGHT);
    w.Key('D', Pages::kCtrl);      // 1 twice, the second selected
    w.Key(VK_RIGHT, Pages::kAlt);  // and past 2
    w.Key(VK_END);
    w.Key(VK_DELETE);              // not 4
    w.Key(VK_HOME);
    w.Key('R', Pages::kShift);
    w.Key('R', Pages::kShift);
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    EXPECT_EQ(saved, "0.0@270 0.1 0.2 0.1 0.3");
}

TEST(PageView, DragsAndUndo)
{
    PlainPages plain;
    TempDir dir;
    std::string saved;
    Pages w(Organize({ Pdf(dir, L"a.pdf", 5) }, saved));
    w.Loaded(kFivePages);
    const auto first = w.Cell(0), third = w.Cell(2);
    w.Press(first);
    w.Move({ first.x + 3, first.y });   // not far enough to be a drag
    w.Release({ first.x + 3, first.y });
    w.Press(first);
    w.Move({ third.x + 40, third.y });
    w.Release({ third.x + 40, third.y });   // after the third
    w.Click(w.Cell(0));
    w.Click(w.Cell(1), Pages::kShift);
    w.Key(VK_DELETE);
    w.Key('Z', Pages::kCtrl);
    // A drag that Esc gives up changes nothing, and the window stays.
    w.Press(first);
    w.Move({ third.x + 40, third.y });
    w.Key(VK_ESCAPE);
    ASSERT_TRUE(w.Open());
    w.Release({ third.x + 40, third.y });
    w.Key(VK_RETURN);
    EXPECT_EQ(saved, "0.1 0.2 0.0 0.3 0.4");
}

TEST(PageView, ChangesAreNotThrownAwayUnasked)
{
    PlainPages plain;
    TempDir dir;
    std::string saved;
    Pages w(Organize({ Pdf(dir, L"a.pdf", 5) }, saved));
    w.Loaded(kFivePages);
    w.Key('R');
    w.Key(VK_ESCAPE);
    EXPECT_EQ(w.asked, 1);
    ASSERT_TRUE(w.Open());
    w.discard = true;
    w.Key(VK_ESCAPE);
    EXPECT_FALSE(w.Open());
    EXPECT_TRUE(saved.empty());

    Pages untouched(Organize({ dir / L"a.pdf" }, saved));
    untouched.Loaded(kFivePages);
    untouched.Key(VK_ESCAPE);
    EXPECT_EQ(untouched.asked, 0);
    EXPECT_FALSE(untouched.Open());
}

TEST(PageView, MenusOfferWhatCanBeDone)
{
    PlainPages plain;
    TempDir dir;
    std::string saved;
    Pages w(Organize({ Pdf(dir, L"a.pdf", 5) }, saved));
    w.Loaded(kFivePages);
    w.RightClick(w.Cell(1));
    EXPECT_EQ(w.menu, L"Rotate right\tR; Rotate left\tShift+R; Duplicate\tCtrl+D; Delete\tDel; ");
    w.choose = L"Delete";
    w.RightClick(w.Cell(1));
    w.choose = L"Rotate left";
    w.Key(VK_APPS);   // on the page that has the focus now
    w.Key(VK_RETURN);
    EXPECT_EQ(saved, "0.0 0.2@270 0.3 0.4");

    // There is no picture editor here, so pages can't be edited.
    PageViewRequest edit;
    edit.kind = PageViewKind::Edit;
    edit.files = { dir / L"a.pdf" };
    edit.names = { L"Letter.docx" };
    Pages e(std::move(edit));
    EXPECT_EQ(e.title, L"Edit · Letter.docx");
    e.Loaded(L"5 pages in all");
    e.RightClick(e.Cell(0));
    EXPECT_EQ(e.menu, L"Edit page (grey) >; Revert to the original (grey); ; Rotate right\tR; Rotate left\tShift+R; Duplicate\tCtrl+D; Leave out\tDel; ; View large\tEnter; ");
}

TEST(PageView, FilesAddedComeAfterTheOthers)
{
    PlainPages plain;
    TempDir dir;
    PageViewRequest request;
    request.kind = PageViewKind::Edit;
    request.files = { Pdf(dir, L"a.pdf", 2) };
    std::string saved;
    request.save = [&](PageViewResult result) { saved = std::format("{} files: {}", result.order.size(), Said(result.plan)); };
    Pages w(std::move(request));
    w.Loaded(L"2 pages in all");
    const D2D1_POINT_2F addFiles{ 16 + 56, 820 - chrome::kFooterHeight / 2 };
    w.picks = { dir / L"a.pdf" };
    w.Click(addFiles);
    EXPECT_TRUE(w.Says(L"That PDF is already here. Duplicate (Ctrl+D) copies pages."));
    WriteText(dir / L"bad.pdf", "not a PDF");
    w.picks = { Pdf(dir, L"b.pdf", 3), dir / L"bad.pdf" };
    w.Click(addFiles);
    w.RunUntil([&] { return w.Says(L"5 pages in all"); });
    EXPECT_EQ(w.title, L"Edit 2 PDFs");
    w.Key(VK_RETURN, Pages::kCtrl);
    EXPECT_EQ(saved, "2 files: 0.0 0.1 1.0 1.1 1.2");
}

TEST(MergeView, OrderLeavingOutAndEveryPage)
{
    PlainPages plain;
    TempDir dir;
    std::string done;
    MergeRequest request;
    request.files = { Pdf(dir, L"a.pdf", 2), Pdf(dir, L"b.pdf", 1), Pdf(dir, L"c.pdf", 3) };
    request.done = [&](std::vector<std::wstring> files, PagePlan plan) {
        for (const auto& f : files)
            done += Narrow(FileName(f)) + " ";
        done += Said(plan);
    };
    Pages w(std::move(request));
    w.Loaded(L"6 pages in all");
    w.Key(VK_DOWN, Pages::kAlt);   // b a c
    w.Key(VK_END);
    w.Key(VK_DELETE);              // b a
    w.Key(VK_DELETE);              // a merge needs two
    EXPECT_EQ(w.beeps, 1);

    // Every page: the last goes first, and Back keeps that.
    w.Key('M', Pages::kAlt);
    ASSERT_TRUE(w.pages);
    EXPECT_FALSE(w.shown);
    auto& p = *w.pages;
    EXPECT_EQ(p.title, L"Merge 2 PDFs · every page");
    p.Loaded(L"3 pages in all");
    p.Key(VK_END);
    p.Key(VK_LEFT, Pages::kAlt);
    p.Key(VK_LEFT, Pages::kAlt);
    p.Key(VK_BACK, Pages::kAlt);
    EXPECT_FALSE(p.Open());
    EXPECT_TRUE(w.shown);
    EXPECT_TRUE(w.Says(L"Some pages sit among another file's. Moving a file here puts its pages back together."));
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    EXPECT_EQ(done, "b.pdf a.pdf 1.1 0.0 1.0");
}

TEST(MergeView, EditStartsWithThePages)
{
    PlainPages plain;
    TempDir dir;
    MergeRequest request;
    request.files = { Pdf(dir, L"a.pdf", 2), Pdf(dir, L"b.pdf", 1) };
    request.edit = true;
    bool done = false;
    request.done = [&](std::vector<std::wstring>, PagePlan) { done = true; };
    Pages w(std::move(request));
    ASSERT_TRUE(w.pages);
    EXPECT_FALSE(w.shown);
    w.pages->Loaded(L"3 pages in all");
    w.pages->Key(VK_ESCAPE);   // the list goes with the pages
    EXPECT_FALSE(w.Open());
    EXPECT_FALSE(done);
}
