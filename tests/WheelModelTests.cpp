#include "WheelModel.h"
#include "CountingPainter.h"
#include "TestUtil.h"
#include "Utf.h"

#include <cmath>
#include <numbers>

using namespace sd;
using namespace sd::wheel;
using namespace sd::test;
using Outcome = WheelModel::Outcome;

// An open wheel without its window (WheelModel.h): what the pointer, the scroll wheel and the keys do.
namespace
{
    WheelSlice Slice(const std::wstring& label, bool enabled = true, const std::wstring& detail = {})
    {
        return WheelSlice{ label, L"do-" + label, enabled, 0, false, detail };
    }
    WheelContent Content(size_t count, bool enabled = true)
    {
        WheelContent content;
        content.centerText = L"1 file";
        for (size_t i = 0; i < count; ++i)
            content.slices.push_back(Slice(std::format(L"S{}", i), enabled, std::format(L"does {}", i)));
        return content;
    }

    struct Open
    {
        CountingPainter painter;
        std::vector<WheelContent> sections;
        WheelModel wheel;

        explicit Open(std::vector<WheelContent> content, bool motion = false, int ring = 0)
            : sections(std::move(content)), wheel(painter, Rings(sections.size()), [this](const auto&, int r) { return sections[static_cast<size_t>(r)]; })
        {
            WheelModel::Look look;
            look.motion = motion;
            wheel.Open(look, { L"a.png" }, ring);
        }
        static std::vector<WheelRing> Rings(size_t count)
        {
            std::vector<WheelRing> rings;
            for (size_t i = 0; i < count; ++i)
                rings.push_back(WheelRing{ std::format(L"Section {}", i), L"", 0, i == 0 });
            return rings;
        }
        // The middle of slot `slot`'s tile.
        D2D1_POINT_2F At(int slot) const
        {
            const auto band = wheel.Slots().BandOf(slot);
            const float r = (band.inner + band.outer) / 2.f, rad = wheel.Slots().MidDeg(slot) * std::numbers::pi_v<float> / 180.f, c = wheel.Side() / 2.f;
            return { c + r * std::sin(rad), c - r * std::cos(rad) };
        }
        D2D1_POINT_2F Middle() const { return { wheel.Side() / 2.f, wheel.Side() / 2.f }; }
    };
}

TEST(WheelModel, ThePointerHighlightsAndAClickRuns)
{
    auto content = Content(6);
    content.slices[2].enabled = false;
    Open open({ content });
    auto& w = open.wheel;
    EXPECT_EQ(w.Hot(), kCentre);
    EXPECT_EQ(w.Spoken(), L"1 file");
    w.PointerAt(open.At(3));
    EXPECT_EQ(w.Hot(), 3);
    EXPECT_EQ(w.Spoken(), L"S3, does 3");
    // A dimmed slice does nothing, and the wheel stays.
    EXPECT_EQ(w.Click(open.At(2)), Outcome::Stays);
    EXPECT_FALSE(w.Closing());
    EXPECT_EQ(w.Spoken(), L"S2, not available: does 2");
    EXPECT_EQ(w.Click(open.At(5)), Outcome::Runs);
    EXPECT_EQ(w.Chosen(), L"do-S5");
    EXPECT_TRUE(w.Closed()) << "with no animations it is gone at once";
    EXPECT_EQ(w.Click(open.At(1)), Outcome::Stays) << "once, not twice";
    EXPECT_EQ(w.Chosen(), L"do-S5");
}

TEST(WheelModel, TheCentreAndOutsideCancel)
{
    for (const bool outside : { false, true })
    {
        Open open({ Content(4) });
        EXPECT_EQ(open.wheel.Click(outside ? D2D1_POINT_2F{ 1.f, 1.f } : open.Middle()), Outcome::Cancelled);
        EXPECT_TRUE(open.wheel.Closing());
        EXPECT_TRUE(open.wheel.Chosen().empty());
    }
}

TEST(WheelModel, ScrollingGoesRoundTheSections)
{
    Open open({ Content(3), Content(5), Content(2) });
    auto& w = open.wheel;
    w.Scroll(1);
    EXPECT_EQ(w.Ring(), 1);
    EXPECT_EQ(w.Shown().size(), 5u);
    EXPECT_EQ(w.Title(), L"Section 1");
    w.Scroll(1);
    w.Scroll(1);
    EXPECT_EQ(w.Ring(), 0) << "past the last is the first";
    w.Scroll(-1);
    EXPECT_EQ(w.Ring(), 2);
}

TEST(WheelModel, OpensWhereSomethingApplies)
{
    EXPECT_EQ(Open({ Content(3, false), Content(3, false), Content(2) }).wheel.Ring(), 2);
    EXPECT_EQ(Open({ Content(3, false), Content(3) }, false, 1).wheel.Ring(), 1);
    // Nothing anywhere, or a section that says why: where it was asked to.
    EXPECT_EQ(Open({ Content(3, false), Content(3, false) }).wheel.Ring(), 0);
    auto reason = Content(3, false);
    reason.explains = true;
    EXPECT_EQ(Open({ reason, Content(3) }).wheel.Ring(), 0);
}

TEST(WheelModel, TheKeyboardPicksUntilThePointerMoves)
{
    Open open({ Content(6), Content(4) });
    auto& w = open.wheel;
    EXPECT_EQ(w.Enter(), Outcome::Stays) << "nothing is highlighted yet";
    w.Press(keynav::Key::Right);
    EXPECT_EQ(w.Hot(), 0) << "12 o'clock first";
    w.Press(keynav::Key::Right);
    EXPECT_EQ(w.Hot(), 1);
    w.PointerAt({ open.Middle().x + 1.f, open.Middle().y });   // a nudge is not a move
    EXPECT_EQ(w.Hot(), 1);
    w.Press(keynav::Key::Down);
    EXPECT_EQ(w.Ring(), 1);
    EXPECT_EQ(w.Hot(), 0) << "the new section's first slice";
    w.PointerAt(open.At(2));
    EXPECT_EQ(w.Hot(), 2);
    EXPECT_EQ(w.Enter(), Outcome::Runs);
    EXPECT_EQ(w.Chosen(), L"do-S2");
}

TEST(WheelModel, MoreTurnsThePage)
{
    Open open({ Content(20) });
    auto& w = open.wheel;
    ASSERT_EQ(w.Shown().size(), kTwoRingCapacity);
    const int more = static_cast<int>(w.Shown().size()) - 1;
    EXPECT_EQ(w.Title(), L"Section 0, page 1 of 2");
    EXPECT_EQ(w.Click(open.At(more)), Outcome::Stays);
    EXPECT_FALSE(w.Closing());
    EXPECT_EQ(w.Title(), L"Section 0, page 2 of 2");
    EXPECT_EQ(w.Shown().front().label, L"S15");
    // By key the highlight stays on More, so Enter turns back to the first page.
    while (!w.Slots().IsMore(w.Hot()))
        w.Press(keynav::Key::Left);
    EXPECT_EQ(w.Enter(), Outcome::Stays);
    EXPECT_EQ(w.Shown().front().label, L"S0");
    EXPECT_TRUE(w.Slots().IsMore(w.Hot()));
}

TEST(WheelModel, ItAnimatesAndThenStops)
{
    Open open({ Content(6), Content(6) }, true);
    auto& w = open.wheel;
    EXPECT_LT(w.Opacity(), 1.f);
    const auto settle = [&w] {
        int frames = 0;
        while (w.Tick(16.f) && frames < 1000)
            ++frames;
        return frames;
    };
    EXPECT_GT(settle(), 10);
    EXPECT_EQ(w.Opacity(), 1.f);
    EXPECT_FALSE(w.Tick(16.f)) << "nothing moves, so no frames are drawn";

    w.PointerAt(open.At(1));
    EXPECT_TRUE(w.Tick(16.f));
    EXPECT_LT(settle(), 60);
    w.Draw();
    EXPECT_EQ(open.painter.lit, 1) << "one tile is lit";
    EXPECT_EQ(open.painter.depth, 0) << "every Save has its Restore";
    EXPECT_TRUE(open.painter.Wrote(L"does 1"));

    w.Scroll(1);
    EXPECT_TRUE(w.Tick(16.f));
    open.painter.shapes = 0;
    w.Draw();
    EXPECT_EQ(open.painter.shapes, 12) << "the old tiles turn away while the new ones come in";
    settle();

    EXPECT_EQ(w.Click(open.At(0)), Outcome::Runs);
    EXPECT_FALSE(w.Closed());
    settle();
    EXPECT_TRUE(w.Closed());
    EXPECT_EQ(w.Opacity(), 0.f);
}
