// The video and audio editor's look and behaviour are locked: this opens its real window, sends it what
// Windows would, and compares what it shows with recorded pictures (Pictures.h) and what it hands on with
// recorded lists (pictures/media/*.txt). What it reads of a file is the test's own, not ffmpeg's, whose
// pixels can differ from one processor to another.
#include "EditorChrome.h"
#include "EditorWindows.h"
#include "mediaeditor/EditorApi.h"
#include "mediaeditor/MediaLoader.h"

#include <atomic>
#include <format>

using namespace sd;
using namespace sd::test;
using mediatools::EditorTool;

namespace
{
    // ---- The files ----------------------------------------------------------------------------------

    std::atomic<int> g_reading = 0;
    std::atomic<ULONGLONG> g_lastRead = 0;
    struct Reading
    {
        Reading() { ++g_reading; }
        ~Reading()
        {
            g_lastRead = GetTickCount64();
            --g_reading;
        }
    };

    mediatools::ProbeInfo ProbeFile(const FfmpegEngine&, const std::wstring& path, std::stop_token)
    {
        const Reading reading;
        mediatools::ProbeInfo info;
        const auto name = FileName(path);
        if (name.starts_with(L"broken"))
            return info;
        const bool song = name.starts_with(L"song"), tall = name.starts_with(L"tall");
        info.media.durationUs = song ? 180'500'000 : tall ? 8'000'000 : 20'000'000;
        if (!song)
        {
            info.media.videoCodec = "h264";
            info.media.width = info.width = tall ? 720 : 1280;
            info.media.height = info.height = tall ? 1280 : 720;
            info.media.fps = tall ? 25 : 30;
        }
        if (!tall)
        {
            info.media.audioCodec = song ? "mp3" : "aac";
            info.channels = 2;
            info.sampleRate = song ? 44100 : 48000;
        }
        return info;
    }

    // A frame that tells its time by its red, and how it was asked for by its green; a dark corner at the top
    // left shows which way up it is.
    bool ReadFrame(const FfmpegEngine&, const std::wstring&, const mediatools::ProbeInfo& info, int64_t us, int maxW, int maxH, bool fast, const TempFolder&,
                   std::stop_token, mediatools::Frame& out)
    {
        const Reading reading;
        mediatools::FitFrame(info, maxW, maxH, out.w, out.h);
        out.bgra.resize(static_cast<size_t>(out.w) * out.h);
        const uint32_t red = static_cast<uint32_t>(40 + us / 100'000 % 200), green = fast ? 90 : 150;
        for (int y = 0; y < out.h; ++y)
            for (int x = 0; x < out.w; ++x)
            {
                const bool corner = x < out.w / 6 && y < out.h / 6;
                const uint32_t blue = static_cast<uint32_t>(60 + x * 120 / out.w);
                out.bgra[static_cast<size_t>(y) * out.w + x] = corner ? 0xFF141414 : 0xFF000000 | red << 16 | green << 8 | blue;
            }
        return true;
    }

    // A tone that swells and fades every few seconds. Whole numbers only, so it is the same everywhere.
    bool ReadWaveform(const FfmpegEngine&, const std::wstring&, int rate, const TempFolder&, std::stop_token, std::vector<int16_t>& out, const ProgressFn&, int64_t us)
    {
        const Reading reading;
        out.resize(static_cast<size_t>(us / 1000 * rate / 1000));
        for (size_t i = 0; i < out.size(); ++i)
        {
            const int64_t swell = static_cast<int64_t>(i * 1000 / rate) % 9000;   // ms
            const int64_t loud = swell < 6000 ? swell * 4 : (9000 - swell) * 8;
            const int64_t wave = static_cast<int64_t>(i % 16) - 8;
            out[i] = static_cast<int16_t>(loud * wave / 8);
        }
        return true;
    }

    // Instead of ffmpeg, while it lives; and the editor opens as it does in the app.
    struct TestMedia
    {
        mediatools::MediaReader reader = mediatools::Reader();
        TestMedia()
        {
            mediatools::Reader() = { &ProbeFile, &ReadFrame, &ReadWaveform, nullptr };
            mediatools::InstallEditorWindow();
        }
        ~TestMedia()
        {
            mediatools::Reader() = reader;
            mediatools::SetEditorOpener(nullptr);
        }
    };

    // ---- The window ---------------------------------------------------------------------------------

    constexpr float kPanelW = chrome::kPanelWidth, kTop = chrome::kToolBarHeight + 4;

    class Media final : public EditorWindow
    {
    public:
        Media(EditorTool tool, const std::vector<std::wstring>& names, Log& log, nlohmann::json params = nlohmann::json::object())
            : EditorWindow(L"media", [&] {
                  mediatools::EditorRequest request;
                  request.tool = tool;
                  request.title = mediatools::ToolTitle(tool);
                  for (const auto& name : names)
                      request.files.push_back(L"C:\\Clips\\" + name);
                  request.params = std::move(params);
                  request.ffmpeg = std::make_shared<FfmpegEngine>(L"C:\\Clips\\ffmpeg.exe");
                  return mediatools::OpenEditor(nullptr, std::move(request), [&log](nlohmann::json given, std::vector<std::wstring> files) {
                      log.push_back("params " + given.dump());
                      for (const auto& f : files)
                          log.push_back("file " + Narrow(f));
                  });
              }),
              m_video(mediatools::IsVideoTool(tool))
        {
            if (Open())
                SetFocus(Handle());
        }

        void Size(float width, float height, UINT dpi = 96)
        {
            m_w = width;
            m_h = height;
            EditorWindow::Size(width, height, dpi);
        }
        // Until everything it asked for has come: nothing has been read for a while (its thumbnails wait for
        // a timer of their own), and what was has been taken.
        void Ready()
        {
            g_lastRead = GetTickCount64();
            Until([] { return g_reading == 0 && GetTickCount64() - g_lastRead > 400; });
            Run();
        }

        // Where things are (DIPs), as the window lays them out.
        float ContentW() const { return m_w - kPanelW - 32; }
        float Bottom() const { return m_h - chrome::kFooterHeight - 16; }
        float TrackY() const { return m_video ? Bottom() - 48 : kTop + 24 + 60; }
        float RulerY() const { return m_video ? Bottom() - 92 : kTop + 12; }
        float TransportY() const { return m_video ? Bottom() - 132 : Bottom() - 20; }
        float ScrollY() const { return m_video ? Bottom() - 5 : Bottom() - 55; }
        // At a part of the clip, when all of it shows.
        float At(double part) const { return 16 + static_cast<float>(part) * ContentW(); }
        // On the picture, when it is as wide as it can be: parts of the stage.
        D2D1_POINT_2F OnStage(float x, float y) const { return { 16 + x * ContentW(), kTop + y * (TransportY() - 28 - kTop) }; }
        // In the panel: across it (0..1), and down from its first row.
        D2D1_POINT_2F InPanel(float across, float down) const
        {
            return { m_w - kPanelW + chrome::kPanelPadX + across * (kPanelW - 2 * chrome::kPanelPadX),
                     chrome::kToolBarHeight + chrome::kPanelPadY + chrome::kPanelTitleHeight + chrome::kPanelGap + down };
        }
        using EditorWindow::Click;
        using EditorWindow::Down;
        using EditorWindow::Move;
        using EditorWindow::Up;
        void Click(D2D1_POINT_2F p) { Click(p.x, p.y); }
        void Drag(D2D1_POINT_2F from, D2D1_POINT_2F to, const wchar_t* check = nullptr)
        {
            Move(from.x, from.y);
            Down(from.x, from.y);
            Move((from.x + to.x) / 2, (from.y + to.y) / 2);
            Move(to.x, to.y);
            if (check)
                Check(check);
            Up(to.x, to.y);
        }
        void Tab(int times)
        {
            for (int i = 0; i < std::abs(times); ++i)
                Key(VK_TAB, false, times < 0);
        }

    private:
        float m_w = 0, m_h = 0;
        bool m_video;
    };
}

TEST(MediaDrawing, TrimmingVideosLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    Media w(EditorTool::TrimVideo, { L"clip with sound.mp4", L"broken.mp4", L"tall.mp4" }, log);
    ASSERT_TRUE(w.Open());
    w.Size(1200, 780);
    w.Check(L"trim-opening");
    w.Ready();
    w.Check(L"trim");
    w.Check(L"trim-dark", true);
    w.Move(32, w.TransportY());   // over Play
    w.Check(L"trim-hover");
    w.Move(w.At(0.6), w.TrackY());   // a line and a time on the timeline
    w.Check(L"trim-hover-time");

    // The range, with the keys and the mouse.
    for (int i = 0; i < 3; ++i)
        w.Key(VK_RIGHT, false, true);
    w.Key('I');
    w.Click(w.At(0.7), w.RulerY());
    w.Key('O');
    w.Ready();
    w.Check(L"trim-range");
    w.Drag({ w.At(0.7) + 1, w.TrackY() }, { w.At(0.5), w.TrackY() }, L"trim-edge");
    w.Drag({ w.At(0.4), w.TrackY() }, { w.At(0.45), w.TrackY() });
    w.Ready();
    w.Check(L"trim-moved");
    w.Wheel(w.At(0.5), w.TrackY(), 5);
    w.Ready();
    w.Check(L"trim-zoomed");
    w.Drag({ w.At(0.5), w.ScrollY() }, { w.At(0.6), w.ScrollY() });
    w.Key(VK_OEM_MINUS);
    w.Ready();
    w.Check(L"trim-scrolled");
    w.Key('0');

    // The panel: removing the part instead, and a time that is typed.
    w.Click(w.InPanel(0.75f, 16));
    w.Check(L"trim-remove");
    w.Check(L"trim-remove-dark", true);
    w.Click(w.InPanel(0.6f, 42 + 30 + 16));
    w.Type(L"1:");
    w.Check(L"trim-typing");
    w.Type(L"99");
    w.Key(VK_RETURN);
    w.Check(L"trim-refused");
    w.Key(VK_ESCAPE);
    w.Click(w.InPanel(0.6f, 42 + 30 + 16));
    w.Type(L"0:02.5");
    w.Key(VK_RETURN);
    w.Tab(-1);
    w.Check(L"trim-focus");   // Skip this file
    w.Tab(1);

    w.Size(1200, 780, 144);
    w.Ready();
    w.Check(L"trim-150");
    w.Size(820, 540);
    w.Ready();
    w.Check(L"trim-smallest");
    w.Size(1200, 780);

    w.Key(VK_RETURN);   // the next one can't be read
    w.Ready();
    w.Check(L"trim-broken");
    w.Tab(-1);
    w.Key(VK_SPACE);    // skipped
    w.Ready();
    w.Check(L"trim-tall");
    w.Key(VK_RIGHT, false, true);
    w.Key('I');
    w.Key(VK_RETURN);
    w.Until([&] { return !w.Open(); });
    CheckLog(L"media", L"trim", log);
}

TEST(MediaDrawing, CroppingAndRedactingLookAndDoAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    {
        Media w(EditorTool::CropVideo, { L"clip.mp4" }, log);
        ASSERT_TRUE(w.Open());
        w.Size(1200, 780);
        w.Ready();
        w.Check(L"crop");
        w.Drag(w.OnStage(0.3f, 0.3f), w.OnStage(0.7f, 0.8f), L"crop-drawing");
        w.Check(L"crop-drawn");
        w.Drag(w.OnStage(0.5f, 0.5f), w.OnStage(0.45f, 0.45f));   // all of it
        w.Click(w.InPanel(0.15f, 30 + 38 + 16));   // 9:16
        w.Check(L"crop-shape");
        w.Check(L"crop-shape-dark", true);
        w.Key(VK_RETURN);
        w.Until([&] { return !w.Open(); });
    }
    {
        Media w(EditorTool::RedactVideo, { L"clip.mp4" }, log);
        ASSERT_TRUE(w.Open());
        w.Size(1200, 780);
        w.Ready();
        w.Check(L"redact");
        w.Drag(w.OnStage(0.3f, 0.3f), w.OnStage(0.5f, 0.5f), L"redact-drawing");
        w.Check(L"redact-one");
        w.Key(VK_RIGHT, false, true);
        w.Key('I');
        w.Key('M');   // another, in the middle
        w.Check(L"redact-two");
        w.Key(VK_UP);
        w.Key(VK_HOME);   // before the first one shows
        w.Ready();
        w.Check(L"redact-away");
        w.Key(VK_DOWN);
        w.Key(VK_DELETE);
        w.Check(L"redact-deleted", true);
        w.Key(VK_RETURN);
        w.Until([&] { return !w.Open(); });
    }
    CheckLog(L"media", L"crop-redact", log);
}

TEST(MediaDrawing, SpeedFramesAndSplitLookAndDoAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    Media w(EditorTool::SpeedVideo, { L"clip.mp4" }, log, { { "factor", 1.5 } });
    ASSERT_TRUE(w.Open());
    w.Size(1200, 780);
    w.Ready();
    w.Check(L"speed");
    w.Key('5', true);   // Frames
    w.Ready();
    w.Check(L"frames");
    for (const double at : { 0.2, 0.45, 0.8 })
    {
        w.Click(w.At(at), w.RulerY());
        w.Key('M');
    }
    w.Ready();
    w.Check(L"frames-marked");
    w.Drag({ w.At(0.45), w.TrackY() }, { w.At(0.55), w.TrackY() });
    w.Key(VK_DELETE);
    w.Click(w.InPanel(0.5f, 30 + 16));   // Every N
    w.Check(L"frames-every");
    w.Click(w.InPanel(0.85f, 30 + 16));   // Per second
    w.Check(L"frames-rate", true);

    w.Key('6', true);   // Split
    w.Ready();
    w.Check(L"split");
    w.DoubleClick(w.At(0.3), w.TrackY());
    w.DoubleClick(w.At(0.65), w.TrackY());
    w.Ready();
    w.Check(L"split-marked");
    w.Click(w.InPanel(0.5f, 30 + 16));   // Equal parts
    w.Check(L"split-equal");
    w.Click(w.InPanel(0.85f, 30 + 16));   // Every
    w.Check(L"split-every", true);
    w.Size(1200, 780, 144);
    w.Ready();
    w.Check(L"split-150");
    w.Size(1200, 780);
    w.Click(w.InPanel(0.15f, 30 + 16));   // At marks again: one part is nothing to split
    w.Key(VK_RETURN);
    w.Until([&] { return !w.Open(); });
    CheckLog(L"media", L"split", log);
}

TEST(MediaDrawing, JoiningLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    Media w(EditorTool::JoinVideos, { L"clip one with a name that is much too long to fit beside its picture in this list of clips to be joined.mp4", L"tall.mp4", L"clip two.mp4", L"broken.mp4" }, log);
    ASSERT_TRUE(w.Open());
    w.Size(960, 640);
    w.Check(L"join-opening");
    w.Ready();
    w.Check(L"join");
    const auto row = [](int i) { return D2D1_POINT_2F{ 300, kTop + static_cast<float>(i) * 76 + 34 }; };
    w.Click(row(0));
    w.AltKey(VK_DOWN);
    w.Check(L"join-moved");
    w.Drag(row(0), { 300, row(2).y + 30 }, L"join-dragging");
    w.Click(row(3));
    w.Key(VK_DELETE);
    w.Check(L"join-left-out", true);
    w.Key(VK_RETURN);
    w.Until([&] { return !w.Open(); });
    CheckLog(L"media", L"join", log);
}

TEST(MediaDrawing, TheAudioToolsLookAndDoAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    Media w(EditorTool::TrimAudio, { L"song.mp3" }, log);
    ASSERT_TRUE(w.Open());
    w.Size(1080, 660);
    w.Check(L"audio-opening");
    w.Ready();
    w.Check(L"audio-trim");
    w.Drag({ w.At(0) + 1, w.TrackY() }, { w.At(0.3), w.TrackY() }, L"audio-trim-edge");
    w.Wheel(w.At(0.3), w.TrackY(), 8);
    w.Check(L"audio-trim-zoomed", true);
    w.Key('0');

    w.Key('2', true);   // Channels
    w.Check(L"audio-channels");
    w.Click(w.InPanel(0.75f, 30 + 16));   // Mono
    w.Drag(w.InPanel(0.5f, 30 + 42 + 44 + 30 + 32), w.InPanel(0.3f, 30 + 42 + 44 + 30 + 32), L"audio-channels-slider");
    w.Check(L"audio-channels-mono");

    w.Key('3', true);   // Bleep
    w.Drag({ w.At(0.2), w.TrackY() }, { w.At(0.35), w.TrackY() }, L"audio-bleep-drawing");
    w.Click(w.At(0.6), w.RulerY());
    w.Key('M');
    w.Check(L"audio-bleep");
    w.Click(w.InPanel(0.85f, 30 + 16));   // Duck
    w.Key(VK_UP);
    w.Check(L"audio-bleep-duck", true);
    w.Size(1080, 660, 144);
    w.Check(L"audio-150");
    w.Size(820, 540);
    w.Check(L"audio-smallest");
    w.Key(VK_RETURN);
    w.Until([&] { return !w.Open(); });
    CheckLog(L"media", L"audio", log);
}

TEST(MediaDrawing, TheVisualizerLooksAndDoesAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    TestMedia media;
    Log log;
    Media w(EditorTool::AudioVisualizer, { L"song.mp3", L"song two.mp3" }, log);
    ASSERT_TRUE(w.Open());
    w.Size(1040, 660);
    w.Ready();
    // CI runs four tests at once, and Windows may give this window the focus at any time while it waits: it is
    // taken away right before each picture, as when they were recorded, so nothing is ringed. The keys are sent
    // to the window all the same.
    const auto check = [&](const wchar_t* name, bool dark = false) {
        SetFocus(nullptr);
        w.Check(name, dark);
    };
    const wchar_t* const names[] = { L"visual-bars", L"visual-wave", L"visual-circle", L"visual-square", L"visual-vertical", L"visual-picture" };
    for (int i = 0; i < 6; ++i)
    {
        w.Tab(i == 0 ? 5 : 1);   // past the four tools
        w.Key(VK_SPACE);
        check(names[i]);
    }
    w.Tab(-1);
    w.Key(VK_SPACE);   // Vertical again
    w.Tab(4);          // past the last style and the picture, to the shapes
    w.Key(VK_SPACE);
    check(L"visual-portrait", true);
    w.Key(VK_ESCAPE);   // back to the timeline's keys
    w.Key(VK_RETURN);
    w.Until([&] { return !w.Open(); });
    CheckLog(L"media", L"visualizer", log);

    // Esc leaves, and nothing is handed on.
    log.clear();
    Media again(EditorTool::TrimAudio, { L"song.mp3" }, log);
    ASSERT_TRUE(again.Open());
    again.Key(VK_ESCAPE);
    again.Until([&] { return !again.Open(); });
    EXPECT_TRUE(log.empty());
}
