#include "CountingPainter.h"
#include "TestUtil.h"
#include "shelf/ShelfCore.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>

using namespace sd;
using namespace sd::test;
using shelf::Edge;
using shelf::Hit;
using shelf::Part;

// What the Float shelf does (ShelfCore.h), the same on every platform: its files and lists, its buttons,
// keys and menu, and how it comes, goes and folds.
namespace
{
    using Files = std::vector<std::wstring>;

    // A shelf with no window, on a screen of 1000 x 800: what it asks of one is written down.
    struct TestShelf final : ShelfCore
    {
        explicit TestShelf(const TempDir& dir, bool pins = true) : ShelfCore(dir / L"shelf.json", pins)
        {
            m_worker = std::make_unique<JobQueue>(1);
        }
        ~TestShelf() { m_worker.reset(); }

        bool Ready() const override { return true; }
        Painter& Paint() override { return painter; }
        void Refresh() override
        {
            m_motion = motion;
            m_work = { 0.f, 0.f, 1000.f, 800.f };
            m_thumbPx = 37;
            if (m_h <= 0.f)
                m_h = shelf::PanelHeight(m_metrics, Shape(Entries()));
            if (!m_placed)
            {
                const auto to = m_place.value_or(shelf::Place{});
                const auto b = shelf::PlaceIn(to, m_work, m_metrics.width, m_h);
                if (m_pins)
                    m_edge = to.edge;
                m_x = b.left;
                m_y = b.top;
                m_placed = true;
            }
        }
        void Appear() override { onScreen = true; }
        void Leave() override { ++left; }
        void Animate() override {}
        void FoldLater(unsigned ms) override { fold = ms; }
        void Post(std::function<void()> run) override
        {
            std::scoped_lock lock(mutex);
            posted.push_back(std::move(run));
            more.notify_one();
        }
        FileLook LookAt(const std::wstring& path, unsigned px, std::stop_token) const override
        {
            FileLook look;
            look.exists = !gone.contains(path);
            look.folder = path.ends_with(L"folder");
            look.size = 2048;
            if (path.ends_with(L".png"))
                look.pixels = { std::vector<uint32_t>(size_t{ px } * px, 0xFF00FF00u), px, px };
            return look;
        }
        bool IsGone(const std::wstring& path) const override { return gone.contains(path); }
        void Open(const Files& files) override { opened.push_back(files); }
        void ShowInFolder(const Files& files) override { shownInFolder.push_back(files); }
        void DragOut(const Files& files) override { draggedOut.push_back(files); }
        bool ToClipboard(const Files& files) override
        {
            copied = files;
            return clipboard;
        }
        void PictureToClipboard(const std::wstring& file) override { picture = file; }

        // Everything the worker has been asked for so far has come back.
        void Settle()
        {
            for (;;)
            {
                std::unique_lock lock(mutex);
                if (posted.empty() && !more.wait_for(lock, std::chrono::milliseconds(m_worker->Busy() ? 10000 : 1), [&] { return !posted.empty(); }))
                {
                    if (m_worker->Busy() == 0 && posted.empty())
                        return;
                    continue;
                }
                auto run = std::move(posted.front());
                posted.pop_front();
                lock.unlock();
                run();
            }
        }
        // As frames would; false when it never settled.
        bool Run()
        {
            for (int i = 0; i < 1000; ++i)
                if (!Advance(16.f))
                    return true;
            return false;
        }
        void ClickOn(Part part, size_t index = 0, bool ctrl = false, bool shift = false)
        {
            const auto layout = CurrentLayout();
            shelf::Box b;
            switch (part)
            {
            case Part::DropDown: b = layout.dropDown; break;
            case Part::Pin: b = layout.pin; break;
            case Part::Clear: b = layout.clear; break;
            case Part::Close: b = layout.close; break;
            case Part::Footer: b = layout.footer; break;
            default:
                for (const auto& r : layout.rows)
                    if (r.index == index)
                        b = part == Part::Item ? r.thumb : shelf::ButtonBox(r, part);
            }
            const Hit hit = HitAt((b.left + b.right) / 2.f, (b.top + b.bottom) / 2.f);
            EXPECT_EQ(hit, (Hit{ part, index }));
            Click(hit, ctrl, shift);
        }
        void Key(UINT vk, bool ctrl = false, bool shift = false) { OnKey(vk, ctrl, shift); }

        Files Items() const { return PathsIn(m_items); }
        Files Pinned() const { return PathsIn(m_pinned); }
        Files RecentOnes() const { return PathsIn(m_recent); }
        static Files PathsIn(const std::vector<Item>& items)
        {
            Files paths;
            for (const auto& i : items)
                paths.push_back(i.path);
            return paths;
        }
        std::vector<size_t> Selected() const { return m_selection.Indices(); }
        std::vector<std::wstring> MenuTexts(const Menu& menu) const
        {
            std::vector<std::wstring> texts;
            for (const auto& e : menu.entries)
                texts.push_back(e.id ? (e.enabled ? e.text : L"(" + e.text + L")") : L"-");
            return texts;
        }
        void Pick(Hit hit, std::wstring_view text)
        {
            const auto menu = MenuFor(hit);
            const auto it = std::find_if(menu.entries.begin(), menu.entries.end(), [&](const MenuEntry& e) { return e.text == text; });
            ASSERT_NE(it, menu.entries.end()) << Narrow(std::wstring(text));
            RunMenu(menu, it->id);
        }

        using ShelfCore::CheckFiles;
        using ShelfCore::CurrentLayout;
        using ShelfCore::Dragged;
        using ShelfCore::Draw;
        using ShelfCore::FilesOver;
        using ShelfCore::HitAt;
        using ShelfCore::KeyHit;
        using ShelfCore::MenuFor;
        using ShelfCore::PointerLeft;
        using ShelfCore::Restore;
        using ShelfCore::RunMenu;
        using ShelfCore::Scroll;
        using ShelfCore::ShowNote;
        using ShelfCore::Tip;
        using ShelfCore::WantOpen;
        using ShelfCore::m_active;
        using ShelfCore::m_dropDown;
        using ShelfCore::m_dropHover;
        using ShelfCore::m_edge;
        using ShelfCore::m_focus;
        using ShelfCore::m_hover;
        using ShelfCore::m_items;
        using ShelfCore::m_keyPart;
        using ShelfCore::m_note;
        using ShelfCore::m_open;
        using ShelfCore::m_presence;
        using ShelfCore::m_press;
        using ShelfCore::m_rowButton;
        using ShelfCore::m_scroll;
        using ShelfCore::m_visible;

        CountingPainter painter;
        bool motion = false, onScreen = false, clipboard = true;
        int left = 0;
        unsigned fold = 0;
        std::set<std::wstring> gone;   // set while the worker is idle
        std::vector<Files> opened, shownInFolder, draggedOut;
        Files copied;
        std::wstring picture;

        std::mutex mutex;
        std::condition_variable more;
        std::deque<std::function<void()>> posted;
    };

    const Files kThree = { L"/pics/a.png", L"/docs/b.txt", L"/docs/folder" };
}

TEST(ShelfCore, FilesComeBackAfterARestart)
{
    TempDir dir;
    {
        TestShelf s(dir);
        s.Restore();
        EXPECT_TRUE(s.IsOn());   // a first run: at the screen's right edge, empty and folded
        EXPECT_TRUE(s.m_visible);
        EXPECT_EQ(s.m_edge, Edge::Right);
        s.Add(kThree);
        s.Add({ L"/docs/b.txt", L"/new.txt" });   // one that is there already moves up
        EXPECT_EQ(s.Items(), (Files{ L"/docs/b.txt", L"/new.txt", L"/pics/a.png", L"/docs/folder" }));
        EXPECT_EQ(s.fold, 1800u);   // open a moment, so what arrived is seen
        const auto said = s.Float({ L"/one.txt" });
        EXPECT_TRUE(said.ok);
        EXPECT_EQ(said.message, L"one.txt on the Float shelf");
        EXPECT_EQ(s.Float({ L"/1.txt", L"/2.txt" }).message, L"2 items on the Float shelf");
    }
    TestShelf s(dir);
    s.Restore();
    EXPECT_EQ(s.Items(), (Files{ L"/1.txt", L"/2.txt", L"/one.txt", L"/docs/b.txt", L"/new.txt", L"/pics/a.png", L"/docs/folder" }));
}

TEST(ShelfCore, SwitchedOffItHidesAndKeepsItsFiles)
{
    TempDir dir;
    {
        TestShelf s(dir);
        s.motion = true;
        s.Restore();
        s.Add(kThree);
        EXPECT_TRUE(s.Run());
        s.ClickOn(Part::Close);
        EXPECT_FALSE(s.IsOn());
        EXPECT_EQ(s.left, 1);
        EXPECT_TRUE(s.m_visible);   // on its way out
        EXPECT_TRUE(s.Run());
        EXPECT_FALSE(s.m_visible);
        EXPECT_EQ(s.Items(), kThree);
    }
    TestShelf s(dir);
    s.Restore();
    EXPECT_FALSE(s.onScreen);
    s.SwitchOn(true);
    EXPECT_TRUE(s.onScreen);
    EXPECT_EQ(s.Items(), kThree);
    s.SwitchOn(false);
    s.Run();
    s.Add({ L"/new.txt" });   // a file switches it back on
    EXPECT_TRUE(s.IsOn());
    EXPECT_TRUE(s.m_visible);
}

TEST(ShelfCore, TheHeaderButtons)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.Add(kThree);
    s.Run();
    s.ClickOn(Part::Pin);   // off the edge
    EXPECT_EQ(s.m_edge, Edge::None);
    s.ClickOn(Part::Pin);   // and back to the nearest
    EXPECT_EQ(s.m_edge, Edge::Right);
    s.ClickOn(Part::DropDown);
    EXPECT_TRUE(s.m_dropDown);
    EXPECT_EQ(s.CurrentLayout().clear.Width(), 0.f);   // its lists have no Clear all
    s.ClickOn(Part::DropDown);
    EXPECT_FALSE(s.m_dropDown);
    s.ClickOn(Part::Clear);
    EXPECT_TRUE(s.Items().empty());
    EXPECT_TRUE(s.m_visible);   // empty, it stays: files can be dropped on it
}

TEST(ShelfCore, ARowsButtons)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.Add(kThree);
    s.Run();
    s.ClickOn(Part::Open, 1);
    EXPECT_EQ(s.opened, std::vector<Files>{ { L"/docs/b.txt" } });
    s.ClickOn(Part::Item, 0);
    s.ClickOn(Part::Item, 2, true);
    s.ClickOn(Part::Reveal, 2);   // part of the selection: all of it
    EXPECT_EQ(s.shownInFolder, (std::vector<Files>{ { L"/pics/a.png", L"/docs/folder" } }));
    s.ClickOn(Part::PinItem, 1);
    EXPECT_EQ(s.Pinned(), Files{ L"/docs/b.txt" });
    s.ClickOn(Part::Remove, 1);
    EXPECT_EQ(s.Items(), (Files{ L"/pics/a.png", L"/docs/folder" }));
    EXPECT_EQ(s.Selected(), (std::vector<size_t>{ 0, 1 }));   // still the same two
    EXPECT_EQ(s.Pinned(), Files{ L"/docs/b.txt" });           // pinned, it stays there
}

TEST(ShelfCore, PinnedAndRecent)
{
    TempDir dir;
    for (const wchar_t* name : { L"1.webp", L"2.webp", L"3.webp" })
        WriteText(dir / name, "x");
    const Files outputs = { dir / L"1.webp", dir / L"not there.webp", dir / L"2.webp", dir / L"3.webp" };
    {
        TestShelf s(dir);
        s.Restore();
        s.SetRecentSource([&](size_t limit) {
            EXPECT_GE(limit, outputs.size());
            return outputs;
        });
        s.Add(kThree);
        s.Run();
        s.ClickOn(Part::PinItem, 0);
        s.ClickOn(Part::DropDown);
        s.Settle();
        s.Run();
        EXPECT_EQ(s.RecentOnes(), (Files{ dir / L"1.webp", dir / L"2.webp", dir / L"3.webp" }));
        // Pinned, a.png, Recent conversions, 1, 2, 3.
        EXPECT_EQ(s.m_focus, 1u);
        s.ClickOn(Part::Open, 4);
        EXPECT_EQ(s.opened.back(), Files{ dir / L"2.webp" });
        s.ClickOn(Part::Remove, 4);
        EXPECT_EQ(s.RecentOnes(), (Files{ dir / L"1.webp", dir / L"3.webp" }));
        EXPECT_TRUE(std::filesystem::exists(dir / L"2.webp"));   // only off the list
        s.ClickOn(Part::PinItem, 3);                             // a conversion can be pinned too
        s.Run();
        EXPECT_EQ(s.Pinned(), (Files{ dir / L"1.webp", L"/pics/a.png" }));
        s.ClickOn(Part::Remove, 2);
        EXPECT_EQ(s.Pinned(), Files{ dir / L"1.webp" });
    }
    TestShelf s(dir);
    s.Restore();
    s.SetRecentSource([&](size_t) { return outputs; });
    EXPECT_EQ(s.Pinned(), Files{ dir / L"1.webp" });
    s.SwitchOn(true);
    s.Run();
    s.ClickOn(Part::DropDown);
    s.Settle();
    EXPECT_EQ(s.RecentOnes(), (Files{ dir / L"1.webp", dir / L"3.webp" }));   // what was taken off stays off
}

TEST(ShelfCore, WhatIsThereAndWhatIsGone)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.Add(kThree);
    s.Settle();
    s.Run();
    EXPECT_EQ(s.m_items[0].detail, L"2 KB · pics");
    EXPECT_NE(s.m_items[0].picture, nullptr);
    EXPECT_EQ(s.m_items[1].detail, L"2 KB · docs");
    EXPECT_EQ(s.m_items[1].picture, nullptr);
    EXPECT_EQ(s.m_items[2].detail, L"Folder · docs");
    EXPECT_TRUE(s.m_items[2].folder);
    s.ClickOn(Part::PinItem, 1);
    s.Settle();

    s.gone = { L"/docs/b.txt" };
    s.CheckFiles();
    s.Settle();
    EXPECT_EQ(s.Items(), (Files{ L"/pics/a.png", L"/docs/folder" }));
    EXPECT_TRUE(s.Pinned().empty());
    // One that is gone before it was ever looked at.
    s.gone = { L"/lost.png" };
    s.Add({ L"/lost.png", L"/found.png" });
    s.Settle();
    EXPECT_EQ(s.Items(), (Files{ L"/found.png", L"/pics/a.png", L"/docs/folder" }));
    EXPECT_EQ(shelf::Load(dir / L"shelf.json").items, s.Items());
}

TEST(ShelfCore, KeysGoThroughTheRowsAndTheirButtons)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.Add(kThree);
    s.Run();
    s.m_active = true;
    s.Key(VK_DOWN);
    EXPECT_EQ(s.m_focus, 1u);
    EXPECT_EQ(s.Selected(), std::vector<size_t>{ 1 });
    s.Key(VK_DOWN, false, true);
    EXPECT_EQ(s.Selected(), (std::vector<size_t>{ 1, 2 }));
    s.Key(VK_DOWN);   // no further than the last
    EXPECT_EQ(s.m_focus, 2u);
    s.Key(VK_HOME);
    EXPECT_EQ(s.m_focus, 0u);
    s.Key(VK_RETURN);
    EXPECT_EQ(s.opened.back(), Files{ L"/pics/a.png" });

    s.Key(VK_RIGHT);
    s.Key(VK_RIGHT);
    s.Key(VK_RIGHT);
    EXPECT_EQ(s.m_rowButton, 2);
    s.Key(VK_SPACE);   // Show in folder
    EXPECT_EQ(s.shownInFolder.back(), Files{ L"/pics/a.png" });
    s.Key(VK_LEFT);
    s.Key(VK_LEFT);
    s.Key(VK_SPACE);
    EXPECT_EQ(s.Pinned(), Files{ L"/pics/a.png" });
    s.Key('P');
    EXPECT_TRUE(s.Pinned().empty());

    s.Key('A', true);
    EXPECT_EQ(s.Selected().size(), 3u);
    s.Key('C', true);
    EXPECT_EQ(s.copied, kThree);
    EXPECT_EQ(s.m_note, L"Copied 3 files, paste them into a folder or an app");
    s.Key(VK_ESCAPE);
    EXPECT_TRUE(s.Selected().empty());
    s.Run();
    EXPECT_EQ(s.m_open, 0.f);   // folded away
    s.Key(VK_END);              // any key opens it
    s.Run();
    EXPECT_EQ(s.m_open, 1.f);
    s.Key(VK_DELETE);
    EXPECT_EQ(s.Items(), (Files{ L"/pics/a.png", L"/docs/b.txt" }));
}

TEST(ShelfCore, TabGoesThroughTheHeader)
{
    TempDir dir;
    for (const bool pins : { true, false })
    {
        TestShelf s(dir, pins);
        s.Restore();
        s.Add(kThree);
        std::vector<Part> stops;
        for (int i = 0; i < 5; ++i)
        {
            s.Key(VK_TAB);
            stops.push_back(s.m_keyPart);
        }
        if (pins)
            EXPECT_EQ(stops, (std::vector<Part>{ Part::DropDown, Part::Pin, Part::Clear, Part::Close, Part::None }));
        else
            EXPECT_EQ(stops, (std::vector<Part>{ Part::DropDown, Part::Clear, Part::Close, Part::None, Part::DropDown }));
        s.m_keyPart = Part::None;
        s.Key(VK_TAB, false, true);
        EXPECT_EQ(s.m_keyPart, Part::Close);
        s.m_keyPart = Part::Clear;
        s.Key(VK_RETURN);
        EXPECT_TRUE(s.Items().empty());
        EXPECT_EQ(s.m_keyPart, pins ? Part::Pin : Part::Close);   // Clear all went with the last file
    }
}

TEST(ShelfCore, ItsMenus)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    EXPECT_EQ(s.MenuTexts(s.MenuFor({})), (Files{ L"Un&pin from the edge", L"(C&lear all)", L"-", L"Cl&ose the shelf" }));
    s.Add(kThree);
    s.Run();
    EXPECT_EQ(s.MenuTexts(s.MenuFor({ Part::Item, 1 })),
              (Files{ L"&Open", L"Show in &folder", L"&Copy\tCtrl+C", L"Pi&n\tP", L"&Remove from the shelf\tDel", L"-", L"Un&pin from the edge", L"C&lear all", L"-",
                      L"Cl&ose the shelf" }));
    EXPECT_EQ(s.Selected(), std::vector<size_t>{ 1 });   // the row it is for
    s.Key('A', true);
    const auto all = s.MenuFor({ Part::Remove, 1 });
    EXPECT_EQ(all.entries.front().text, L"&Open 3 items");
    EXPECT_EQ(all.files, kThree);
    s.Pick({ Part::Item, 1 }, L"Show in &folder");
    EXPECT_EQ(s.shownInFolder.back(), kThree);
    s.Key(VK_HOME);
    s.Pick({ Part::Item, 0 }, L"&Copy\tCtrl+C");
    EXPECT_EQ(s.copied, Files{ L"/pics/a.png" });
    EXPECT_EQ(s.picture, L"/pics/a.png");
    EXPECT_EQ(s.m_note, L"Copied, paste the picture into a chat or the file into a folder");
    s.Pick({ Part::Item, 0 }, L"Pi&n\tP");
    s.Pick({ Part::Item, 0 }, L"&Remove from the shelf\tDel");
    EXPECT_EQ(s.Items(), (Files{ L"/docs/b.txt", L"/docs/folder" }));
    s.ClickOn(Part::DropDown);
    s.Pick({ Part::Item, 1 }, L"&Remove from Pinned\tDel");
    EXPECT_TRUE(s.Pinned().empty());
    s.Pick({}, L"Un&pin from the edge");
    EXPECT_EQ(s.m_edge, Edge::None);
    s.Pick({}, L"Cl&ose the shelf");
    EXPECT_FALSE(s.IsOn());

    // The keyboard's: for the row it is on, or the shelf's own from the header.
    TestShelf keys(dir);
    keys.Restore();
    keys.SwitchOn(true);
    EXPECT_EQ(keys.KeyHit(), (Hit{ Part::Item, 0 }));
    keys.Key(VK_TAB);
    EXPECT_EQ(keys.KeyHit(), Hit{});
}

TEST(ShelfCore, WhatADragCarries)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.Add(kThree);
    s.Run();
    s.m_press = { Part::Item, 1 };
    EXPECT_EQ(s.Dragged(), Files{ L"/docs/b.txt" });
    s.m_press = { Part::Footer };
    EXPECT_EQ(s.Dragged(), kThree);
    s.ClickOn(Part::Item, 0);
    s.ClickOn(Part::Item, 1, false, true);
    EXPECT_EQ(s.Dragged(), (Files{ L"/pics/a.png", L"/docs/b.txt" }));
    s.m_press = { Part::Item, 2 };   // not one of the selected
    EXPECT_EQ(s.Dragged(), Files{ L"/docs/folder" });
    s.m_press = { Part::Header };
    EXPECT_TRUE(s.Dragged().empty());
    s.ClickOn(Part::PinItem, 0);
    s.ClickOn(Part::DropDown);
    s.m_press = { Part::Item, 1 };
    EXPECT_EQ(s.Dragged(), Files{ L"/pics/a.png" });
}

TEST(ShelfCore, WhatAFinishedJobOffers)
{
    TempDir dir;
    TopPanel::ResultActions actions{};
    {
        TestShelf s(dir);
        s.Restore();
        EXPECT_FALSE(s.CarryActions({}).Any());
        actions = s.CarryActions({ L"/a.webp", L"/b.webp" });
        EXPECT_EQ(actions.files, 2u);
        actions.open();
        EXPECT_EQ(s.opened.back(), (Files{ L"/a.webp", L"/b.webp" }));
        actions.reveal();
        EXPECT_EQ(s.shownInFolder.size(), 1u);
        actions.drag();
        EXPECT_EQ(s.draggedOut.size(), 1u);
        EXPECT_EQ(actions.copy(), L"Copied 2 files, paste them into a folder or an app");
        EXPECT_EQ(actions.toShelf(), L"On the Float shelf, drag it from there any time");
        EXPECT_EQ(s.Items(), (Files{ L"/a.webp", L"/b.webp" }));
        s.clipboard = false;
        EXPECT_EQ(actions.copy(), L"Could not open the clipboard");
    }
    // The panel can still have them when the shelf is gone.
    actions.open();
    actions.reveal();
    actions.drag();
    EXPECT_EQ(actions.copy(), L"");
    EXPECT_EQ(actions.toShelf(), L"");
}

TEST(ShelfCore, ItFoldsComesAndGoes)
{
    TempDir dir;
    TestShelf s(dir);
    s.motion = true;
    s.Restore();
    EXPECT_EQ(s.m_open, 0.f);   // at sign-in it covers nothing
    EXPECT_EQ(s.HitAt(990.f, 200.f), Hit{});
    EXPECT_EQ(s.m_presence, 0.f);
    EXPECT_TRUE(s.Run());
    EXPECT_EQ(s.m_presence, 1.f);
    s.FilesOver(true);   // a drag opens it
    s.Run();
    EXPECT_EQ(s.m_open, 1.f);
    EXPECT_TRUE(s.m_dropHover);
    s.FilesOver(false);
    EXPECT_EQ(s.fold, 450u);
    s.WantOpen(false);
    s.Run();
    EXPECT_EQ(s.m_open, 0.f);
    s.Add(kThree);
    s.Run();
    s.m_hover = { Part::Item, 1 };
    s.PointerLeft();
    EXPECT_EQ(s.m_hover, Hit{});

    // More than fit: the wheel scrolls, and never past the end.
    Files many;
    for (int i = 0; i < 9; ++i)
        many.push_back(std::format(L"/{}.txt", i));
    s.Add(many);
    s.Run();
    s.Scroll(-2.f);
    s.Run();
    EXPECT_EQ(s.m_scroll, 2.f * shelf::Metrics(1.f).row);
    s.Scroll(-100.f);
    s.Run();
    EXPECT_EQ(s.m_scroll, 7.f * shelf::Metrics(1.f).row);
    s.Key(VK_HOME);   // comes into view
    s.Run();
    EXPECT_EQ(s.m_scroll, 0.f);
}

TEST(ShelfCore, WithNoEdgeToSitAt)
{
    TempDir dir;
    {
        TestShelf s(dir, false);
        s.Restore();
        EXPECT_FALSE(s.IsOn());        // empty, it would only be in the way
        EXPECT_FALSE(s.onScreen);
        s.Add(kThree);
        EXPECT_TRUE(s.IsOn());
        EXPECT_EQ(s.m_edge, Edge::None);
        EXPECT_EQ(s.fold, 0u);         // nothing to fold into
        s.Run();
        const auto layout = s.CurrentLayout();
        EXPECT_EQ(layout.pin.Width(), 0.f);
        EXPECT_GT(layout.title.right, layout.clear.left - 10.f);   // the title has its room
        EXPECT_EQ(s.MenuTexts(s.MenuFor({})), (Files{ L"C&lear all", L"-", L"Cl&ose the shelf" }));
        s.PointerLeft();
        s.Key(VK_ESCAPE);
        s.Run();
        EXPECT_EQ(s.m_open, 1.f);
    }
    TestShelf s(dir, false);
    s.Restore();
    EXPECT_TRUE(s.onScreen);   // with files on it, it comes back
    EXPECT_EQ(s.m_edge, Edge::None);
    EXPECT_EQ(s.m_open, 1.f);
}

TEST(ShelfCore, WhatItSays)
{
    TempDir dir;
    TestShelf s(dir);
    s.Restore();
    s.SwitchOn(true);
    s.Run();
    s.Draw();
    EXPECT_TRUE(s.painter.Wrote(L"Float shelf"));
    EXPECT_TRUE(s.painter.Wrote(L"Drag files here to keep them for later."));
    s.Add(kThree);
    s.Settle();
    s.Run();
    s.painter.texts.clear();
    s.Draw();
    for (const wchar_t* text : { L"a.png", L"2 KB · pics", L"folder", L"Clear all", L"Drag all 3 into an app" })
        EXPECT_TRUE(s.painter.Wrote(text)) << Narrow(text);
    EXPECT_GT(s.painter.pictures, 0);
    s.ClickOn(Part::Item, 0);
    s.painter.texts.clear();
    s.Draw();
    EXPECT_TRUE(s.painter.Wrote(L"Drag 1 selected into an app"));
    s.ShowNote(L"A note");
    s.painter.texts.clear();
    s.Draw();
    EXPECT_TRUE(s.painter.Wrote(L"A note"));
    EXPECT_EQ(s.painter.depth, 0);

    EXPECT_EQ(s.Tip(Part::Pin), L"Unpin");
    EXPECT_EQ(s.Tip(Part::DropDown), L"Pinned items and recent conversions");
    EXPECT_EQ(s.Tip(Part::Remove), L"Remove from the shelf (the file stays where it is)");
    EXPECT_EQ(s.Tip(Part::PinItem), L"Pin, to keep it in Pinned (P)");
    s.ClickOn(Part::PinItem, 0);
    EXPECT_EQ(s.Tip(Part::PinItem), L"Unpin (P)");
    EXPECT_EQ(s.Tip(Part::None), L"");
}
