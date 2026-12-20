// The signature pad (canvas/SignatureView.h) without a window: what is written on it or taken from a photo
// comes out as ink on nothing, cropped to it. How it looks is recorded on Windows
// (platform/win/WinEditorDrawingTests.cpp).
#include "CountingPainter.h"
#include "TestUtil.h"
#include "canvas/Raster.h"
#include "canvas/SignatureView.h"
#include "platform/WinTypes.h"

#include <gtest/gtest.h>

#include <chrono>
#include <mutex>
#include <thread>

using namespace sd;
using namespace sd::test;
using canvas::HostedView;
using canvas::Raster;

namespace
{
    constexpr D2D1_SIZE_F kSize{ canvas::kPadWidth, canvas::kPadHeight };
    constexpr float kFooter = kSize.height - 32, kRow = kSize.height - 84;   // the middles of the two lowest rows

    // A window that isn't there: it keeps what is posted until Run(), and takes the view with it when it closes.
    class Pad final : public canvas::ViewHost
    {
    public:
        explicit Pad(bool fromPicture, std::wstring picture = {}) : m_picture(std::move(picture))
        {
            m_view = canvas::MakeSignatureView(fromPicture, [this](std::shared_ptr<const Raster> result, bool keep) {
                EXPECT_FALSE(m_view) << "the window should have closed first";
                ink = std::move(result);
                remember = keep;
            }, *this);
            m_view->Layout(kSize);
            m_view->Start();
        }

        Painter& ViewPainter() override { return m_painter; }
        const theme::EditorPalette& Colours() const override { return m_colours; }
        void Redraw() override {}
        Poster Post() override
        {
            return [posted = m_posted](std::function<void()> run) {
                const std::scoped_lock lock(posted->lock);
                posted->waiting.push_back(std::move(run));
            };
        }
        void Close() override
        {
            m_view->Closing();
            m_view.reset();
        }
        void Capture(bool) override {}
        bool PickImage(std::wstring& path) override
        {
            path = m_picture;
            return !path.empty();
        }

        bool Open() const { return m_view != nullptr; }
        bool Says(const std::wstring& text)
        {
            m_painter.texts.clear();
            m_view->Paint(kSize);
            EXPECT_EQ(m_painter.depth, 0);
            return m_painter.Wrote(text);
        }
        // Does what was posted, until `done`.
        void RunUntil(const std::function<bool()>& done)
        {
            for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30); !done();)
            {
                ASSERT_LT(std::chrono::steady_clock::now(), until);
                std::vector<std::function<void()>> now;
                {
                    const std::scoped_lock lock(m_posted->lock);
                    now.swap(m_posted->waiting);
                }
                for (const auto& run : now)
                    if (m_view)
                        run();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        void Press(float x, float y)
        {
            m_view->Move({ x, y }, {});
            m_view->Down({ x, y }, HostedView::Press::Main, 1, {});
        }
        void Click(float x, float y)
        {
            Press(x, y);
            if (m_view)
                m_view->Up({ x, y }, HostedView::Press::Main, {});
        }
        void MiddleUp(float x, float y) { m_view->Up({ x, y }, HostedView::Press::Middle, {}); }
        void Line(float x, float y, float length)
        {
            Press(x, y);
            for (float at = 0; at <= length; at += 5)
                m_view->Move({ x + at, y }, {});
            m_view->Up({ x + length, y }, HostedView::Press::Main, {});
        }
        void Key(unsigned vk, bool ctrl = false)
        {
            canvas::Modifiers held;
            held.ctrl = ctrl;
            m_view->Key(vk, held);
        }

        std::shared_ptr<const Raster> ink;
        bool remember = false;

    private:
        struct Posted
        {
            std::mutex lock;
            std::vector<std::function<void()>> waiting;
        };
        std::shared_ptr<Posted> m_posted = std::make_shared<Posted>();
        CountingPainter m_painter;
        theme::EditorPalette m_colours{};
        std::wstring m_picture;
        std::unique_ptr<HostedView> m_view;
    };

    // A scan: `paper` all over, with a dark bar of 100 x 20 in the middle of 200 x 100.
    std::wstring Scan(const std::wstring& path, uint8_t paper, bool signedOn)
    {
        Raster r;
        EXPECT_TRUE(r.Allocate(200, 100));
        for (UINT y = 0; y < r.height; ++y)
            for (UINT x = 0; x < r.width; ++x)
            {
                const bool bar = signedOn && x >= 50 && x < 150 && y >= 40 && y < 60;
                uint8_t* p = r.At(x, y);
                p[0] = p[1] = p[2] = bar ? 20 : paper;
                p[3] = 255;
            }
        std::wstring error;
        EXPECT_TRUE(SUCCEEDED(canvas::SaveRasterToFile(r, canvas::EditedFormatFor(L".png"), 100, path, error))) << Narrow(error);
        return path;
    }
}

TEST(SignatureView, WhatIsWrittenComesOutAsInkAndNothingElse)
{
    Pad pad(false);
    EXPECT_TRUE(pad.Says(L"Sign here with the mouse or a pen"));
    pad.Key(VK_RETURN);   // nothing to add yet
    ASSERT_TRUE(pad.Open());

    pad.Line(100, 200, 100);
    pad.Line(400, 250, 50);
    EXPECT_FALSE(pad.Says(L"Sign here with the mouse or a pen"));
    pad.Key('Z', true);                  // the second line goes
    pad.Click(kSize.width - 30, kRow);   // blue ink
    pad.Key(VK_RETURN);
    pad.RunUntil([&] { return !pad.Open(); });

    // 100 DIPs long and 2.6 thick, four pixels to each, with 8 pixels around it.
    ASSERT_TRUE(pad.ink);
    EXPECT_TRUE(pad.remember);
    EXPECT_NEAR(pad.ink->width, 426, 4);
    EXPECT_NEAR(pad.ink->height, 26, 3);
    EXPECT_EQ(pad.ink->At(0, 0)[3], 0);
    const uint8_t* middle = pad.ink->At(pad.ink->width / 2, pad.ink->height / 2);
    EXPECT_EQ(middle[3], 255);
    EXPECT_NEAR(middle[0], 0x93, 2);
    EXPECT_NEAR(middle[1], 0x3A, 2);
    EXPECT_NEAR(middle[2], 0x1F, 2);
}

TEST(SignatureView, ADotCountsAndItNeedNotBeKept)
{
    Pad pad(false);
    pad.Click(300, 200);
    pad.Click(226, kFooter);   // Remember, off
    pad.Key(VK_RETURN);
    pad.RunUntil([&] { return !pad.Open(); });
    ASSERT_TRUE(pad.ink);
    EXPECT_FALSE(pad.remember);
    EXPECT_NEAR(pad.ink->width, pad.ink->height, 1);
}

TEST(SignatureView, LeavingGivesNothing)
{
    Pad pad(false);
    pad.Line(100, 200, 100);
    pad.Key(VK_DELETE);
    EXPECT_TRUE(pad.Says(L"Sign here with the mouse or a pen"));
    pad.Line(100, 200, 100);
    pad.Key(VK_ESCAPE);
    EXPECT_FALSE(pad.Open());
    EXPECT_FALSE(pad.ink);

    // Its Cancel does the same.
    Pad other(false);
    other.Line(100, 200, 100);
    other.Click(kSize.width - 16 - 158, kFooter);
    EXPECT_FALSE(other.Open());
    EXPECT_FALSE(other.ink);

    // Only the button that pressed it lets it go.
    Pad held(false);
    held.Press(kSize.width - 16 - 158, kFooter);
    held.MiddleUp(kSize.width - 16 - 158, kFooter);
    EXPECT_TRUE(held.Open());
}

TEST(SignatureView, APhotoOfOneLosesItsPaper)
{
    TempDir dir;
    for (const uint8_t paper : { uint8_t(255), uint8_t(205) })
    {
        Pad pad(true, Scan(dir / L"scan.png", paper, true));
        pad.RunUntil([&] { return pad.Says(L"Another picture…"); });
        pad.Key(VK_RETURN);
        ASSERT_FALSE(pad.Open());
        ASSERT_TRUE(pad.ink);
        EXPECT_EQ(pad.ink->width, 124u);   // the bar, with 12 pixels around it
        EXPECT_EQ(pad.ink->height, 44u);
        EXPECT_EQ(pad.ink->At(0, 0)[3], 0);
        EXPECT_GT(pad.ink->At(62, 22)[3], 240);
    }

    // With its paper, when that is wanted.
    Pad whole(true, dir / L"scan.png");
    whole.RunUntil([&] { return whole.Says(L"Make the white see-through"); });
    whole.Click(240, kRow);
    whole.Key(VK_RETURN);
    ASSERT_TRUE(whole.ink);
    EXPECT_EQ(whole.ink->width, 200u);
    EXPECT_EQ(whole.ink->At(0, 0)[3], 255);
}

TEST(SignatureView, APictureThatWontDoIsSaidToBe)
{
    TempDir dir;
    WriteText(dir / L"broken.png", "not a picture");
    Pad broken(true, dir / L"broken.png");
    broken.RunUntil([&] { return !broken.Says(L"Opening…") && broken.Says(L"Choose a picture…") && !broken.Says(L"Choose a photo or a scan of your signature on white paper."); });
    broken.Key(VK_RETURN);
    EXPECT_TRUE(broken.Open());

    // Paper with nothing on it can still be used as it is.
    Pad blank(true, Scan(dir / L"blank.png", 250, false));
    blank.RunUntil([&] { return blank.Says(L"Another picture…"); });
    blank.Key(VK_RETURN);
    ASSERT_TRUE(blank.ink);
    EXPECT_EQ(blank.ink->width, 200u);

    // No picture chosen: back to the choice.
    Pad none(true);
    none.RunUntil([&] { return none.Says(L"Choose a photo or a scan of your signature on white paper."); });
    EXPECT_TRUE(none.Open());
}

TEST(SignatureView, ClosingWhileItWorksIsSafe)
{
    TempDir dir;
    const auto scan = Scan(dir / L"scan.png", 255, true);
    for (int i = 0; i < 20; ++i)
    {
        Pad pad(true, scan);
        pad.RunUntil([&] { return pad.Says(L"Opening…"); });
        pad.Key(VK_ESCAPE);
        EXPECT_FALSE(pad.Open());

        Pad written(false);
        written.Line(100, 200, 100);
        written.Key(VK_RETURN);
        ASSERT_TRUE(written.Open());
        EXPECT_TRUE(written.Says(L"Saving the signature…"));
        written.Key(VK_ESCAPE);
        EXPECT_FALSE(written.Open());
        EXPECT_FALSE(written.ink);
    }
}
