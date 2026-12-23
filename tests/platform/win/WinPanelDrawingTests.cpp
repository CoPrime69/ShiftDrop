// The top panel's look is locked, as the wheel's is: this draws it in the states it can be in, and
// compares each with its recorded picture (Pictures.h).
#include "Island.h"
#include "Pictures.h"
#include "TestUtil.h"

#include <cmath>
#include <functional>

namespace sd
{
    // Island's friend: puts a panel in a state and draws it, with no window, cursor or clock.
    struct PanelPictures
    {
        using State = Island::State;
        using Outcome = Island::Outcome;

        Island panel;
        bool ready = false;

        explicit PanelPictures(Style style = Style::Solid, bool dark = false, float scale = panel::kScale, float screen = 1920.f)
            : panel(nullptr, { { L"Convert", L"Shift", 0xE895, true }, { L"Tools", L"", 0xE90F }, { L"Reduce size", L"", 0xE73F }, { L"File actions", L"", 0xE8B7 } }, {})
        {
            ready = panel.InitGraphics();
            if (!ready)
                return;
            panel.m_painter = std::make_unique<D2DPainter>(panel.m_d2d.Get(), panel.m_dwrite.Get(), panel.m_textFamily, panel.m_iconFamily);
            panel.m_painter->SetScale(scale);
            panel.m_scale = scale;
            panel.m_appearance.style = style;
            panel.m_palette = theme::MakePalette(style, dark, accent::Preset(accent::Choice::Tide));
            panel.m_presence = panel.m_presenceT = panel.m_contentT = 1.f;   // all the way down
            panel.Measure(screen);
        }

        void Switcher(float at)
        {
            panel.m_state = State::Switcher;
            panel.m_ring = static_cast<int>(std::lround(at));
            panel.m_tabPos = at;
        }
        void Sections(size_t count) { panel.m_rings.resize(count); }
        void Progress(const std::wstring& title, double done, size_t total, bool canCancel)
        {
            panel.m_state = State::Progress;
            panel.m_title = title;
            panel.m_total = total;
            panel.m_done = done;
            panel.m_bar = static_cast<float>(done / static_cast<double>(total));
            panel.m_spin = 30.f;
            if (canCancel)
                panel.m_onCancel = [] {};
        }
        void OverCancel() { panel.m_cancelHover = true; }
        void Cancelled()
        {
            panel.m_onCancel = nullptr;
            panel.m_cancelled = true;
        }
        void Result(Outcome outcome, const std::wstring& title, const std::wstring& subtitle = {}, bool carry = false, size_t files = 1)
        {
            panel.m_state = State::Result;
            panel.m_outcome = outcome;
            panel.m_title = title;
            panel.m_subtitle = subtitle;
            if (carry)
                panel.m_actions = { [] {}, [] {}, [] {}, [] { return std::wstring(); }, [] { return std::wstring(); }, files };
            panel.m_buttons = panel::ButtonsFor(panel.m_actions);
        }
        void NoDrag() { panel.m_actions.drag = nullptr; }
        void Over(int button)
        {
            panel.m_resultHover = true;
            panel.m_actionHover = button;
        }
        void Done(int button) { panel.m_actionDone[button] = true; }
        // Part of the way down, with its content fading in.
        void Arriving(float presence, float content)
        {
            panel.m_presence = presence;
            panel.m_contentT = content;
        }
        void Backdrop()
        {
            constexpr UINT w = 160, h = 24;
            panel.m_backdropPx.w = w;
            panel.m_backdropPx.h = h;
            for (UINT y = 0; y < h; ++y)
                for (UINT x = 0; x < w; ++x)
                    panel.m_backdropPx.px.push_back(0xFF000000u | (40 + x) << 16 | (200 - y * 4) << 8 | (80 + (x + y) % 100));
            panel.m_backdropStep = 8.f;
        }

        // `growing`: how much of its width and height it has reached.
        HRESULT Draw(test::Picture& out, float growing = 1.f)
        {
            panel.m_w = panel::ContentWidth(*panel.m_painter, panel.Now()) * growing;
            panel.m_h = panel::ContentHeight(panel.Now()) * growing;
            return test::DrawPicture(panel.m_d2d.Get(), panel.m_size, out, [this](ID2D1RenderTarget* target) {
                panel.m_rt = target;
                panel.DrawPanel();
                panel.m_rt = nullptr;
                panel.m_painter->SetBackdrop(nullptr, 1.f, {});   // its bitmap was this target's
            });
        }
    };
}

using namespace sd;
using namespace sd::test;

namespace
{
    struct State
    {
        const wchar_t* name;
        std::function<HRESULT(Picture&)> draw;
    };
    template <class Set>
    std::function<HRESULT(Picture&)> With(Style style, bool dark, float scale, Set set, float screen = 1920.f, float growing = 1.f)
    {
        return [=](Picture& out) {
            PanelPictures p(style, dark, scale, screen);
            RETURN_HR_IF(E_FAIL, !p.ready);
            set(p);
            return p.Draw(out, growing);
        };
    }

    const std::vector<State>& States()
    {
        using P = PanelPictures;
        using enum TopPanel::Outcome;
        constexpr auto solid = Style::Solid, glass = Style::Glass;
        constexpr float s = panel::kScale;
        const std::wstring saved = L"Saved next to the originals · Undo from History";
        static const std::vector<State> states = {
            // The sections
            { L"sections-light", With(solid, false, s, [](P& p) { p.Switcher(0.f); }) },
            { L"sections-dark", With(solid, true, s, [](P& p) { p.Switcher(2.f); }) },
            { L"sections-sliding", With(solid, false, s, [](P& p) { p.Switcher(1.35f); }) },
            { L"sections-one", With(solid, false, s, [](P& p) { p.Sections(1); p.Switcher(0.f); }) },
            { L"sections-narrow-screen", With(solid, false, s, [](P& p) { p.Switcher(3.f); }, 640.f) },
            { L"sections-tiny-screen", With(solid, true, s, [](P& p) { p.Switcher(1.f); }, 420.f) },
            // A job
            { L"progress-light", With(solid, false, s, [](P& p) { p.Progress(L"Converting 5 files to JPG", 2, 5, true); }) },
            { L"progress-dark", With(solid, true, s, [](P& p) { p.Progress(L"Converting 1 file to MP4", 0.63, 1, true); }) },
            { L"progress-start", With(solid, false, s, [](P& p) { p.Progress(L"Moving 3 items to Desktop", 0, 3, false); }) },
            { L"progress-over-cancel", With(solid, false, s, [](P& p) { p.Progress(L"Converting 5 files to JPG", 4, 5, true); p.OverCancel(); }) },
            { L"progress-over-cancel-dark", With(solid, true, s, [](P& p) { p.Progress(L"Converting 5 files to JPG", 5, 5, true); p.OverCancel(); }) },
            { L"progress-cancelling", With(solid, false, s, [](P& p) { p.Progress(L"Converting 5 files to JPG", 2, 5, true); p.Cancelled(); }) },
            { L"progress-long-title", With(solid, false, s, [](P& p) { p.Progress(L"Extract pages from a document whose name goes on for rather longer than the panel is wide, as some do: 1 file", 1, 4, true); }) },
            // What came of it
            { L"result-plain", With(solid, false, s, [](P& p) { p.Result(Success, L"Copied 214 words"); }) },
            { L"result-two-lines", With(solid, true, s, [=](P& p) { p.Result(Success, L"2 items moved to Desktop", L"Undo from History in the tray menu"); }) },
            { L"result-partial", With(solid, false, s, [](P& p) { p.Result(Partial, L"3 of 5 converted to JPG", L"broken.png: the file is damaged"); }) },
            { L"result-failure", With(solid, false, s, [](P& p) { p.Result(Failure, L"Couldn’t convert broken.png", L"broken.png: the file is damaged"); }) },
            { L"result-failure-dark", With(solid, true, s, [](P& p) { p.Result(Failure, L"The dropped file could not be saved"); }) },
            { L"result-failure-long", With(solid, false, s, [](P& p) { p.Result(Failure, L"Couldn’t convert a picture with a name that goes on for rather longer than the panel is wide, as some do.png", L"it did not work, for a reason that also takes rather longer to say than there is room for in one line of it"); }) },
            { L"carry-light", With(solid, false, s, [=](P& p) { p.Result(Success, L"5 files converted to JPG", saved, true, 5); }) },
            { L"carry-dark", With(solid, true, s, [=](P& p) { p.Result(Success, L"1 file converted to WebP", saved, true); }) },
            { L"carry-hovered", With(solid, false, s, [=](P& p) { p.Result(Success, L"5 files converted to JPG", saved, true, 5); p.Over(-1); }) },
            { L"carry-over-a-button", With(solid, false, s, [=](P& p) { p.Result(Success, L"1 file converted to WebP", saved, true); p.Over(1); }) },
            { L"carry-over-close", With(solid, true, s, [=](P& p) { p.Result(Partial, L"4 of 5 converted to JPG", L"a.png: the disk is full", true, 4); p.Over(4); }) },
            { L"carry-done", With(solid, false, s, [](P& p) { p.Result(Success, L"1 file converted to WebP", L"On the Float shelf", true); p.Done(2); p.Over(2); }) },
            { L"carry-without-drag", With(solid, false, s, [=](P& p) { p.Result(Success, L"1 file converted to WebP", saved, true); p.NoDrag(); }) },
            // Moving
            { L"arriving", With(solid, false, s, [](P& p) { p.Switcher(0.f); p.Arriving(0.6f, 0.5f); }, 1920.f, 0.7f) },
            { L"arriving-failure", With(solid, false, s, [](P& p) { p.Result(Failure, L"Couldn’t convert broken.png"); p.Arriving(1.05f, 0.4f); }) },
            { L"growing", With(solid, true, s, [=](P& p) { p.Result(Success, L"5 files converted to JPG", saved, true, 5); p.Arriving(1.f, 0.6f); }, 1920.f, 0.5f) },
            // Glass, and other sizes
            { L"glass-light", With(glass, false, s, [](P& p) { p.Backdrop(); p.Progress(L"Converting 5 files to JPG", 2, 5, true); }) },
            { L"glass-dark", With(glass, true, s, [=](P& p) { p.Backdrop(); p.Result(Success, L"5 files converted to JPG", saved, true, 5); }) },
            { L"glass-no-snapshot", With(glass, true, s, [](P& p) { p.Switcher(1.f); }) },
            { L"half-size", With(solid, false, s * 0.5f, [](P& p) { p.Switcher(0.f); }) },
            { L"scaled-150", With(solid, true, s * 1.5f, [=](P& p) { p.Result(Success, L"1 file converted to WebP", saved, true); p.Over(0); }, 2880.f) },
        };
        return states;
    }
}

TEST(PanelDrawing, EveryStateLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    for (const auto& state : States())
        CheckPicture(L"panel", state.name, state.draw);
}
