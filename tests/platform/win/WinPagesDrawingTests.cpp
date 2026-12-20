// The look and behaviour of the PDF editors, the page view and Merge's list, are locked: this opens the real
// windows, sends them what Windows would, and compares what they show with recorded pictures (Pictures.h)
// and what they did with recorded lists (pictures/pages/*.txt). Their pages are the test's own, not Windows'
// PDF renderer's.
#include "EditorChrome.h"
#include "EditorWindows.h"
#include "PdfTestUtil.h"
#include "canvas/EditorWindow.h"
#include "pdf/OrganizeWindow.h"
#include "pdf/PageEdits.h"
#include "pdf/PageRenderer.h"
#include "pdf/PdfEditors.h"

#include <format>

using namespace sd;
using namespace sd::pdf;
using namespace sd::test;

namespace
{
    // ---- The pages ----------------------------------------------------------------------------------

    // What a page looks like, so that a test can tell from one pixel which one it is and how it was asked
    // for: its red is the file's and the page's, its green the size, its blue goes across; a dark corner at
    // the top left shows how it is turned. Every third page is wide.
    uint8_t RedOf(const std::wstring& path, uint32_t page) { return static_cast<uint8_t>(40 + (FileName(path).front() * 31 + page * 53) % 200); }
    uint8_t GreenOf(uint32_t side) { return side <= 250 ? 90 : static_cast<uint8_t>(120 + side % 120); }
    bool Wide(uint32_t page) { return page % 3 == 2; }
    float AspectOf(uint32_t page) { return Wide(page) ? 792.f / 612.f : 612.f / 792.f; }

    class TestPdf final : public IRenderedPdf
    {
    public:
        explicit TestPdf(std::wstring path) : m_path(std::move(path)) {}
        uint32_t PageCount() const override { return 1000; }
        bool PageSize(uint32_t page, double& widthPt, double& heightPt) const override
        {
            widthPt = Wide(page) ? 792 : 612;
            heightPt = Wide(page) ? 612 : 792;
            return true;
        }
        bool Render(uint32_t page, uint32_t w, uint32_t h, Bitmap& out, std::wstring&) const override
        {
            out.width = w;
            out.height = h;
            out.bgra.resize(static_cast<size_t>(w) * h * 4);
            const uint8_t red = RedOf(m_path, page), green = GreenOf(std::max(w, h));
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint8_t* p = &out.bgra[(static_cast<size_t>(y) * w + x) * 4];
                    const bool corner = x < w / 6 && y < h / 6;
                    p[0] = corner ? 20 : static_cast<uint8_t>(60 + x * 120 / w);
                    p[1] = corner ? 20 : green;
                    p[2] = corner ? 20 : red;
                    p[3] = 255;
                }
            return true;
        }

    private:
        std::wstring m_path;
    };

    // Instead of Windows' renderer, while it lives; and the editors open as they do in the app.
    struct TestPages
    {
        RenderHooks renderer = Renderer();
        EditorHooks editors = Editors();
        TestPages()
        {
            Renderer().open = [](const std::wstring& path, std::wstring&) -> std::unique_ptr<IRenderedPdf> { return std::make_unique<TestPdf>(path); };
            InstallEditors();
            canvas::RegisterEditorWindow(&canvas::OpenPictureEditor);
        }
        ~TestPages()
        {
            Renderer() = renderer;
            Editors() = editors;
            canvas::RegisterEditorWindow(nullptr);
        }
    };

    std::wstring Pdf(const TempDir& dir, const wchar_t* name, size_t pages)
    {
        const auto path = dir / name;
        WriteTextPdf(path, std::vector<std::string>(pages, "BT /F1 12 Tf 72 700 Td (A page) Tj ET"));
        return path;
    }

    std::string Said(const PagePlan& plan)
    {
        std::string s;
        for (const auto& ref : plan)
        {
            s += std::format(" {}.{}", ref.file, ref.page);
            if (ref.rotation)
                s += std::format("@{}", ref.rotation);
            if (!ref.edited.empty())
                s += std::format("[{}]", Narrow(FileName(ref.edited)));
        }
        return s;
    }

    // ---- Where things are (DIPs) --------------------------------------------------------------------

    constexpr float kCellW = 164.f, kCellH = 204.f, kToolbar = 56.f, kMargin = 16.f;

    struct Pages
    {
        EditorWindow& window;
        bool organize;
        float w = 0, h = 0, scale = 1, scroll = 0;
        bool big = false;

        void Size(float width, float height, UINT dpi = 96)
        {
            w = width;
            h = height;
            scale = static_cast<float>(dpi) / 96.f;
            window.Size(width, height, dpi);
        }
        float Top() const { return organize ? kToolbar : kToolbar + 22.f; }
        float Bottom() const { return h - chrome::kFooterHeight; }
        float PreviewWidth() const { return std::clamp((w - 2 * kMargin) * 0.4f, 300.f, 620.f); }
        float GridWidth() const { return organize ? w - 2 * kMargin : w - 2 * kMargin - PreviewWidth() - 12.f; }
        // The middle of the cell's page.
        D2D1_POINT_2F Cell(size_t i) const
        {
            const auto columns = std::max<size_t>(1, static_cast<size_t>(GridWidth() / kCellW));
            const float left = kMargin + (GridWidth() - static_cast<float>(columns) * kCellW) / 2;
            return { left + static_cast<float>(i % columns) * kCellW + kCellW / 2, Top() + static_cast<float>(i / columns) * kCellH + 80.f - scroll };
        }
        D2D1_RECT_F PreviewBox() const { return { (big ? kMargin : w - kMargin - PreviewWidth()) + 16.f, Top() + 38.f, w - kMargin - 16.f, Bottom() - 52.f }; }

        bool Shows(D2D1_POINT_2F at, uint8_t red, uint8_t green) const
        {
            const Picture now = window.Shown();
            // A little off the middle, where a page that isn't there yet has its number.
            const auto x = static_cast<size_t>(std::lround((at.x + 22) * scale)), y = static_cast<size_t>(std::lround((at.y + 30) * scale));
            if (x >= now.w || y >= now.h)
                return false;
            const BYTE* p = &now.px[(y * now.w + x) * 4];
            return std::abs(p[2] - red) <= 2 && std::abs(p[1] - green) <= 2;
        }
        // Until the pages of `plan` that are on screen are, and the large preview of `focus` in its size.
        void Ready(const std::vector<std::pair<std::wstring, uint32_t>>& plan, size_t focus = 0, int turned = 0)
        {
            if (!big)
                for (size_t i = 0; i < plan.size(); ++i)
                    if (const auto at = Cell(i); at.y > Top() && at.y + 34 < Bottom())
                        window.Until([&] { return Shows(at, RedOf(plan[i].first, plan[i].second), 90); });
            if (organize)
                return;
            const auto box = PreviewBox();
            const auto& [path, page] = plan[focus];
            const auto side = PreviewSide(AspectOf(page), turned, box.right - box.left, box.bottom - box.top, scale);
            window.Until([&, &file = path, number = page] { return Shows({ (box.left + box.right) / 2, (box.top + box.bottom) / 2 }, RedOf(file, number), GreenOf(side)); });
        }
        void Click(D2D1_POINT_2F p) { window.Click(p.x, p.y); }
        // The buttons at the bottom right, from the right: 0 is Save.
        D2D1_POINT_2F Footer(int n, float save) const
        {
            return { n == 0 ? w - kMargin - save / 2 : w - kMargin - save - 8.f - 52.f - static_cast<float>(n - 1) * 112.f, h - chrome::kFooterHeight / 2 };
        }
        D2D1_POINT_2F EditButton() const { return { w - kMargin - 84 - 8 - 62, kToolbar / 2 }; }
        D2D1_POINT_2F RevertButton() const { return { w - kMargin - 42, kToolbar / 2 }; }
    };

    std::vector<std::pair<std::wstring, uint32_t>> All(const std::vector<std::pair<std::wstring, uint32_t>>& files)
    {
        std::vector<std::pair<std::wstring, uint32_t>> pages;
        for (const auto& [path, count] : files)
            for (uint32_t p = 0; p < count; ++p)
                pages.emplace_back(path, p);
        return pages;
    }

    void Add(Log& log, const char* what, const std::vector<std::string>& menus)
    {
        for (const auto& m : menus)
            log.push_back(std::format("{}: {}", what, m));
    }

    // The window that opens next.
    std::unique_ptr<EditorWindow> Next(EditorWindow& from)
    {
        std::unique_ptr<EditorWindow> next;
        from.Until([&] {
            next = std::make_unique<EditorWindow>(L"pages");
            return next->Open();
        });
        return next;
    }
}

TEST(PagesDrawing, OrganizeLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestPages pages;
    TempDir dir;
    Log log;
    const auto report = Pdf(dir, L"report.pdf", 14);
    EditorWindow w(L"pages", [&] {
        Editors().organize(nullptr, { report }, [&](PagePlan plan) { log.push_back("save" + Said(plan)); });
        return true;
    });
    ASSERT_TRUE(w.Open());
    Pages at{ w, true };
    at.Size(900, 640);
    w.Check(L"organize-opening");
    at.Ready(All({ { report, 14 } }));
    w.Check(L"organize");
    w.Check(L"organize-dark", true);
    w.Move(kMargin + 112 + 56, kToolbar / 2);   // over Rotate right
    w.Check(L"organize-hover");

    w.Key(VK_RIGHT);
    w.Key(VK_RIGHT);
    w.Key(VK_RIGHT, false, true);
    w.Check(L"organize-keys");
    w.Key('R');
    w.Key('D', true);
    w.Check(L"organize-changed");
    w.Key('R', false, true);
    w.Key(VK_LEFT, true);   // moved with the keyboard
    w.AltKey(VK_DOWN);
    w.Check(L"organize-moved");

    const auto first = at.Cell(0), eighth = at.Cell(7);
    w.Move(first.x, first.y);
    w.Down(first.x, first.y);
    w.Move(first.x + 3, first.y);   // not a drag yet
    w.Move(eighth.x - 30, eighth.y);
    w.Check(L"organize-dragging");
    w.Up(eighth.x - 30, eighth.y);
    w.Check(L"organize-dropped");
    w.Down(first.x, first.y);
    w.Move(at.Cell(4).x + 60, first.y);   // after the last of its row
    w.Check(L"organize-row-end");
    w.Key(VK_ESCAPE);   // gives the drag up
    ASSERT_TRUE(w.Open());
    w.Up(at.Cell(4).x, first.y);

    w.ClickWith(VK_CONTROL, at.Cell(5).x, at.Cell(5).y);
    w.ClickWith(VK_CONTROL, at.Cell(8).x, at.Cell(8).y);
    w.Check(L"organize-picked");
    w.ClickWith(VK_SHIFT, at.Cell(6).x, at.Cell(6).y);
    w.Key(VK_DELETE);
    w.Check(L"organize-deleted");
    w.Key('Z', true);
    w.Key('A', true);
    w.Check(L"organize-all");
    w.Wheel(first.x, first.y, -3);
    w.Check(L"organize-scrolled");
    w.Wheel(first.x, first.y, 9);

    Add(log, "menu", w.Menu([&] { w.RightClick(at.Cell(1).x, at.Cell(1).y); }, {}));
    w.Click(at.Cell(2).x, at.Cell(2).y);
    Add(log, "duplicate", w.Menu([&] { w.RightClick(at.Cell(1).x, at.Cell(1).y); }, { { VK_DOWN, VK_DOWN, VK_DOWN, VK_RETURN } }));
    Add(log, "keyboard", w.Menu([&] { w.Key(VK_APPS); }, { { VK_DOWN, VK_RETURN } }));
    w.Check(L"organize-from-menu");

    at.Size(900, 640, 144);
    w.Check(L"organize-150");
    at.Size(560, 400);
    w.Check(L"organize-smallest");
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    CheckLog(L"pages", L"organize", log);
}

TEST(PagesDrawing, EveryPageLeftOutLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestPages pages;
    TempDir dir;
    const auto report = Pdf(dir, L"report.pdf", 2);
    const auto notes = Pdf(dir, L"notes.pdf", 1);
    bool saved = false;
    EditorWindow w(L"pages", [&] {
        Editors().organize(nullptr, { report, notes }, [&](PagePlan) { saved = true; });
        return true;
    });
    ASSERT_TRUE(w.Open());
    Pages at{ w, true };
    at.Size(700, 500);
    at.Ready(All({ { report, 2 }, { notes, 1 } }));
    w.Check(L"organize-two-files");
    w.Key('A', true);
    w.Key(VK_DELETE);
    w.Check(L"organize-empty");
    w.Key(VK_RETURN);   // nothing to save
    EXPECT_TRUE(w.Open());
    w.Key('Z', true);
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    EXPECT_TRUE(saved);

    // Nothing changed: Esc just leaves.
    saved = false;
    EditorWindow again(L"pages", [&] {
        Editors().organize(nullptr, { report }, [&](PagePlan) { saved = true; });
        return true;
    });
    ASSERT_TRUE(again.Open());
    again.Key(VK_ESCAPE);
    EXPECT_FALSE(again.Open());
    EXPECT_FALSE(saved);
}

TEST(PagesDrawing, EditLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestPages pages;
    TempDir dir;
    Log log;
    const auto report = Pdf(dir, L"report.pdf", 5), notes = Pdf(dir, L"notes.pdf", 3);
    const auto all = All({ { report, 5 }, { notes, 3 } });
    std::wstring folder;
    EditorWindow w(L"pages", [&] {
        Editors().merge(nullptr, { report, notes }, {}, true, [&](std::vector<std::wstring> files, PagePlan plan) {
            std::string names;
            for (const auto& f : files)
                names += " " + Narrow(FileName(f));
            log.push_back("done" + names + ":" + Said(plan));
            for (const auto& ref : plan)
                if (!ref.edited.empty())
                    folder = std::filesystem::path(ref.edited).parent_path().wstring();
        });
        return true;
    });
    ASSERT_TRUE(w.Open());
    Pages at{ w, false };
    at.Size(1240, 820);
    w.Check(L"edit-opening");
    at.Ready(all);
    w.Check(L"edit");
    w.Check(L"edit-dark", true);
    w.Key(VK_RIGHT);
    w.Key(VK_RIGHT);
    at.Ready(all, 2);
    w.Check(L"edit-wide");
    w.Key('R');
    at.Ready(all, 2, 90);
    w.Check(L"edit-turned");

    w.Key(VK_RETURN);
    at.big = true;
    at.Ready(all, 2, 90);
    w.Check(L"edit-large");
    w.Key(VK_RIGHT);
    at.Ready(all, 3);
    w.Check(L"edit-large-next");
    w.Wheel(600, 400, 1);
    w.Click((kMargin + at.w - kMargin) / 2 + 104, at.Bottom() - 22);   // Next
    w.Key(VK_ESCAPE);
    at.big = false;
    at.Ready(all, 3);
    w.Check(L"edit-back");
    w.DoubleClick(at.Cell(1).x, at.Cell(1).y);
    at.big = true;
    at.Ready(all, 1);
    w.Check(L"edit-double-click");
    w.DoubleClick(600, 400);
    at.big = false;

    at.Size(1240, 820, 144);
    at.Ready(all, 1);
    w.Check(L"edit-150");
    at.Size(760, 500);
    at.Ready(all, 1);
    w.Check(L"edit-smallest");
    at.Size(1240, 820);
    at.Ready(all, 1);

    Add(log, "menu", w.Menu([&] { w.RightClick(at.Cell(1).x, at.Cell(1).y); }, {}));
    EXPECT_TRUE(w.Menu([&] { w.RightClick(1000, 400); }, {}).empty());   // on the preview: none

    // A part of the page is covered, in the picture editor.
    Add(log, "edit", w.Menu([&] { at.Click(at.EditButton()); }, { { VK_DOWN, VK_RETURN } }));
    w.Check(L"edit-editing");
    auto editor = Next(w);
    ASSERT_TRUE(editor->Open());
    Pages in{ *editor, true };
    in.Size(1000, 700);
    const float x = (1000 - chrome::kPanelWidth) / 2, y = (chrome::kToolBarHeight + 700 - chrome::kFooterHeight) / 2;
    editor->Until([&] { return in.Shows({ x, y }, RedOf(report, 1), GreenOf(2200)); });
    editor->Move(x - 60, y - 40);
    editor->Down(x - 60, y - 40);
    editor->Move(x + 60, y + 40);
    editor->Up(x + 60, y + 40);
    editor->Key(VK_RETURN);
    w.Until([&] { return !editor->Open(); });
    auto edited = all;
    edited[1] = { dir / L"edit 1-1.pdf", 0 };
    at.Ready(edited, 1);
    w.Check(L"edit-edited");
    Add(log, "edited", w.Menu([&] { w.RightClick(at.Cell(1).x, at.Cell(1).y); }, {}));
    at.Click(at.RevertButton());
    at.Ready(all, 1);
    w.Check(L"edit-reverted");
    w.Key('Z', true);
    at.Ready(edited, 1);

    // Left without a change.
    Add(log, "again", w.Menu([&] { at.Click(at.EditButton()); }, { { VK_DOWN, VK_DOWN, VK_RETURN } }));
    editor = Next(w);
    ASSERT_TRUE(editor->Open());
    editor->Key(VK_ESCAPE);
    EXPECT_FALSE(editor->Open());
    w.Run();
    w.Check(L"edit-left");

    w.Key(VK_RETURN, true);
    EXPECT_FALSE(w.Open());
    CheckLog(L"pages", L"edit", log);
    if (!folder.empty())
        RemoveEditFolder(folder);
}

TEST(PagesDrawing, MergeLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestPages pages;
    TempDir dir;
    Log log;
    const auto a = Pdf(dir, L"Annual report with a name that is much too long for the width of this list.pdf", 4), b = Pdf(dir, L"notes.pdf", 1);
    const auto c = dir / L"broken.pdf";
    WriteText(c, "not a PDF");
    const auto done = [&](std::vector<std::wstring> files, PagePlan plan) {
        std::string names;
        for (const auto& f : files)
            names += " " + Narrow(FileName(f).substr(0, 6));
        log.push_back("done" + names + ":" + Said(plan));
    };
    EditorWindow w(L"pages", [&] {
        Editors().merge(nullptr, { a, b, c }, {}, false, done);
        return true;
    });
    ASSERT_TRUE(w.Open());
    constexpr float kW = 560, kH = 460;
    w.Size(kW, kH);
    w.Check(L"merge-counting");
    const auto row = [](int i) { return 56.f + static_cast<float>(i) * 50.f + 25.f; };
    w.UntilDrawn({ { 80, row(0) + 2, 160, row(0) + 14 }, { 80, row(1) + 2, 160, row(1) + 14 }, { 80, row(2) + 2, 160, row(2) + 14 } });
    w.Check(L"merge");
    w.Check(L"merge-dark", true);
    w.Key(VK_DOWN);
    w.AltKey(VK_DOWN);
    w.Check(L"merge-moved");
    w.Move(200, row(0));
    w.Down(200, row(0));
    w.Move(200, row(0) + 3);
    w.Move(200, row(2) + 20);
    w.Check(L"merge-dragging");
    w.Up(200, row(2) + 20);
    w.Check(L"merge-dropped");
    w.Key(VK_HOME);
    w.Key(VK_DELETE);   // the one that can't be read
    w.Key(VK_DELETE);   // a merge needs two
    w.Check(L"merge-two");
    w.Size(kW, kH, 144);
    w.Check(L"merge-150");
    w.Size(380, 300);
    w.Check(L"merge-smallest");
    w.Size(kW, kH);

    // More...: every page, where one goes among another file's; Back, and the list says so.
    w.AltKey('M');
    EditorWindow p(L"pages");
    ASSERT_TRUE(p.Open());
    Pages at{ p, false };
    at.Size(1240, 820);
    auto all = All({ { b, 1 }, { a, 4 } });
    at.Ready(all);
    p.Check(L"merge-pages");
    const auto from = at.Cell(0), to = at.Cell(2);
    p.Down(from.x, from.y);
    p.Move(to.x + 30, to.y);
    p.Check(L"merge-pages-dragging");
    p.Up(to.x + 30, to.y);
    p.Key(VK_END);
    p.Key(VK_DELETE);
    at.Click(at.Footer(2, 152));   // Back
    EXPECT_FALSE(p.Open());
    ASSERT_TRUE(w.Open());
    w.Check(L"merge-back");
    w.Key(VK_HOME);
    w.AltKey(VK_DOWN);
    w.Check(L"merge-regrouped");
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    CheckLog(L"pages", L"merge", log);
}

TEST(PagesDrawing, EditOfOneDocumentLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestPages pages;
    TempDir dir;
    Log log;
    const auto laidOut = Pdf(dir, L"laid out.pdf", 3);
    EditorWindow w(L"pages", [&] {
        Editors().merge(nullptr, { laidOut }, { L"Letter.docx" }, true, [&](std::vector<std::wstring> files, PagePlan plan) { log.push_back(std::format("done {}:{}", files.size(), Said(plan))); });
        return true;
    });
    ASSERT_TRUE(w.Open());
    wchar_t title[200]{};
    GetWindowTextW(w.Handle(), title, 200);
    log.push_back("title " + Narrow(title));
    Pages at{ w, false };
    at.Size(1000, 700);
    const auto all = All({ { laidOut, 3 } });
    at.Ready(all);
    w.Check(L"edit-one");
    w.Key(VK_SPACE, true);
    w.Key(VK_END);
    w.Key('R', false, true);
    at.Ready(all, 2, 270);
    w.Check(L"edit-one-turned", true);
    at.Click(at.Footer(0, 104));
    EXPECT_FALSE(w.Open());
    CheckLog(L"pages", L"edit-one", log);
}
