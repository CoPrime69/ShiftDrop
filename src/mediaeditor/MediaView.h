#pragma once
#include "audiotools/AudioTools.h"
#include "canvas/EditorView.h"
#include "mediaeditor/EditorApi.h"
#include "mediaeditor/EditorLayout.h"
#include "mediaeditor/EditorUi.h"
#include "mediaeditor/MediaLoader.h"
#include "mediaeditor/MediaProbe.h"
#include "mediaeditor/MediaTools.h"
#include "mediaeditor/Playback.h"
#include "mediaeditor/Timeline.h"
#include "videotools/VideoTools.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

// The timeline editor, on every platform, for every video and audio tool that needs a choice first.
// A preview (the frame at the playhead, with crop and redaction boxes drawn on it) or a waveform, a
// zoomable timeline with a filmstrip, range handles and markers, and the tool's options on the right.
// Everything slow (probing, frames, the waveform, decoding sound) happens on MediaLoader / Playback
// threads; the view only draws what has arrived. Its window is the platform's (MediaWindow.cpp on Windows).
namespace sd::mediatools
{
    // What a window does for the editor in it, besides what every window does.
    class MediaHost : public canvas::ViewHost
    {
    public:
        // MediaView::Tick(timer) every `ms` until it is stopped; started again, it starts over.
        virtual void StartTimer(int timer, unsigned ms) = 0;
        virtual void StopTimer(int timer) = 0;
        virtual void ShowCursor(canvas::CursorShape shape) = 0;   // now, while the mouse is held down
        virtual bool HasFocus() const = 0;
        virtual bool PasteText(std::wstring& text) = 0;
        // `patterns`: "*.png;*.jpg"
        virtual bool PickFiles(const std::wstring& title, const std::wstring& kind, const std::wstring& patterns, std::vector<std::wstring>& files) = 0;
        virtual void Tell(const std::wstring& title, const std::wstring& text) = 0;   // and waits until it is read
        virtual void Beep() = 0;                                  // what was asked for can't be done
        virtual void Hide() = 0;
    };

    // The window's size for a tool, and the smallest it can be (DIPs).
    D2D1_SIZE_F MediaViewSize(EditorTool tool);
    inline constexpr int kMediaMinWidth = 820, kMediaMinHeight = 540;

    class MediaView final : public canvas::HostedView
    {
    public:
        MediaView(EditorRequest request, EditorDone done, MediaHost& host);
        ~MediaView() override;

        std::wstring Title() const override;   // "demo-cut.mov · Video editor"
        void Start() override;
        void Closing() override;
        void Layout(D2D1_SIZE_F size) override;
        void Paint(D2D1_SIZE_F size) override;
        void Down(D2D1_POINT_2F at, Press button, int clicks, canvas::Modifiers held) override;
        void Move(D2D1_POINT_2F at, canvas::Modifiers held) override;
        void Up(D2D1_POINT_2F at, Press button, canvas::Modifiers held) override;
        void Leave() override;
        void CaptureLost(bool toUs) override;
        void Wheel(D2D1_POINT_2F at, int delta, canvas::Modifiers held) override;
        void WheelAcross(D2D1_POINT_2F at, int delta, canvas::Modifiers held) override;
        canvas::CursorShape CursorAt(D2D1_POINT_2F at, canvas::Modifiers) override { return CursorAt(at.x, at.y); }
        void Key(unsigned vk, canvas::Modifiers held) override;
        bool SysKey(unsigned vk, canvas::Modifiers held) override;
        void Char(wchar_t ch, canvas::Modifiers) override { OnChar(ch); }
        void Deactivated() override;
        void ScaleChanged() override;
        void Tick(int timer);

    private:
        sd::Painter& P() const { return m_host.ViewPainter(); }
        const theme::EditorPalette& Theme() const { return m_host.Colours(); }
        int Pixels(float dip) const;   // on the screen

        struct Picture   // the frame, and the painter's form of it
        {
            std::shared_ptr<const Frame> frame;
            std::shared_ptr<sd::Painter::Picture> drawn;
            int64_t us = 0;

            Picture() = default;
            Picture(Frame f, int64_t at) : frame(std::make_shared<const Frame>(std::move(f))), us(at) {}
            int W() const { return frame ? frame->w : 0; }
            int H() const { return frame ? frame->h : 0; }
        };
        struct Area      // one redaction box
        {
            PixelRect box;
            TimeRange range;
            bool blur = true;
        };
        enum class Status { Open, Done, Skipped };
        struct FileState
        {
            std::wstring path, name;
            bool probed = false;
            std::wstring error;            // why this file cannot be edited (no video stream...)
            ProbeInfo info;
            bool ready = false;            // probed, usable, defaults set
            Status status = Status::Open;
            // The user's choices for this file.
            TimeRange keep;                // trim
            PixelRect crop;
            int outW = 0, outH = 0;        // crop output size (0 = the box's own)
            std::vector<int64_t> marks;    // frames to save, cut points
            std::vector<Area> areas;       // redaction
            std::vector<TimeRange> ranges; // bleeps
            // Loaded media.
            std::shared_ptr<const PeakPyramid> peaks;
            double waveProgress = 0;
            bool waveRequested = false, waveFailed = false;
            Picture joinThumb;
            bool joinThumbRequested = false;
            int64_t playhead = 0;
        };

        enum class Drag
        {
            None, Scrub, Edge, Body, NewRange, Marker, Scroll, Slider, CropHandle, CropNew, AreaHandle, AreaNew, JoinRow, Pressed
        };

        struct TextItem
        {
            RectF rect;
            std::wstring text;
            ui::Font font = ui::Font::Body;
            int tone = 0;      // 0 text, 1 dim, 2 faint, 3 danger
            int align = 0;
            bool wrap = false;
        };

        // The filmstrip at the current zoom: thumbnail slots of `slotUs` on a grid from 0, a finer grid
        // (level) each time the zoom doubles, so thumbnails are reused while zooming.
        struct Strip
        {
            bool valid = false;
            int level = 0;
            double slotUs = 0;
            int64_t first = 0, last = 0;
        };

        void RequestClose();   // posted, so no handler of this editor is still running when it goes

        // ---- Tool traits ----
        bool Video() const { return IsVideoTool(m_req.tool); }
        bool PerFile() const { return IsPerFileTool(m_req.tool); }
        bool HasTimeline() const;
        bool HasStage() const;              // the big picture area (video preview, visualizer)
        bool UsesWaveform() const;
        bool CanPlay() const;
        FileState& Cur() { return m_files[static_cast<size_t>(m_current)]; }
        const FileState& Cur() const { return m_files[static_cast<size_t>(m_current)]; }
        int64_t Duration() const { return Cur().ready ? Cur().info.DurationUs() : 0; }
        double Fps() const { return Video() && Cur().ready ? Cur().info.media.fps : 0; }

        // ---- Files and loading (MediaView.cpp) ----
        void OnLoaded();
        void InitChoices(FileState& file);  // defaults once a file is probed (EditorTools.cpp)
        void ShowFile(int index);
        void FileReady();
        void RequestPreview();
        void RequestThumbs();
        Strip StripNow() const;
        int64_t SlotTime(const Strip& s, int64_t slot) const;
        static Frame Downscale(const Frame& frame, int target);
        void RequestWaveform(int index);
        void Advance(bool skip);
        void Finish();

        // ---- Layout, controls and painting ----
        void Layout();
        void Rebuild();                     // controls and texts from the current state
        void BuildToolBar();                // the header's tabs: every tool of this kind
        void SwitchTool(EditorTool tool);
        void BuildTransport();
        void BuildFooter();
        void BuildPanel();                  // the tool's options (EditorTools.cpp)
        std::wstring PrimaryLabel() const;  // EditorTools.cpp
        bool PrimaryEnabled() const;        // EditorTools.cpp
        std::wstring Hint() const;          // keyboard help for the footer (EditorTools.cpp)

        void PaintHeader(ui::Painter& p);
        void PaintStage(ui::Painter& p);
        void PaintCropOverlay(ui::Painter& p, const PreviewMap& map);
        void PaintAreas(ui::Painter& p, const PreviewMap& map);
        void PaintVisualizer(ui::Painter& p);
        void PaintJoinList(ui::Painter& p);
        void PaintTimeline(ui::Painter& p);
        void PaintFilmstrip(ui::Painter& p);
        void PaintWaveform(ui::Painter& p);
        void PaintTrackOverlay(ui::Painter& p);
        void PaintFooter(ui::Painter& p);
        void DrawControl(ui::Painter& p, const ui::Control& c, const ui::DrawState& s);
        const sd::Painter::Picture* PictureOf(Picture& picture);   // null when there is none to draw
        void DrawCover(const sd::Painter::Picture* picture, const RectF& slot);
        void Handles(ui::Painter& p, const RectF& r, bool edges);

        // ---- Input (MediaView.cpp; tool-specific parts in EditorTools.cpp) ----
        void OnMouseDown(float x, float y, bool doubleClick);
        void OnMouseMove(float x, float y);
        void OnMouseUp(float x, float y);
        void OnWheel(float x, float y, int delta, bool horizontal);
        bool OnKey(unsigned vk);
        void OnChar(wchar_t ch);
        canvas::CursorShape CursorAt(float x, float y) const;
        int ControlAt(float x, float y) const;
        const ui::Control* ControlById(int id) const;
        void Focus(int id);
        void MoveFocus(bool back);
        void StartEdit(const ui::Control& c);
        bool CommitEdit(bool keepOnError);
        void CancelEdit();
        bool TrackMouseDown(float x, float y, bool doubleClick);   // EditorTools.cpp
        bool StageMouseDown(float x, float y);                     // EditorTools.cpp
        void DragTo(float x, float y);                             // EditorTools.cpp
        void EndDrag();
        void ToolDragEnd(Drag was);                                // EditorTools.cpp
        bool ToolKey(unsigned vk, bool shift, bool ctrl);              // EditorTools.cpp
        PreviewMap StageMap() const;

        // ---- Timeline helpers ----
        float TX(int64_t us) const { return m_rcTrack.x + static_cast<float>(m_view.XOf(us)); }
        int64_t TT(float x) const { return m_view.TimeAt(x - m_rcTrack.x); }
        void SetPlayhead(int64_t us, bool follow = true);
        void ZoomBy(double factor, double x);
        void ViewChanged();
        RectF TimelineRect() const;   // ruler + track
        // Ranges shown with handles on the track for this tool (trim: the kept part).
        std::vector<TimeRange> EditableRanges() const;            // EditorTools.cpp
        void SetEditableRange(size_t index, TimeRange r);         // EditorTools.cpp
        int SelectedRange() const;                                // EditorTools.cpp

        // ---- Playback ----
        void TogglePlay(bool selectionOnly);
        void StartPlay(int64_t from, int64_t to);
        void StopPlay();
        Playback::FilterFn PlayFilter() const;                    // EditorTools.cpp
        double PlayRate() const;                                  // EditorTools.cpp
        void OnPlayTick();

        // ---- Results ----
        nlohmann::json SharedParams() const;                      // EditorTools.cpp
        nlohmann::json FileParams(const FileState& file) const;   // EditorTools.cpp
        void ChoosePicture();                                     // EditorTools.cpp
        void AddClips();                                          // Join: more videos, from a file dialog (EditorTools.cpp)
        std::vector<int64_t> SplitPoints(const FileState& file) const;   // where Split cuts this file (EditorTools.cpp)
        int64_t FrameCount(const FileState& file) const;                 // how many pictures Frames saves (EditorTools.cpp)
        bool MarksOnTrack() const;   // Frames or Split with marks the user places on the timeline (EditorTools.cpp)

        MediaHost& m_host;
        canvas::Modifiers m_held;           // with the mouse or the key that is being handled
        EditorRequest m_req;                // m_req.tool and title follow the tool bar
        EditorTool m_startTool{};          // the one the recipe asked for: its params apply to it only
        float m_toolBarRight = 0;           // where the header's file details start (DIPs)
        EditorDone m_done;
        std::vector<FileState> m_files;
        int m_current = 0;

        float m_w = 0, m_h = 0;   // client size in DIPs

        TempFolder m_temp;
        std::unique_ptr<MediaLoader> m_loader;
        std::unique_ptr<Playback> m_playback;

        // Layout (DIPs).
        RectF m_rcHeader, m_rcFooter, m_rcPanel, m_rcStage, m_rcTransport, m_rcRuler, m_rcTrack, m_rcScroll, m_rcList;
        std::vector<ui::Control> m_controls;
        std::vector<TextItem> m_texts;

        // Timeline.
        TimelineView m_view;
        int64_t m_playhead = 0;
        float m_hoverX = -1;   // over the timeline, for the hover line

        // Preview frame and thumbnails of the current file.
        Picture m_preview;
        Picture m_blur;              // a tiny copy of the preview for blur boxes
        uint64_t m_previewSerial = 0, m_previewShown = 0;
        bool m_previewWanted = false, m_previewInFlight = false;
        std::map<uint64_t, Picture> m_thumbs;   // key: level << 32 | slot
        int m_thumbW = 0, m_thumbH = 0;         // pixels

        // Selection and dragging.
        int m_selected = -1;     // range, marker, area or join row
        Drag m_drag = Drag::None;
        int m_dragIndex = -1;
        int m_dragHandle = -1;
        bool m_dragStartEdge = false;
        float m_downX = 0, m_downY = 0;
        int64_t m_downTime = 0;
        TimeRange m_dragRange;
        PixelRect m_dragBox;
        bool m_dragMoved = false;
        int m_joinDropAt = -1;

        // Controls.
        int m_hover = 0, m_pressed = 0, m_focus = 0;   // control ids; 0 = none / the timeline
        int m_editId = 0;
        std::wstring m_editText;
        size_t m_editCaret = 0;
        bool m_editAll = false;
        int m_invalidId = 0;
        float m_listScroll = 0;      // join list / side list, DIPs

        // Shared choices (all files).
        enum class SplitKind { Marks, Equal, Every };
        bool m_fast = false;         // trim / split by stream copy
        bool m_remove = false;       // video trim: cut the selection out (else keep it)
        bool m_fade = false;         // video trim: fade in and out at the cuts
        std::string m_aspect = "free";
        double m_factor = 2.0;       // speed
        bool m_keepPitch = true;     // speed: the sound keeps its pitch (else it follows, like a tape)
        videotools::FrameSequence m_frames{ videotools::FramePick::Marks };   // frames: which ones
        std::string m_frameFormat = "png";
        SplitKind m_split = SplitKind::Marks;
        int64_t m_splitEvery = 30'000'000;
        bool m_joinFill = false;     // join: crop other shapes to fill the frame (else black bars)
        int m_parts = 2;
        bool m_blurStyle = true;     // redact default
        audiotools::BleepSound m_bleep = audiotools::BleepSound::Tone;
        double m_duckDb = audiotools::kDuckDb;
        bool m_silence = false;      // audio trim: also cut silence at the ends
        bool m_mono = false, m_swap = false;
        double m_left = 1.0, m_right = 1.0;
        audiotools::VisualStyle m_style = audiotools::VisualStyle::Wave;
        std::string m_shape = "landscape";
        std::wstring m_image;
        Picture m_imagePicture;
        bool m_listenProcessed = true;   // A/B: hear the result (else the original)
        std::vector<int> m_order;        // join: clip order (indices into m_files)

        // Playback.
        bool m_playing = false;
        int64_t m_playEnd = 0;
    };
}
