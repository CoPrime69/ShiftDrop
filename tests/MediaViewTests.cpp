// The video and audio editor (mediaeditor/MediaView.h) without a window: what is chosen in it is what is
// handed on. How it looks is recorded on Windows (platform/win/WinMediaDrawingTests.cpp).
#include "EditorChrome.h"
#include "TestUtil.h"
#include "TestViewHost.h"
#include "mediaeditor/MediaLoader.h"
#include "mediaeditor/MediaView.h"
#include "platform/WinTypes.h"

#include <gtest/gtest.h>

#include <map>

using namespace sd;
using namespace sd::mediatools;
using namespace sd::test;
using nlohmann::json;

namespace
{
    // Files the editor never really opens: 20 s of 1280 x 720 at 30 fps, or as long a song; "broken" can't be read.
    struct TestFiles
    {
        MediaReader before = Reader();
        TestFiles()
        {
            Reader().probe = [](const FfmpegEngine&, const std::wstring& path, std::stop_token) {
                ProbeInfo info;
                if (path.find(L"broken") != std::wstring::npos)
                    return info;
                info.media.durationUs = 20'000'000;
                info.media.audioCodec = "aac";
                info.channels = 2;
                info.sampleRate = 48000;
                if (path.ends_with(L".mp4"))
                {
                    info.media.videoCodec = "h264";
                    info.media.fps = 30;
                    info.media.width = info.width = 1280;
                    info.media.height = info.height = 720;
                }
                return info;
            };
            Reader().frame = [](const FfmpegEngine&, const std::wstring&, const ProbeInfo& info, int64_t, int maxW, int maxH, bool, const TempFolder&, std::stop_token, Frame& out) {
                FitFrame(info, maxW, maxH, out.w, out.h);
                out.bgra.assign(static_cast<size_t>(out.w) * out.h, 0xFF808080);
                return true;
            };
            Reader().waveform = [](const FfmpegEngine&, const std::wstring&, int rate, const TempFolder&, std::stop_token, std::vector<int16_t>& out, const ProgressFn&, int64_t us) {
                out.assign(static_cast<size_t>(us / 1'000'000 * rate), 8000);
                return true;
            };
        }
        ~TestFiles() { Reader() = before; }
    };

    class Editor final : public TestViewHost<MediaHost>
    {
    public:
        Editor(EditorTool tool, std::vector<std::wstring> files, json given = json::object())
        {
            EditorRequest request;
            request.tool = tool;
            request.title = ToolTitle(tool);
            request.files = std::move(files);
            request.params = std::move(given);
            request.ffmpeg = std::make_shared<FfmpegEngine>(L"no-ffmpeg-in-these-tests");
            m_video = IsVideoTool(tool);
            Put(std::make_unique<MediaView>(std::move(request), [this](json p, std::vector<std::wstring> f) {
                EXPECT_TRUE(hidden) << "it should be out of the way first";
                params = std::move(p);
                handed = std::move(f);
            }, *this), kSize);
        }

        void StartTimer(int timer, unsigned) override { timers[timer] = true; }
        void StopTimer(int timer) override { timers[timer] = false; }
        void ShowCursor(canvas::CursorShape shape) override { cursor = shape; }
        bool HasFocus() const override { return true; }
        bool PasteText(std::wstring& text) override
        {
            text = clipboard;
            return !clipboard.empty();
        }
        bool PickFiles(const std::wstring&, const std::wstring&, const std::wstring&, std::vector<std::wstring>& files) override
        {
            files = picks;
            return !files.empty();
        }
        void Tell(const std::wstring& title, const std::wstring& text) override { told = title + L": " + text; }
        void Beep() override { ++beeps; }
        void Hide() override { hidden = true; }

        void Loaded(const std::wstring& text = L"/ 00:00:20.000")
        {
            RunUntil([&] { return Says(text); });
        }
        void Gone()
        {
            RunUntil([&] { return !Open(); });
        }
        void Type(std::wstring_view text)
        {
            for (const wchar_t ch : text)
                m_view->Char(ch, {});
        }
        void Drag(D2D1_POINT_2F from, D2D1_POINT_2F to)
        {
            Press(from);
            Move({ (from.x + to.x) / 2, (from.y + to.y) / 2 });
            Move(to);
            Release(to);
        }
        // On the track or the ruler over it, at a part of the clip.
        D2D1_POINT_2F Track(float part) const { return { 16 + part * kContent, m_video ? kBottom - 48 : 200 }; }
        D2D1_POINT_2F Ruler(float part) const { return { 16 + part * kContent, m_video ? kBottom - 92 : chrome::kToolBarHeight + 16 }; }
        static constexpr D2D1_SIZE_F kSize{ 1200, 780 };
        static constexpr float kContent = 1200 - chrome::kPanelWidth - 32, kBottom = 780 - chrome::kFooterHeight - 16;

        json params;
        std::vector<std::wstring> handed, picks;
        std::wstring clipboard, told;
        std::map<int, bool> timers;
        canvas::CursorShape cursor = canvas::CursorShape::Arrow;
        int beeps = 0;
        bool hidden = false;

    private:
        bool m_video = false;
    };

    json Of(const Editor& e, const char* file) { return e.params.at("perFile").at(file); }
}

TEST(MediaView, TrimKeepsWhatIsBetweenInAndOut)
{
    TestFiles media;
    Editor e(EditorTool::TrimVideo, { L"a.mp4" });
    EXPECT_EQ(e.title, L"a.mp4 · Video editor");
    e.Loaded();
    e.Key(VK_RETURN);   // all of it is kept: nothing to do
    EXPECT_TRUE(e.Open());
    for (int i = 0; i < 3; ++i)
        e.Key(VK_RIGHT, Editor::kShift);
    e.Key('I');
    e.Key(VK_END);
    for (int i = 0; i < 5; ++i)
        e.Key(VK_LEFT, Editor::kShift);
    e.Key('O');   // the frame at the playhead is the last one kept
    e.Key(VK_RETURN);
    e.Gone();
    EXPECT_EQ(e.handed, std::vector<std::wstring>{ L"a.mp4" });
    EXPECT_EQ(e.params["tool"], "video.trim");
    EXPECT_EQ(e.params["part"], "keep");
    EXPECT_NEAR(Of(e, "a.mp4")["start"].get<double>(), 3, 0.001);
    EXPECT_NEAR(Of(e, "a.mp4")["end"].get<double>(), 15, 0.001);
}

TEST(MediaView, FilesGoByOneAtATimeAndCanBeSkipped)
{
    TestFiles media;
    Editor e(EditorTool::TrimVideo, { L"a.mp4", L"broken.mp4", L"c.mp4" });
    e.Loaded();
    EXPECT_TRUE(e.Says(L"File 1 of 3"));
    EXPECT_TRUE(e.Says(L"Next file"));
    e.Key(VK_RIGHT, Editor::kShift);
    e.Key('I');
    e.Key(VK_RETURN);
    e.Loaded(L"This file has no video to edit.");
    EXPECT_EQ(e.title, L"broken.mp4 · Video editor");
    e.Key(VK_RETURN);   // can't be trimmed
    EXPECT_TRUE(e.Says(L"File 2 of 3"));
    e.Key(VK_TAB, Editor::kShift);   // the last of its buttons: Skip this file
    e.Key(VK_SPACE);
    e.Loaded();
    e.Key(VK_RIGHT, Editor::kShift);
    e.Key(VK_RIGHT, Editor::kShift);
    e.Key('O');
    e.Key(VK_RETURN);
    e.Gone();
    EXPECT_EQ(e.handed, (std::vector<std::wstring>{ L"a.mp4", L"c.mp4" }));
    EXPECT_FALSE(e.params["perFile"].contains("broken.mp4"));
}

TEST(MediaView, ATimeCanBeTypedOrPasted)
{
    TestFiles media;
    Editor e(EditorTool::TrimVideo, { L"a.mp4" });
    e.Loaded();
    const D2D1_POINT_2F time{ 100, Editor::kBottom - 132 };
    e.Click(time);
    e.Type(L"nonsense");
    e.Key(VK_RETURN);
    EXPECT_EQ(e.beeps, 1);
    e.Key(VK_ESCAPE);
    EXPECT_TRUE(e.Open());   // it only gave the typing up
    e.Click(time);
    e.clipboard = L"0:05\r\n";
    e.Key('V', Editor::kCtrl);
    e.Key(VK_RETURN);
    e.Key('I');
    e.Key(VK_RETURN);
    e.Gone();
    EXPECT_NEAR(Of(e, "a.mp4")["start"].get<double>(), 5, 0.001);
}

TEST(MediaView, DraggingOnThePictureCropsAndRedacts)
{
    TestFiles media;
    Editor e(EditorTool::CropVideo, { L"a.mp4" });
    e.Loaded();
    const float top = chrome::kToolBarHeight + 4;
    const RectF shown = FitInside(1280, 720, RectF{ 16, top, Editor::kContent, Editor::kBottom - 160 - top }.Inset(10));
    const auto at = [&](float x, float y) { return D2D1_POINT_2F{ shown.x + x * shown.w / 1280, shown.y + y * shown.h / 720 }; };
    // All of it at first: smaller by a corner, then another box drawn from outside that one.
    e.Press(at(1280, 720));
    e.Move(at(1100, 650));
    e.Move(at(1000, 600));
    EXPECT_EQ(e.cursor, canvas::CursorShape::SizeNWSE);
    e.Release(at(1000, 600));
    e.Press(at(1200, 700));
    e.Move(at(700, 500));
    e.Move(at(400, 200));
    EXPECT_EQ(e.cursor, canvas::CursorShape::Cross);
    e.Release(at(400, 200));
    e.Key(VK_RETURN);
    e.Gone();
    const auto box = Of(e, "a.mp4")["box"];
    EXPECT_NEAR(box[0].get<int>(), 400, 3);
    EXPECT_NEAR(box[1].get<int>(), 200, 3);
    EXPECT_NEAR(box[2].get<int>(), 800, 4);
    EXPECT_NEAR(box[3].get<int>(), 500, 4);

    Editor r(EditorTool::RedactVideo, { L"a.mp4" }, { { "style", "solid" } });
    r.Loaded();
    r.Key(VK_RETURN);   // nothing is covered yet
    EXPECT_TRUE(r.Open());
    r.Drag(at(100, 100), at(300, 200));
    r.Key(VK_RIGHT, Editor::kShift);
    r.Key('I');   // from the first second on
    r.Key('M');   // another, in the middle
    r.Key(VK_DELETE);
    r.Key(VK_RETURN);
    r.Gone();
    const auto boxes = Of(r, "a.mp4")["boxes"];
    ASSERT_EQ(boxes.size(), 1u);
    EXPECT_NEAR(boxes[0]["x"].get<int>(), 100, 3);
    EXPECT_NEAR(boxes[0]["w"].get<int>(), 200, 4);
    EXPECT_NEAR(boxes[0]["start"].get<double>(), 1, 0.001);
    EXPECT_EQ(boxes[0]["style"], "solid");
}

TEST(MediaView, ToolsShareTheWindow)
{
    TestFiles media;
    Editor e(EditorTool::TrimVideo, { L"a.mp4" });
    e.Loaded();
    e.Key('6', Editor::kCtrl);   // Split
    e.Loaded(L"Cut here");
    for (const float part : { 0.25f, 0.5f, 0.75f })
    {
        e.Click(e.Ruler(part));
        e.Key('M');
    }
    e.Key('M');   // there is a cut there already
    EXPECT_EQ(e.beeps, 1);
    EXPECT_TRUE(e.Says(L"Split into 4 parts"));
    e.Drag(e.Track(0.5f), e.Track(0.6f));
    e.Key(VK_RETURN);
    e.Gone();
    EXPECT_EQ(e.params["tool"], "video.split");
    const auto points = Of(e, "a.mp4")["points"];
    ASSERT_EQ(points.size(), 3u);
    EXPECT_NEAR(points[0].get<double>(), 5, 0.05);
    EXPECT_NEAR(points[1].get<double>(), 12, 0.05);
    EXPECT_NEAR(points[2].get<double>(), 15, 0.05);
}

TEST(MediaView, ClipsAreJoinedInTheirOrder)
{
    TestFiles media;
    Editor e(EditorTool::JoinVideos, { L"a.mp4", L"b.mp4", L"c.mp4" });
    e.Loaded(L"00:01:00.000");   // all of them
    e.picks = { L"d.mp4" };
    e.Key(VK_DOWN);
    e.Key(VK_DOWN, Editor::kAlt);   // b a c
    e.Key(VK_DOWN);
    e.Key(VK_DELETE);               // b a
    EXPECT_TRUE(e.Says(L"Join 2 clips"));
    e.Key(VK_RETURN);
    e.Gone();
    EXPECT_EQ(e.handed, (std::vector<std::wstring>{ L"b.mp4", L"a.mp4" }));
    EXPECT_EQ(e.params["tool"], "video.join");
}

TEST(MediaView, APictureThatCantBeReadIsToldUnderTheToolsName)
{
    TestFiles media;
    Editor e(EditorTool::TrimAudio, { L"song.mp3" });
    e.Loaded();
    for (int i = 1; i <= 9 && !e.Says(L"Background"); ++i)
        e.Key(static_cast<unsigned>('0' + i), Editor::kCtrl);   // to the Visualizer
    e.picks = { L"no such picture.png" };
    for (int i = 0; i < 40 && e.told.empty() && e.Open(); ++i)
    {
        e.Key(VK_TAB);
        if (e.Says(L"Choose a picture\u2026"))
            e.Click({ 1200 - chrome::kPanelWidth + 100, chrome::kToolBarHeight + 60.f + static_cast<float>(i) * 10 });
    }
    EXPECT_EQ(e.told, std::wstring(ToolTitle(EditorTool::AudioVisualizer)) + L": This picture could not be opened.");
}

TEST(MediaView, PartsOfASongAreBleeped)
{
    TestFiles media;
    Editor e(EditorTool::BleepAudio, { L"song.mp3" });
    EXPECT_EQ(e.title, L"song.mp3 · Audio editor");
    e.Loaded();
    e.RunUntil([&] { return !e.Says(L"Reading the sound… 0%"); });
    e.Drag(e.Track(0.25f), e.Track(0.5f));
    e.Click(e.Ruler(0.75f));
    e.Key('M');   // a second, from the playhead
    EXPECT_TRUE(e.Says(L"Bleep 2"));
    e.Key(VK_RETURN);
    e.Gone();
    const auto ranges = Of(e, "song.mp3")["ranges"];
    ASSERT_EQ(ranges.size(), 2u);
    EXPECT_NEAR(ranges[0][0].get<double>(), 5, 0.05);
    EXPECT_NEAR(ranges[0][1].get<double>(), 10, 0.05);
    EXPECT_NEAR(ranges[1][0].get<double>(), 15, 0.05);
    EXPECT_NEAR(ranges[1][1].get<double>(), 16, 0.05);
}

TEST(MediaView, ClosingWhileItReadsIsSafe)
{
    TestFiles media;
    for (int i = 0; i < 20; ++i)
    {
        Editor e(i % 2 ? EditorTool::TrimVideo : EditorTool::TrimAudio, { L"a.mp4", L"b.mp4", L"c.mp4" });
        if (i % 3)
            e.Loaded();
        e.Key(VK_ESCAPE);
        e.Gone();
        EXPECT_TRUE(e.handed.empty());
        for (const auto& [timer, running] : e.timers)
            EXPECT_FALSE(running && timer == 3) << "still playing";
    }
}
