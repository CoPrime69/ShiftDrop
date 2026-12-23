#include "PanelModel.h"
#include "CountingPainter.h"
#include "TestUtil.h"

using namespace sd;
using namespace sd::panel;
using namespace sd::test;
using enum TopPanel::Outcome;

// A job's panel without its window (PanelModel.h): progress, results, the mouse and the time.
namespace
{
    struct Panel
    {
        CountingPainter painter;
        PanelModel model{ painter };
        int cancelled = 0, opened = 0, revealed = 0, copied = 0;

        explicit Panel(bool motion = true)
        {
            PanelModel::Look look;
            look.scale = 1.f;
            look.motion = motion;
            model.SetLook(look);
        }
        TopPanel::ResultActions Files()
        {
            TopPanel::ResultActions a{};
            a.files = 2;
            a.drag = [] {};
            a.open = [this] { ++opened; };
            a.reveal = [this] { ++revealed; };
            a.copy = [this] { ++copied; return std::wstring(L"Copied 2 files"); };
            return a;
        }
        void Draw()
        {
            painter.texts.clear();
            model.Draw();
            EXPECT_EQ(painter.depth, 0);
        }
        // Lets it settle, and draws it.
        void Wait(float ms)
        {
            for (; ms > 0.f; ms -= 10.f)
                model.Tick(10.f);
            Draw();
        }
        // The middle of the round button `fromRight` places from the right end: 0 is the last.
        D2D1_POINT_2F Button(int fromRight) const
        {
            const auto pill = model.Pill();
            return { pill.right - 8.f - 2.7f - 13.f - 32.f * static_cast<float>(fromRight), (pill.top + pill.bottom) / 2.f };
        }
        D2D1_POINT_2F Text() const
        {
            const auto pill = model.Pill();
            return { pill.left + 70.f, (pill.top + pill.bottom) / 2.f };
        }
    };
}

TEST(PanelModel, AJobsProgressThenItsResult)
{
    Panel p;
    EXPECT_TRUE(p.model.Hidden());
    EXPECT_FALSE(p.model.Tick(10.f));
    p.model.ShowProgress(L"Converting 4 files to JPG", 4, [&] { ++p.cancelled; });
    EXPECT_EQ(p.model.Shown(), View::Progress);
    p.Wait(400.f);
    EXPECT_TRUE(p.painter.Wrote(L"Converting 4 files to JPG"));
    EXPECT_TRUE(p.painter.Wrote(L"· 0%"));
    p.model.SetProgress(3);
    p.Draw();
    EXPECT_TRUE(p.painter.Wrote(L"· 75%"));
    p.model.SetProgress(9);   // never past the end
    p.Draw();
    EXPECT_TRUE(p.painter.Wrote(L"· 100%"));
    p.Wait(60000.f);
    EXPECT_FALSE(p.model.Hidden()) << "a job shows for as long as it runs";

    p.model.ShowResult(Success, L"4 files converted to JPG", L"Saved next to the originals", {});
    p.Wait(400.f);
    EXPECT_TRUE(p.painter.Wrote(L"4 files converted to JPG"));
    EXPECT_TRUE(p.painter.Wrote(L"Saved next to the originals"));
    EXPECT_EQ(p.model.Spoken(), L"4 files converted to JPG. Saved next to the originals");
    p.Wait(1500.f);
    EXPECT_FALSE(p.model.Hidden());
    p.Wait(500.f);
    EXPECT_TRUE(p.model.Hidden());
    EXPECT_EQ(p.cancelled, 0);
}

TEST(PanelModel, ResultsStayAsLongAsTheyMatter)
{
    for (const auto& [outcome, files, ms] : { std::tuple{ Success, false, 2000.f }, { Success, true, 5000.f }, { Partial, true, 12000.f }, { Failure, false, 12000.f } })
    {
        Panel p;
        p.model.ShowResult(outcome, L"Done", L"", files ? p.Files() : TopPanel::ResultActions{});
        p.Wait(ms - 100.f);
        EXPECT_FALSE(p.model.Leaving() || p.model.Hidden()) << ms;
        p.Wait(400.f);
        EXPECT_TRUE(p.model.Hidden()) << ms;
    }
}

TEST(PanelModel, TheCrossCancelsOnceAndThenSaysSo)
{
    Panel p;
    p.model.ShowProgress(L"Converting 1 file to MP4", 1, [&] { ++p.cancelled; });
    p.Wait(400.f);
    p.model.Click(p.Text());   // not on the cross
    EXPECT_EQ(p.cancelled, 0);
    p.model.Click(p.Button(0));
    EXPECT_EQ(p.cancelled, 1);
    p.Wait(400.f);
    EXPECT_TRUE(p.painter.Wrote(L"· Cancelling…"));
    p.model.Click(p.Button(0));
    EXPECT_EQ(p.cancelled, 1);
    p.model.ShowResult(Partial, L"Cancelled", L"Nothing was saved", {});
    p.Draw();
    EXPECT_FALSE(p.painter.Wrote(L"· Cancelling…"));

    // A job that can't be cancelled has no cross.
    p.model.ShowProgress(L"Moving 2 items to Desktop", 2, {});
    p.Wait(400.f);
    p.model.Click(p.Button(0));
    EXPECT_EQ(p.cancelled, 1);
    EXPECT_EQ(p.model.Shown(), View::Progress);
}

TEST(PanelModel, AResultsButtons)
{
    // Open, Show in folder, Copy and the cross: there is no Float without a shelf.
    const auto shown = [](Panel& p) {
        p.model.ShowResult(Success, L"2 files converted to JPG", L"Saved next to the originals", p.Files());
        p.Wait(400.f);
    };
    Panel p;
    shown(p);
    p.model.PointerAt(p.Button(3));
    p.Draw();
    EXPECT_TRUE(p.painter.Wrote(L"Open the first file"));
    p.model.Click(p.Button(3));
    EXPECT_EQ(p.opened, 1);
    EXPECT_TRUE(p.model.Leaving());
    p.model.Click(p.Button(3));
    EXPECT_EQ(p.opened, 1) << "it is on its way out";

    shown(p);
    p.model.Click(p.Button(2));
    EXPECT_EQ(p.revealed, 1);

    shown(p);
    p.model.Click(p.Button(1));
    p.model.PointerAt(std::nullopt);
    p.Draw();
    EXPECT_EQ(p.copied, 1);
    EXPECT_FALSE(p.model.Leaving());
    EXPECT_TRUE(p.painter.Wrote(L"Copied 2 files"));
    p.model.Click(p.Button(1));
    EXPECT_EQ(p.copied, 1) << "once";

    shown(p);
    p.model.Click(p.Button(0));
    EXPECT_TRUE(p.model.Leaving());
    EXPECT_EQ(p.opened + p.revealed + p.copied, 3);
}

TEST(PanelModel, AClickShowsTheFilesButAFailureOnlyGoes)
{
    Panel p;
    p.model.ShowResult(Success, L"2 files converted to JPG", L"", p.Files());
    p.Wait(400.f);
    p.model.Click({ 1.f, 1.f });   // beside the panel
    EXPECT_FALSE(p.model.Leaving());
    p.model.Click(p.Text());
    EXPECT_EQ(p.revealed, 1);
    EXPECT_TRUE(p.model.Leaving());

    Panel failed;
    failed.model.ShowResult(Failure, L"Couldn’t convert a.png", L"a.png: the file is damaged", failed.Files());
    failed.Wait(400.f);
    EXPECT_TRUE(failed.painter.Wrote(L"Click to dismiss"));
    failed.model.Click(failed.Text());
    EXPECT_EQ(failed.revealed, 0);
    EXPECT_TRUE(failed.model.Leaving());
}

TEST(PanelModel, ItNeverGoesFromUnderTheMouseOrADrag)
{
    Panel p;
    p.model.ShowResult(Success, L"2 files converted to JPG", L"", p.Files());
    p.Wait(400.f);
    EXPECT_TRUE(p.model.CanDragFrom(p.Text()));
    EXPECT_FALSE(p.model.CanDragFrom(p.Button(1)));
    EXPECT_FALSE(p.model.CanDragFrom({ 1.f, 1.f }));
    p.model.PointerAt(p.Text());
    p.Wait(20000.f);
    EXPECT_FALSE(p.model.Leaving() || p.model.Hidden());
    EXPECT_TRUE(p.painter.Wrote(L"Click to show in folder · drag the files out"));
    p.model.Dragging(true);
    p.model.PointerAt(std::nullopt);
    p.Wait(20000.f);
    EXPECT_FALSE(p.model.Leaving() || p.model.Hidden());
    p.model.Dragging(false);
    EXPECT_TRUE(p.model.Leaving());

    Panel plain;
    plain.model.ShowResult(Success, L"Copied 214 words", L"", {});
    plain.Wait(400.f);
    EXPECT_FALSE(plain.model.CanDragFrom(plain.Text()));
}

TEST(PanelModel, ANewJobTakesOverAPanelThatIsLeaving)
{
    Panel p;
    p.model.ShowResult(Success, L"Done", L"", {});
    p.Wait(400.f);
    p.model.Retract();
    p.model.Tick(50.f);
    const float faded = p.model.Opacity();
    EXPECT_LT(faded, 1.f);
    p.model.ShowProgress(L"Converting 1 file to PNG", 1, {});
    p.Wait(400.f);
    EXPECT_EQ(p.model.Shown(), View::Progress);
    EXPECT_FALSE(p.model.Leaving());
    EXPECT_EQ(p.model.Opacity(), 1.f);
}

TEST(PanelModel, WithoutAnimationsItIsThereAndGoneAtOnce)
{
    Panel p(false);
    p.model.ShowProgress(L"Converting 2 files to PNG", 2, {});
    EXPECT_EQ(p.model.Opacity(), 1.f);
    p.model.SetProgress(1);
    p.Draw();
    EXPECT_TRUE(p.painter.Wrote(L"· 50%"));
    p.model.ShowResult(Success, L"Done", L"", {});
    p.Wait(1900.f);
    EXPECT_FALSE(p.model.Hidden());
    p.Wait(200.f);
    EXPECT_TRUE(p.model.Hidden());
}

TEST(PanelModel, ItFitsItsWindow)
{
    Panel p;
    const std::wstring name(300, L'x');
    p.model.ShowResult(Failure, name, name, p.Files());
    const auto pill = p.model.Pill();
    EXPECT_GE(pill.left, 0.f);
    EXPECT_LE(pill.right, p.model.Width());
    EXPECT_LE(pill.bottom, p.model.Height());
}
