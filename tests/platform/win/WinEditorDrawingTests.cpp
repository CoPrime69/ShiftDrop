// The picture editor's look and behaviour are locked: this opens its real window, sends it what Windows
// would, and compares what it shows with recorded pictures (Pictures.h) and what it did with a recorded
// list (pictures/editor/*.txt).
#include "EditorChrome.h"
#include "EditorWindows.h"
#include "canvas/EditorWindow.h"
#include "canvas/SignaturePad.h"
#include "crop/CropTool.h"
#include "photo/PhotoTools.h"
#include "redact/RedactTool.h"

#include <windowsx.h>

#include <atomic>
#include <cmath>
#include <format>
#include <future>

using namespace sd;
using namespace sd::canvas;
using namespace sd::test;

namespace
{
    constexpr float kWidth = 1000.f, kHeight = 700.f;   // the window's inside, DIPs

    // A tool with every control a panel can have, which draws everything a tool can, and writes down
    // what the window asks of it.
    class Board final : public ICanvasTool
    {
    public:
        explicit Board(Log& out) : log(out) {}

        Log& log;
        std::vector<Control> controls;
        ViewRotation rotation;
        bool overlay = false, perFile = false, typing = false, can = true;
        std::function<std::unique_ptr<Prepass>()> prepass;
        int steps = 0;
        size_t shown = SIZE_MAX;   // the file that is ready
        ICanvasHost& Host() { return *m_host; }

        std::wstring Title() const override { return L"Board"; }
        std::wstring ToolName() const override { return L"All of it"; }
        wchar_t Icon() const override { return 0xE7A8; }
        std::wstring ApplyLabel() const override { return L"Save all"; }
        bool PerFile() const override { return perFile; }
        void ImageReady(size_t index, int width, int height) override
        {
            shown = index;
            log.push_back(std::format("ready {} {}x{}", index, width, height));
        }
        ViewRotation Rotation() const override { return rotation; }
        std::unique_ptr<Prepass> MakePrepass() override { return prepass ? prepass() : nullptr; }

        void Draw(IPainter& p) const override
        {
            if (!overlay)
                return;
            const auto& c = p.Theme();
            p.ShadeOutside({ 40, 30, 400, 250 }, c.shade);
            p.FillRect({ 60.5, 50.25, 80, 40 }, c.accent.WithAlpha(0.5f));
            p.StrokeRect({ 60.5, 50.25, 80, 40 }, c.line, 1.5f);
            p.StrokeRect({ 160, 50, 90, 60 }, c.accent, 2.f, true);
            p.Line({ 40, 30 }, { 440, 280 }, c.line, 1.f);
            p.DrawEffect(kBlur, Effect::Blur);
            p.DrawEffect(kPixels, Effect::Pixelate);
            p.Grip({ 40, 30 }, false);
            p.Grip({ 440, 280 }, true);
            p.Tag({ 200, 60 }, L"1 of 2", c.accent, c.onAccent);
            p.Tag({ -900, 4000 }, L"Kept inside the view", Color{ 0, 0, 0, 0.7f }, c.handle);
        }
        static constexpr RectD kBlur{ 60, 150, 120, 90 }, kPixels{ 220, 150, 120, 90 };

        CursorShape CursorAt(const Pointer&) const override { return CursorShape::Cross; }
        Response PointerDown(const Pointer& p) override
        {
            Say("down", p);
            return kRedraw;
        }
        Response PointerMove(const Pointer& p) override
        {
            Say("move", p);
            return kRedraw;
        }
        Response PointerUp(const Pointer& p) override
        {
            Say("up", p);
            ++steps;
            return kChanged;
        }
        Response PointerCancel() override
        {
            log.push_back("cancel");
            return kRedraw;
        }
        Response Key(unsigned vk, bool shift, bool ctrl) override
        {
            log.push_back(std::format("key {} {}{}", vk, shift ? "shift " : "", ctrl ? "ctrl" : ""));
            return {};
        }
        bool TextInput() const override { return typing; }
        Response Char(wchar_t ch) override
        {
            log.push_back(std::format("char {}", static_cast<unsigned>(ch)));
            return kRedraw;
        }

        void BuildPanel(std::vector<Control>& out) const override { out = controls; }
        Response OnControl(const ControlEvent& e) override
        {
            log.push_back(std::format("{} index {} value {:.3f} on {} rgb {:06x}{}", e.id, e.index, e.value, e.on, e.rgb, e.final ? "" : " ..."));
            for (auto& c : controls)
                if (c.id == e.id)
                    switch (c.kind)
                    {
                    case ControlKind::Toggle: c.on = e.on; break;
                    case ControlKind::Choice:
                    case ControlKind::Dropdown: c.selected = e.index; break;
                    case ControlKind::Number:
                    case ControlKind::Slider: c.value = e.value; break;
                    case ControlKind::Icons: c.flags[static_cast<size_t>(e.index)] = !c.flags[static_cast<size_t>(e.index)]; break;
                    default: break;   // the swatches too: a click on a custom one that is chosen asks for a colour
                    }
            return e.final ? kChanged : kRedraw;
        }

        nlohmann::json State() const override
        {
            nlohmann::json s = { { "steps", steps } };
            for (const auto& c : controls)
                s[c.id] = { c.value, c.selected, c.on };
            return s;
        }
        void Restore(const nlohmann::json& state) override
        {
            log.push_back("restore " + state.dump());
            steps = state["steps"];
            for (auto& c : controls)
            {
                c.value = state[c.id][0];
                c.selected = state[c.id][1];
                c.on = state[c.id][2];
            }
        }
        bool CanApply(std::wstring* why) const override
        {
            if (!can && why)
                *why = L"Draw something first";
            return can;
        }
        nlohmann::json Params() const override { return State(); }

    private:
        void Say(const char* what, const Pointer& p)
        {
            log.push_back(std::format("{} {:.2f},{:.2f} within {:.2f} clicks {}{}{}{}", what, p.at.x, p.at.y, p.tolerance, p.clicks, p.shift ? " shift" : "",
                                      p.ctrl ? " ctrl" : "", p.alt ? " alt" : ""));
        }
    };

    // Is the editor working for this tool?
    struct AnyTool : ICanvasTool
    {
        static bool Busy(ICanvasTool& tool)
        {
            const ICanvasHost* host = tool.*&AnyTool::m_host;
            return host && host->Busy();
        }
    };

    Control Make(const char* id, ControlKind kind, std::wstring label = {})
    {
        Control c;
        c.id = id;
        c.kind = kind;
        c.label = std::move(label);
        return c;
    }

    // Every kind, so that the first ones are where the tests click them: each row is kPanelGap below the last.
    std::vector<Control> EveryControl(const std::wstring& signature)
    {
        std::vector<Control> all;
        for (const char* id : { "w", "h" })
        {
            auto& c = all.emplace_back(Make(id, ControlKind::Number, id[0] == 'w' ? L"W" : L"H"));
            c.value = id[0] == 'w' ? 480 : 320;
            c.min = 1;
            c.max = 5000;
            c.text = L"px";
            c.half = true;
        }
        auto& ratio = all.emplace_back(Make("ratio", ControlKind::Dropdown, L"Ratio"));
        ratio.options = { L"Free", L"Square", L"4:3", L"3:2", L"16:9", L"A4" };
        ratio.selected = 1;
        auto& turn = all.emplace_back(Make("turn", ControlKind::Slider, L"Straighten"));
        turn.min = -45;
        turn.max = 45;
        turn.value = 12.5;
        turn.decimals = 1;
        turn.text = L"°";
        auto& font = all.emplace_back(Make("font", ControlKind::Dropdown));
        font.fonts = true;
        font.options = { L"Arial", L"Consolas", L"Segoe UI", L"Times New Roman", L"Webdings" };
        font.selected = 1;
        all.emplace_back(Make("wrap", ControlKind::Toggle, L"Auto-wrap")).on = true;
        all.emplace_back(Make("head", ControlKind::Section, L"Size"));
        auto& few = all.emplace_back(Make("few", ControlKind::Choice));
        few.options = { L"Fit", L"Fill", L"Stretch" };
        few.selected = 1;
        auto& many = all.emplace_back(Make("many", ControlKind::Choice));
        many.chips = true;
        many.options = { L"Free", L"Square", L"4:3", L"3:2", L"16:9" };
        many.selected = 3;
        auto& tiles = all.emplace_back(Make("tiles", ControlKind::Choice));
        tiles.options = { L"Arrow", L"Text", L"Box", L"Pen", L"Number", L"Zoom" };
        tiles.icons = { 0xE70F, 0xE8D2, 0xE739, 0xED63, 0xE8EF, 0xE71E };
        tiles.selected = 0;
        auto& note = all.emplace_back(Make("note", ControlKind::Note));
        note.text = L"What this does, told at some length, so that it has to go on to a second line of the panel.";
        auto& colours = all.emplace_back(Make("colour", ControlKind::Swatches, L"Fill"));
        colours.swatches = { Color::Rgb(0), Color::Rgb(0xFFFFFF), Color::Rgb(0xE81123) };
        colours.selected = 0;
        colours.custom = true;
        auto& style = all.emplace_back(Make("style", ControlKind::Icons));
        style.icons = { 0xE8DD, 0xE8DB, 0xE8DC };
        style.options = { L"Bold", L"Italic", L"Underline" };
        style.flags = { true, false, false };
        auto& blur = all.emplace_back(Make("blur", ControlKind::Slider, L"Blur"));
        blur.max = 100;
        blur.value = 30;
        auto& saved = all.emplace_back(Make("saved", ControlKind::Pictures));
        saved.pictures = { signature };
        saved.options = { L"Signature 1" };
        auto& auto_ = all.emplace_back(Make("auto", ControlKind::Button, L"Auto"));
        auto_.icon = 0xE790;
        auto_.primary = auto_.half = true;
        auto& reset = all.emplace_back(Make("reset", ControlKind::Button, L"Reset"));
        reset.half = true;
        reset.enabled = false;
        return all;
    }

    // A picture with something in every part of it; `alpha`: see-through towards its right.
    std::wstring Photo(const TempDir& dir, const wchar_t* name, UINT w, UINT h, bool alpha = false)
    {
        Picture p{ w, h, std::vector<BYTE>(static_cast<size_t>(w) * h * 4) };
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x)
            {
                BYTE* at = &p.px[(static_cast<size_t>(y) * w + x) * 4];
                at[0] = static_cast<BYTE>(x * 255 / w);
                at[1] = static_cast<BYTE>(y * 255 / h);
                at[2] = static_cast<BYTE>(((x / 9) ^ (y / 7)) & 1 ? 210 : 60);
                at[3] = static_cast<BYTE>(alpha ? 255 - x * 255 / w : 255);
            }
        const auto path = dir / name;
        EXPECT_TRUE(SUCCEEDED(SavePicture(p, path)));
        return path;
    }

    // The editor's window, open on `files`, or another of the set's.
    class Window final : public EditorWindow
    {
    public:
        Window(std::vector<std::wstring> files, std::unique_ptr<ICanvasTool> tool, Log& log)
            : Window([&] {
                  EditorRequest request;
                  request.files = std::move(files);
                  request.tool = std::move(tool);
                  request.apply = [&log](nlohmann::json params) { log.push_back("apply " + params.dump()); };
                  request.closed = [&log] { log.push_back("closed"); };
                  return OpenPictureEditor(std::move(request));
              })
        {
        }
        explicit Window(const std::function<bool()>& open) : EditorWindow(L"editor", open) {}
        void Size(float width = kWidth, float height = kHeight, UINT dpi = 96) { EditorWindow::Size(width, height, dpi); }
    };
    void CheckLog(const std::wstring& name, const Log& log) { test::CheckLog(L"editor", name, log); }

    struct OnBoard
    {
        TempDir dir;
        Log log;
        Board* board = nullptr;   // the window's
        std::unique_ptr<Window> window;

        void Open(std::vector<std::wstring> files, const std::function<void(Board&)>& set = {})
        {
            auto tool = std::make_unique<Board>(log);
            board = tool.get();
            board->controls = EveryControl(Photo(dir, L"signature.png", 120, 40, true));
            if (set)
                set(*board);
            window = std::make_unique<Window>(std::move(files), std::move(tool), log);
            ASSERT_TRUE(window->Open());
        }
        void Ready(size_t index = 0)
        {
            window->Until([&] { return board->shown == index; });
        }
        ~OnBoard() { window.reset(); }
    };

    // Where the panel's first rows are (EveryControl).
    constexpr float kPanelLeft = kWidth - chrome::kPanelWidth + chrome::kPanelPadX, kPanelRight = kWidth - chrome::kPanelPadX;
    constexpr float kContentTop = chrome::kToolBarHeight + chrome::kPanelPadY + chrome::kPanelTitleHeight + chrome::kPanelGap;
    constexpr float Row(int n) { return kContentTop + static_cast<float>(n) * (chrome::kControlHeight + chrome::kPanelGap) + chrome::kControlHeight / 2; }
    constexpr float kMiddle = (kPanelLeft + kPanelRight) / 2;

    // Where a part of the 480 x 320 picture is when it is fit: at its own size in the middle of the stage.
    D2D1_RECT_F OnStage(const RectD& r)
    {
        const auto stage = chrome::LayoutFrame(kWidth, kHeight).stage;
        const float x = (stage.left + stage.right - 480) / 2 + static_cast<float>(r.x), y = (stage.top + stage.bottom - 320) / 2 + static_cast<float>(r.y);
        return D2D1::RectF(x, y, x + static_cast<float>(r.w), y + static_cast<float>(r.h));
    }
    constexpr float kStageX = (kWidth - chrome::kPanelWidth) / 2, kStageY = (chrome::kToolBarHeight + kHeight - chrome::kFooterHeight) / 2;
}

TEST(EditorDrawing, TheWindowAndItsPanelLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    OnBoard on;
    on.Open({ Photo(on.dir, L"Sunset over the bay.png", 480, 320) });
    auto& w = *on.window;
    w.Size();
    w.Check(L"opening");
    on.Ready();
    w.Check(L"light");
    w.Check(L"dark", true);
    w.Move(kMiddle, Row(1));
    w.Check(L"hover");
    w.Click(kMiddle, Row(1));
    w.Check(L"list-open");
    w.Key(VK_DOWN);
    w.Key(VK_DOWN);
    w.Check(L"list-keys", true);
    w.Key(VK_ESCAPE);
    w.Click(kMiddle, Row(3));
    w.Check(L"fonts-open");
    w.Key(VK_ESCAPE);
    w.Click(kPanelRight + 10 - 50, chrome::kToolBarHeight / 2);   // the zoom's field
    w.Check(L"zoom-open");
    w.Key(VK_ESCAPE);
    // The rest of the panel; its saved signature comes from a worker.
    w.Wheel(kMiddle, 400, -20);
    w.Until([&] {
        // The tile is the panel's last row but one: plain paper until the signature is on it.
        const Picture now = w.Shown();
        const auto at = [&](UINT x) { return *reinterpret_cast<const uint32_t*>(&now.px[(static_cast<size_t>(548) * now.w + x) * 4]); };
        const UINT left = static_cast<UINT>(kPanelLeft) + 30;
        for (UINT x = left; x < left + 60; ++x)
            if (at(x) != at(left))
                return true;
        return false;
    });
    w.Check(L"scrolled");
    w.Check(L"scrolled-dark", true);
    w.Size(kWidth, kHeight, 144);
    w.Check(L"150");
    w.Size(760, 480);
    w.Check(L"smallest");
}

TEST(EditorDrawing, WhatAToolDrawsLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    OnBoard on;
    on.Open({ Photo(on.dir, L"photo.png", 480, 320) });
    auto& w = *on.window;
    w.Size();
    on.Ready();
    on.board->overlay = true;   // only now, so that nothing of it is made yet
    w.Check(L"overlay-making");
    w.UntilDrawn({ OnStage(Board::kBlur), OnStage(Board::kPixels) });
    w.Check(L"overlay");
    w.Check(L"overlay-dark", true);
    w.Wheel(kStageX + 40, kStageY, 3);
    w.Check(L"overlay-zoomed");
    on.board->overlay = false;
    on.board->rotation = { 1, 0 };
    w.Check(L"turned");
    on.board->rotation = { 2, 7.5 };
    w.Check(L"turned-more");
    on.board->rotation = { 3, -20 };
    w.Check(L"turned-back");
}

TEST(EditorDrawing, SeeThroughSmallAndUnreadablePicturesLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    {
        OnBoard on;
        on.Open({ Photo(on.dir, L"see-through.png", 480, 320, true), Photo(on.dir, L"tiny.png", 24, 16), on.dir / L"not a picture.png" }, [](Board& b) { b.perFile = true; });
        WriteText(on.dir / L"not a picture.png", "words");
        auto& w = *on.window;
        w.Size();
        on.Ready();
        w.Check(L"see-through");
        w.Check(L"see-through-dark", true);
        w.Key(VK_NEXT);
        on.Ready(1);
        w.Wheel(kStageX, kStageY, 14);
        w.Check(L"pixels");
        w.Key(VK_NEXT);
        const Picture opening = w.Shown();
        w.Until([&] { return w.Shown().px != opening.px; });
        w.Check(L"unreadable");
    }
    {
        // Larger than the stage, and a job under way; then one that can't be applied.
        OnBoard on;
        on.Open({ Photo(on.dir, L"large.png", 1800, 900), Photo(on.dir, L"another.png", 480, 320) });
        auto& w = *on.window;
        w.Size();
        on.Ready();
        std::promise<void> go;
        bool then = false;
        on.board->Host().RunAsync([gate = go.get_future().share(), &then](std::stop_token) {
            gate.wait();
            return std::function<void()>([&then] { then = true; });
        });
        w.Check(L"working");
        on.board->Host().SetStatus(L"Reading the text");
        w.Check(L"working-on");
        go.set_value();
        w.Until([&] { return then; });
        on.board->Host().SetStatus(L"");
        on.board->can = false;
        w.Check(L"cannot-apply");
    }
}

TEST(EditorDrawing, TheCheckBeforeItLooksAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    for (const bool open : { true, false })
    {
        OnBoard on;
        std::promise<void> go;
        std::atomic<bool> told = false;
        on.Open({ Photo(on.dir, L"photo.png", 480, 320) }, [&](Board& b) {
            b.prepass = [&, gate = go.get_future().share()] {
                auto p = std::make_unique<Prepass>();
                p->message = L"Checking 3 photos for personal details";
                p->run = [&told, gate, open](std::stop_token, const std::function<void(double)>& progress) {
                    progress(0.4);
                    told = true;
                    gate.wait();
                    return open;
                };
                return p;
            };
        });
        auto& w = *on.window;
        w.Until([&] { return told.load(); });
        w.Run();   // what it told of how far it is
        w.Size(440, 150);
        if (open)
        {
            w.Check(L"checking");
            w.Check(L"checking-dark", true);
        }
        go.set_value();
        if (open)
        {
            on.Ready();
            w.Size();
            w.Check(L"after-checking");
        }
        else
            w.Until([&] { return !w.Open(); });
        on.window.reset();
        CheckLog(open ? L"checked-and-opened" : L"checked-and-applied", on.log);
    }
}

TEST(EditorDrawing, TheRealToolsLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TempDir dir;
    Log log;
    const std::vector<std::wstring> files = { Photo(dir, L"first.png", 480, 320), Photo(dir, L"second.png", 320, 480) };
    const auto open = [&](std::unique_ptr<ICanvasTool> tool) {
        auto& its = *tool;
        auto w = std::make_unique<Window>(files, std::move(tool), log);
        EXPECT_TRUE(w->Open());
        w->Size();
        const Picture opening = w->Shown();
        w->Until([&] { return w->Shown().px != opening.px && !AnyTool::Busy(its); });
        return w;
    };
    {
        auto w = open(std::make_unique<crop::CropTool>(files.size()));
        w->Check(L"crop");
        w->Check(L"crop-dark", true);
        w->Down(OnStage({ 0, 0, 0, 0 }).left, OnStage({ 0, 0, 0, 0 }).top);
        w->Move(OnStage({ 90, 60, 0, 0 }).left, OnStage({ 90, 60, 0, 0 }).top);
        w->Up(OnStage({ 90, 60, 0, 0 }).left, OnStage({ 90, 60, 0, 0 }).top);
        w->Check(L"crop-dragged");
    }
    {
        auto tool = std::make_unique<redact::RedactTool>(files, redact::RedactTool::Mode::Redact);
        auto* redact = tool.get();
        auto w = open(std::move(tool));
        redact->Propose(0, { { 40, 40, 140, 30 }, { 220, 120, 120, 90 } }, "text", { L"email", L"phone" });
        w->Check(L"redact");
        w->Check(L"redact-dark", true);
    }
    {
        auto w = open(photo::MakeEditTool(files, nlohmann::json::object()));
        w->Check(L"edit-photos");
        w->Check(L"edit-photos-dark", true);
    }
}

// Every place on the panel clicked, row by row, and what each click did.
TEST(EditorDrawing, ClicksOnThePanelDoAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    OnBoard on;
    on.Open({ Photo(on.dir, L"photo.png", 480, 320) });
    auto& w = *on.window;
    w.Size();
    on.Ready();
    for (const int scrolled : { 0, -20 })
    {
        w.Wheel(kMiddle, 400, scrolled);
        for (float y = kContentTop - 10; y < kHeight - chrome::kFooterHeight; y += 13)
            for (float x = kPanelLeft + 5; x < kPanelRight; x += 41)
            {
                w.Shown();   // lays the panel out as it is now
                on.log.push_back(std::format("at {:.0f},{:.0f}", x, y));
                w.Click(x, y);
                ASSERT_TRUE(w.Open());
            }
        w.Click(kPanelLeft + 5, kContentTop - 30);   // closes a list still open
    }
    on.window.reset();
    CheckLog(L"panel-clicks", on.log);
}

TEST(EditorDrawing, TheMouseAndTheKeyboardDoAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    OnBoard on;
    on.Open({ Photo(on.dir, L"first.png", 480, 320), Photo(on.dir, L"second.png", 320, 480) }, [](Board& b) { b.perFile = true; });
    auto& w = *on.window;
    auto& log = on.log;
    w.Size();
    on.Ready();
    const auto part = [&](const char* name) {
        w.Shown();
        log.push_back(std::string("--- ") + name);
    };
    part("a drag, and one that Esc stops");
    w.Down(200, 300);
    w.Move(260, 340);
    w.Up(300, 360);
    w.Down(200, 300);
    w.Key(VK_ESCAPE);
    w.Up(210, 300);
    part("two clicks, three, and the capture lost");
    w.Click(250, 250);
    w.Send(WM_LBUTTONDBLCLK, MK_LBUTTON, w.At(250, 250));
    w.Up(250, 250);
    w.Click(251, 250);
    w.Click(251, 250);
    w.Down(220, 220);
    ReleaseCapture();
    part("zoom and pan");
    w.Wheel(300, 300, 2);
    w.Click(300, 300);
    w.Click(100, 100);
    w.Send(WM_KEYDOWN, VK_SPACE);
    w.Down(300, 300);
    w.Move(340, 320);
    w.Up(340, 320);
    w.Send(WM_KEYUP, VK_SPACE);
    w.Click(300, 300);
    w.Key('1', true);
    w.Click(300, 300);
    w.Key(VK_OEM_PLUS, true);
    w.Click(300, 300);
    w.Key(VK_OEM_MINUS, true);
    w.Key(VK_OEM_MINUS, true);
    w.Click(300, 300);
    w.Key('0', true);
    w.Click(300, 300);
    part("the zoom's list");
    w.Click(kWidth - chrome::kBarPadX - 40, chrome::kToolBarHeight / 2);
    for (int i = 0; i < 4; ++i)
        w.Key(VK_DOWN);
    w.Key(VK_RETURN);
    w.Click(300, 300);
    w.Key('0', true);
    part("a number typed, kept, left by Tab and given up");
    w.Click(kPanelLeft + 60, Row(0));
    for (int i = 0; i < 4; ++i)
        w.Key(VK_BACK);
    w.Type(L"64x0,5");
    w.Key(VK_TAB);
    w.Key(VK_BACK);
    w.Type(L"99999");
    w.Key(VK_RETURN);
    w.Click(kPanelLeft + 60, Row(0));
    w.Type(L"7");
    w.Key(VK_ESCAPE);
    part("a slider dragged past its ends");
    w.Down(kMiddle, Row(2) + 10);
    w.Move(kPanelRight + 300, Row(2));
    w.Move(kPanelLeft - 300, Row(2));
    w.Up(kPanelLeft + 60, Row(2));
    part("a list searched, and the fonts' by its keys");
    w.Click(kMiddle, Row(1));
    w.Type(L"9");
    w.Key(VK_RETURN);
    w.Key('F', true, true);
    w.Type(L"se");
    w.Key(VK_DOWN);
    w.Key(VK_UP);
    w.Key(VK_RETURN);
    part("undo and redo");
    for (int i = 0; i < 3; ++i)
        w.Key('Z', true);
    w.Key('Y', true);
    w.Key('Z', true, true);
    w.Click(200, 200);
    w.Key('Y', true);
    part("the tool's keys, and typing in it");
    w.Key(VK_DELETE);
    w.Key(VK_LEFT, false, true);
    w.Key('A', true);
    on.board->typing = true;
    w.Type(L"Hi");
    w.Key(VK_RETURN);
    w.Key(VK_ESCAPE);
    on.board->typing = false;
    part("the next file and back");
    w.Key(VK_NEXT);
    on.Ready(1);
    w.Shown();
    w.Click(300, 300);
    w.Key(VK_PRIOR);
    on.Ready(0);
    part("Cancel pressed and left, then Enter");
    w.Down(kWidth - 130, kHeight - 28);
    w.Up(10, 100);
    on.board->can = false;
    w.Key(VK_RETURN);
    on.board->can = true;
    w.Key(VK_RETURN);
    EXPECT_FALSE(w.Open());
    on.window.reset();
    CheckLog(L"mouse-and-keyboard", log);
}

TEST(EditorDrawing, TheSignaturePadLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    Log log;
    bool done = false;
    Window w([&] {
        return OpenSignaturePad(nullptr, false, [&](std::shared_ptr<const Raster> ink, bool remember) {
            log.push_back(std::format("{} remember {}", ink && !ink->Empty() ? "ink" : "nothing", remember));
            done = true;
        });
    });
    ASSERT_TRUE(w.Open());
    constexpr float kW = 600, kH = 420;
    w.Size(kW, kH);
    w.Check(L"pad");
    w.Check(L"pad-dark", true);
    const auto stroke = [&](float x, float y) {
        w.Move(x, y);
        w.Down(x, y);
        for (int i = 1; i <= 30; ++i)
            w.Move(x + static_cast<float>(i) * 5, y + 24 * std::sin(static_cast<float>(i) / 3));
        w.Up(x + 150, y);
    };
    stroke(120, 200);
    stroke(300, 190);
    w.Click(480, 240);   // a dot
    w.Check(L"pad-signed");
    w.Key('Z', true);    // the last stroke: the dot
    w.Click(kW - 16 - 22, kH - 100 + 16);   // the second ink
    w.Move(60, kH - 100 + 16);              // over Clear
    w.Check(L"pad-ink");
    w.Click(kW / 2, kH - 60);               // nothing there
    w.Click(16 + 210, kH - 32);             // Remember, off
    w.Check(L"pad-remember", true);
    w.Click(130, 66);                       // From a photo
    w.Move(kW / 2, 230);                    // over Choose a picture
    w.Check(L"pad-photo");
    w.Check(L"pad-photo-dark", true);
    w.Click(40, 66);                        // Draw again: the strokes are still there
    w.Size(kW, kH, 144);
    w.Check(L"pad-150");
    w.Size(460, 340);
    w.Check(L"pad-smallest");
    w.Key(VK_RETURN);
    w.Check(L"pad-saving");
    w.Until([&] { return done; });
    EXPECT_FALSE(w.Open());
    CheckLog(L"pad", log);

    // Cleared, there is nothing to add; Esc leaves.
    log.clear();
    Window empty([&] { return OpenSignaturePad(nullptr, false, [&](std::shared_ptr<const Raster>, bool) { log.push_back("done"); }); });
    ASSERT_TRUE(empty.Open());
    empty.Size(kW, kH);
    empty.Click(200, 200);
    empty.Key(VK_DELETE);
    empty.Key(VK_RETURN);
    EXPECT_TRUE(empty.Open());
    empty.Key(VK_ESCAPE);
    EXPECT_FALSE(empty.Open());
    EXPECT_TRUE(log.empty());
}
