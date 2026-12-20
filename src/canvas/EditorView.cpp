#include "canvas/EditorView.h"
#include "EditorChrome.h"
#include "FormatText.h"
#include "KitButtons.h"
#include "KitDrawing.h"
#include "Log.h"
#include "PathUtil.h"
#include "Strings.h"
#include "Utf.h"
#include "canvas/Covers.h"
#include "platform/Clock.h"
#include "platform/Threads.h"
#include "platform/WinTypes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <thread>
#include <utility>

// The view only previews. The output is rendered by the tool's engine on a worker, from the params the
// tool hands back on Apply.
namespace sd::canvas
{
    namespace
    {
        using kit::ControlState;
        using kit::kControlRadius;
        using kit::kControlText;
        using kit::kDisabledAlpha;
        using kit::Part;

        constexpr float kPad = 16.f;         // DIPs
        constexpr float kGap = chrome::kPanelGap;   // between the panel's rows
        constexpr float kRow = chrome::kControlHeight;
        constexpr double kFitMargin = 24.0;  // around the picture when it is fit to the window
        constexpr UINT kPreviewEdge = 4096;  // the on-screen copy of the picture (D2D's safe bitmap size)
        constexpr UINT kLayerEdge = 1600;    // blur and pixelation previews
        // The panel's notes.
        constexpr sd::Painter::Font kNoteFont{ .dip = 12.f, .wraps = true, .fromTop = true, .left = true, .inUnits = true, .family = L"Segoe UI" };

        D2D1_COLOR_F D2(Color c) { return { c.r, c.g, c.b, c.a }; }
        Color FromD2(const D2D1_COLOR_F& c) { return { c.r, c.g, c.b, c.a }; }
        D2D1_RECT_F Rect(const RectD& r) { return { float(r.x), float(r.y), float(r.Right()), float(r.Bottom()) }; }
        bool In(const D2D1_RECT_F& r, D2D1_POINT_2F p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }

        // A copy at most `maxEdge` on its longer side, shrunk by averaging, premultiplied.
        theme::Pixels Shrink(const Raster& src, UINT maxEdge)
        {
            theme::Pixels out;
            if (src.Empty())
                return out;
            const double s = std::min(1.0, static_cast<double>(maxEdge) / std::max(src.width, src.height));
            out.w = std::max(1u, static_cast<UINT>(std::lround(src.width * s)));
            out.h = std::max(1u, static_cast<UINT>(std::lround(src.height * s)));
            out.px.resize(static_cast<size_t>(out.w) * out.h);
            const double fx = static_cast<double>(src.width) / out.w, fy = static_cast<double>(src.height) / out.h;
            for (UINT y = 0; y < out.h; ++y)
            {
                const UINT y0 = static_cast<UINT>(y * fy), y1 = std::max(y0 + 1, std::min(src.height, static_cast<UINT>(std::ceil((y + 1) * fy))));
                for (UINT x = 0; x < out.w; ++x)
                {
                    const UINT x0 = static_cast<UINT>(x * fx), x1 = std::max(x0 + 1, std::min(src.width, static_cast<UINT>(std::ceil((x + 1) * fx))));
                    uint64_t sum[4]{};
                    for (UINT sy = y0; sy < y1; ++sy)
                        for (UINT sx = x0; sx < x1; ++sx)
                        {
                            const uint8_t* p = src.At(sx, sy);
                            for (int c = 0; c < 3; ++c)
                                sum[c] += uint64_t{ p[c] } * p[3];
                            sum[3] += p[3];
                        }
                    const uint64_t n = uint64_t{ x1 - x0 } * (y1 - y0);
                    const auto mean = [&](int c) { return static_cast<uint32_t>(static_cast<uint8_t>(sum[c] / (c < 3 ? 255 * n : n))); };
                    out.px[static_cast<size_t>(y) * out.w + x] = mean(3) << 24 | mean(2) << 16 | mean(1) << 8 | mean(0);
                }
            }
            return out;
        }

        Raster ShrinkStraight(const Raster& src, UINT maxEdge)
        {
            const theme::Pixels p = Shrink(src, maxEdge);
            Raster r;
            if (!r.Allocate(p.w, p.h))
                return r;
            for (size_t i = 0; i < p.px.size(); ++i)
            {
                const unsigned a = p.px[i] >> 24;
                for (int c = 0; c < 3; ++c)
                    r.px[i * 4 + c] = static_cast<uint8_t>(a ? std::min(255u, ((p.px[i] >> (8 * c) & 255u) * 255u + a / 2) / a) : 0);
                r.px[i * 4 + 3] = static_cast<uint8_t>(a);
            }
            return r;
        }

        struct Loaded
        {
            uint64_t generation = 0;
            size_t index = 0;
            std::shared_ptr<const Raster> full;
            theme::Pixels preview;
            bool alpha = false;
            uint64_t bytes = 0;   // the file's size, for the footer
            std::wstring error;
        };

        constexpr float kDropRow = 28.f;     // a row of a dropdown's list
        constexpr int kDropRows = 12;        // rows the list shows at once
        constexpr float kTileH = 64.f;       // a picture tile

        std::wstring Number(double value, int decimals)
        {
            return std::format(L"{:.{}f}", value, std::max(0, decimals));
        }

        class View final : public EditorView, public ICanvasHost
        {
        public:
            View(EditorRequest request, EditorHost& host)
                : m_host(host), m_files(std::move(request.files)), m_tool(std::move(request.tool)), m_apply(std::move(request.apply)),
                  m_closed(std::move(request.closed)), m_alive(std::make_shared<std::atomic<bool>>(true))
            {
                m_tool->Attach(this);
                m_prepass = m_tool->MakePrepass();
                if (!m_prepass)
                    return;
                m_mode = Mode::Prepass;
                m_prepassMessage = m_prepass->message;
                m_buttons.push_back(kit::Button{ L"Cancel", 0, false, true, {}, [this] { m_host.Close(); } });
            }

            ~View() override
            {
                if (auto closed = std::move(m_closed))
                    closed();   // closed without applying
            }

            std::wstring Title() const override { return m_tool->Title(); }
            bool ChecksFirst() const override { return m_prepass != nullptr; }
            void Start() override
            {
                if (m_prepass)
                    RunPrepass(std::move(m_prepass));
                else
                    StartEditor();
            }

            // ---- ICanvasHost ------------------------------------------------------------------------
            void Redraw() override { m_host.Redraw(); }
            void Changed() override { RecordUndo(); }
            void SetStatus(const std::wstring& text) override
            {
                m_status = text;
                Redraw();
            }
            void RunAsync(std::function<std::function<void()>(std::stop_token)> work) override
            {
                ++m_jobs;
                // The worker keeps the tool alive (it may touch it) even if the window closes first.
                std::thread([this, work = std::move(work), keep = m_tool, post = m_host.Post(), token = m_stop.get_token()] {
                    std::function<void()> then;
                    {
                        const platform::ComApartmentForThread com(false);
                        try
                        {
                            then = work(token);
                        }
                        catch (const std::exception& e)
                        {
                            log::Error(L"editor: background work failed: {}", Widen(e.what()));
                        }
                    }
                    if (token.stop_requested())
                        return;
                    post([this, then = std::move(then)] {
                        m_jobs = std::max(0, m_jobs - 1);
                        if (then)
                            then();
                        Redraw();
                    });
                }).detach();
                Redraw();
            }
            bool Busy() const override { return m_jobs > 0; }
            std::shared_ptr<const Raster> Picture() const override { return m_full; }
            size_t FileIndex() const override { return m_index; }
            void ShowFile(size_t index) override
            {
                if (index < m_files.size() && index != m_index && m_tool->PerFile())
                    Load(index);
            }
            bool PickImage(std::wstring& path) override { return m_host.PickImage(path); }
            bool CopyText(const std::wstring& text) override { return m_host.CopyText(text); }
            bool PasteText(std::wstring& text) override { return m_host.PasteText(text); }
            bool NewSignature(bool fromPicture, std::function<void(std::shared_ptr<const Raster>, bool)> done) override
            {
                return m_host.NewSignature(fromPicture, std::move(done));
            }

        private:
            enum class Mode { Prepass, Editor };

            // ---- Drawing ----------------------------------------------------------------------------
            sd::Painter& P() const { return m_host.ViewPainter(); }
            const theme::EditorPalette& Theme() const { return m_host.Colours(); }
            float TextWidth(const std::wstring& text, float dip, bool semibold = false) const { return P().TextWidth(text, kit::LineFont(dip, semibold)); }
            void DrawText(const std::wstring& text, const sd::Painter::Font& font, const D2D1_RECT_F& r, const D2D1_COLOR_F& colour) { P().Text(text, font, r, colour); }
            void FillRound(const D2D1_RECT_F& r, const D2D1_COLOR_F& colour, float radius) { kit::FillRound(P(), r, colour, radius); }
            void StrokeRound(const D2D1_RECT_F& r, const D2D1_COLOR_F& colour, float width, float radius) { kit::StrokeRound(P(), r, colour, width, radius); }
            // A caret shows in a number being typed and in the search line of an open list.
            void Blink() { m_host.Blink(!m_editId.empty() || (!m_drop.id.empty() && m_drop.search)); }

            // ---- Prepass ----------------------------------------------------------------------------
            void RunPrepass(std::unique_ptr<Prepass> prepass)
            {
                std::thread([this, run = std::move(prepass->run), keep = m_tool, post = m_host.Post(), token = m_stop.get_token()] {
                    bool open = false;
                    {
                        const platform::ComApartmentForThread com(false);
                        try
                        {
                            open = run(token, [this, post](double p) {
                                post([this, at = static_cast<int>(std::clamp(p, 0.0, 1.0) * 1000)] {
                                    m_prepassProgress = at / 1000.0;
                                    Redraw();
                                });
                            });
                        }
                        catch (const std::exception& e)
                        {
                            log::Error(L"editor: the check failed: {}", Widen(e.what()));
                        }
                    }
                    if (token.stop_requested())
                        return;
                    post([this, open] {
                        if (open)
                        {
                            StartEditor();
                            m_host.Grow();
                        }
                        else
                            Finish();   // nothing to review: apply straight away (the scrub still runs)
                    });
                }).detach();
            }

            void StartEditor()
            {
                m_mode = Mode::Editor;
                m_buttons.clear();
                m_buttons.push_back(kit::Button{ L"", 0xE7A7, false, true, {}, [this] { Undo(); }, true, true });   // Undo
                m_buttons.push_back(kit::Button{ L"", 0xE7A6, false, true, {}, [this] { Redo(); }, true, true });   // Redo
                m_buttons.push_back(kit::Button{ L"", 0xE76B, false, true, {}, [this] { ShowFile(m_index ? m_index - 1 : m_files.size() - 1); }, true, true });
                m_buttons.push_back(kit::Button{ L"", 0xE76C, false, true, {}, [this] { ShowFile((m_index + 1) % m_files.size()); }, true, true });
                m_buttons.push_back(kit::Button{ L"Cancel", 0, false, true, {}, [this] { m_host.Close(); } });
                m_buttons.push_back(kit::Button{ m_tool->ApplyLabel(), 0, true, true, {}, [this] { Apply(); } });
                Layout(m_size);
                UpdateTitle();
                Load(0);
            }

            // ---- Files ------------------------------------------------------------------------------
            void Load(size_t index)
            {
                m_index = index;
                m_full.reset();
                m_picture.reset();
                m_layers[0].reset();
                m_layers[1].reset();
                m_layerPending[0] = m_layerPending[1] = false;
                m_loadError.clear();
                m_fileBytes = 0;
                ++m_generation;
                UpdateTitle();
                std::thread([this, post = m_host.Post(), path = m_files[index], generation = m_generation, index, alive = m_alive] {
                    const platform::ComApartmentForThread com(false);
                    auto out = std::make_shared<Loaded>();
                    out->generation = generation;
                    out->index = index;
                    std::error_code ec;
                    if (const auto bytes = std::filesystem::file_size(path, ec); !ec)
                        out->bytes = bytes;
                    auto full = std::make_shared<Raster>();
                    if (SUCCEEDED(LoadRaster(path, *full, out->error)))
                    {
                        out->preview = Shrink(*full, kPreviewEdge);
                        for (size_t i = 3; i < full->px.size() && !out->alpha; i += 4)
                            out->alpha = full->px[i] != 255;
                        out->full = std::move(full);
                    }
                    else if (out->error.empty())
                        out->error = L"this picture could not be opened";
                    if (alive->load())
                        post([this, out] { OnLoaded(*out); });
                }).detach();
                Redraw();
            }

            void OnLoaded(Loaded& loaded)
            {
                if (loaded.generation != m_generation)
                    return;
                if (!loaded.full)
                {
                    m_loadError = loaded.error;
                    log::Warn(L"editor: cannot open {}: {}", m_files[m_index], m_loadError);
                    Redraw();
                    return;
                }
                m_full = loaded.full;
                m_fileBytes = loaded.bytes;
                m_picture = P().MakePicture(std::move(loaded.preview));
                m_alpha = loaded.alpha;
                m_tool->ImageReady(loaded.index, static_cast<int>(m_full->width), static_cast<int>(m_full->height));
                if (m_undo.empty())
                    RecordUndo();
                m_viewImage = {};
                Redraw();
            }

            void UpdateTitle()
            {
                if (!m_files.empty())
                    m_host.SetTitle(FileName(m_files[m_index]) + L" · Picture editor");   // the tool is on its tab
            }

            // The picture's size in tool coordinates (after the tool's quarter turns).
            SizeD ToolImageSize() const
            {
                if (!m_full)
                    return {};
                if (const auto* preview = m_tool->Preview())
                    return preview->Size();
                const auto rot = m_tool->Rotation();
                return (rot.quarterTurns & 1) ? SizeD{ double(m_full->height), double(m_full->width) } : SizeD{ double(m_full->width), double(m_full->height) };
            }

            // Pixels of the full picture -> DIPs on screen, through the tool's rotation and the view.
            sd::Painter::Matrix PictureTransform(double sourcePerBitmapPixel) const
            {
                using Matrix = sd::Painter::Matrix;
                const auto rot = m_tool->Rotation();
                const float W = float(m_full->width), H = float(m_full->height);
                auto m = Matrix::Scaled(float(sourcePerBitmapPixel));
                switch (rot.quarterTurns & 3)
                {
                case 1: m = m.Then(Matrix::Turned(90.f)).Then(Matrix::Moved(H, 0)); break;
                case 2: m = m.Then(Matrix::Turned(180.f)).Then(Matrix::Moved(W, H)); break;
                case 3: m = m.Then(Matrix::Turned(270.f)).Then(Matrix::Moved(0, W)); break;
                default: break;
                }
                const SizeD r = ToolImageSize();
                if (rot.degrees != 0)
                    m = m.Then(Matrix::Turned(float(rot.degrees), { float(r.w / 2), float(r.h / 2) }));
                const PointD o = m_view.Offset();
                return m.Then(Matrix::Scaled(float(m_view.Zoom()))).Then(Matrix::Moved(float(o.x), float(o.y)));
            }
            // For a drawing of the picture with one pixel for `perPixel` of the picture's: sharp pixels once
            // each is bigger than two screen pixels; smooth below that.
            EditorHost::Placed Placed(double perPixel) const
            {
                return { PictureTransform(perPixel), m_view.Zoom() * perPixel * m_host.Scale() > 2 };
            }

            // ---- Layout -----------------------------------------------------------------------------
            // The tool bar, the picture, the options panel and the footer (EditorChrome.h).
            static chrome::FrameRects Frame(D2D1_SIZE_F size) { return chrome::LayoutFrame(size.width, size.height); }
            D2D1_RECT_F CanvasRect(D2D1_SIZE_F size) const { return Frame(size).stage; }
            D2D1_RECT_F PanelRect(D2D1_SIZE_F size) const { return Frame(size).panel; }
            bool Switcher() const { return m_tool->PerFile() && m_files.size() > 1; }

            void Layout(D2D1_SIZE_F size) override
            {
                m_size = size;
                if (m_mode == Mode::Prepass)
                {
                    if (!m_buttons.empty())
                        m_buttons[0].rect = D2D1_RECT_F{ size.width - kPad - 96, size.height - kPad - kRow, size.width - kPad, size.height - kPad };
                    return;
                }
                const auto frame = Frame(size);
                const auto& canvas = frame.stage;
                m_view.SetViewport({ canvas.left, canvas.top, canvas.right - canvas.left, canvas.bottom - canvas.top });
                // The tool bar: the tool's tab, the file switcher; undo, redo and the zoom on the right.
                const auto& bar = frame.toolBar;
                const auto right = chrome::LayoutToolBarRight(bar, true, true);
                const float cy = (bar.top + bar.bottom) / 2;
                const float tabW = chrome::TabWidth(TextWidth(m_tool->ToolName(), 12.f, true));
                m_tab = D2D1_RECT_F{ bar.left + chrome::kBarPadX, cy - chrome::kTabHeight / 2, bar.left + chrome::kBarPadX + tabW, cy + chrome::kTabHeight / 2 };
                m_zoomField = right.zoom;
                m_barDivider = right.divider;
                m_barText = D2D1_RECT_F{ m_tab.right + 16, bar.top, std::max(m_tab.right + 16, right.left - 12), bar.bottom };
                if (m_buttons.size() >= 6)
                {
                    m_buttons[0].rect = right.undo;
                    m_buttons[1].rect = right.redo;
                    const float sx = m_tab.right + 16;
                    m_buttons[2].rect = Switcher() ? D2D1_RECT_F{ sx, cy - 16, sx + 32, cy + 16 } : D2D1_RECT_F{};
                    m_buttons[3].rect = Switcher() ? D2D1_RECT_F{ sx + 36, cy - 16, sx + 68, cy + 16 } : D2D1_RECT_F{};
                    if (Switcher())
                        m_barText.left = sx + 80;
                    LayoutFooter(frame.footer);
                }
            }

            // Cancel and Apply on the footer's right; Apply's label can change (Redact, Redact all).
            void LayoutFooter(const D2D1_RECT_F& footer)
            {
                if (m_buttons.size() < 6)
                    return;
                const float by = (footer.top + footer.bottom - kRow) / 2;
                const float applyW = std::max(80.f, TextWidth(m_buttons[5].text, kControlText, true) + 28);
                const float cancelW = std::max(72.f, TextWidth(m_buttons[4].text, kControlText) + 28);
                const float ax = footer.right - chrome::kFooterPadX;
                m_buttons[5].rect = D2D1_RECT_F{ ax - applyW, by, ax, by + kRow };
                m_buttons[4].rect = D2D1_RECT_F{ ax - applyW - 8 - cancelW, by, ax - applyW - 8, by + kRow };
            }

            // Where the panel's controls start: under the tool's name.
            float ContentTop() const
            {
                return PanelRect(m_size).top + chrome::kPanelPadY + chrome::kPanelTitleHeight + chrome::kPanelGap;
            }

            // ---- Painting ---------------------------------------------------------------------------
            void Paint(D2D1_SIZE_F size) override
            {
                if (m_mode == Mode::Prepass)
                {
                    PaintPrepass(size);
                    return;
                }
                // The rotation (Crop) decides the picture's shape; refit when it changes.
                const SizeD image = ToolImageSize();
                if (m_full && (image.w != m_viewImage.w || image.h != m_viewImage.h))
                {
                    m_view.SetImage(image);
                    m_view.Fit(kFitMargin);
                    m_viewImage = image;
                }
                const auto canvas = CanvasRect(size);
                P().FillBox(canvas, Theme().stage);
                P().Clip(canvas);
                if (m_full)
                {
                    PaintPicture();
                    Overlay overlay(*this, canvas);
                    m_tool->Draw(overlay);
                }
                else
                {
                    const std::wstring text = m_loadError.empty() ? std::wstring(L"Opening…") : L"Can't open this picture: " + m_loadError;
                    DrawText(text, kit::LineFont(14.f, false, kit::Side::Middle), canvas, Theme().textDim);
                }
                P().Unclip();
                PaintToolBar(size);
                PaintPanel(size);
                PaintDrop(size);
            }

            // The tool's tab, the file switcher or the number of pictures, and the zoom.
            void PaintToolBar(D2D1_SIZE_F size)
            {
                const auto& c = Theme();
                kit::DrawToolBar(P(), Theme(), Frame(size).toolBar);
                kit::DrawToolTab(P(), Theme(), m_tab, m_tool->Icon(), m_tool->ToolName(), true, {});
                std::wstring text;
                if (Switcher())
                    text = std::format(L"{} of {} · {}", m_index + 1, m_files.size(), FileName(m_files[m_index]));
                else if (m_files.size() > 1)
                    text = std::format(L"{} pictures", m_files.size());
                else if (!m_files.empty())
                    text = FileName(m_files[0]);
                DrawText(text, kit::LineFont(12.5f), m_barText, c.textDim);
                kit::DrawToolBarDivider(P(), Theme(), m_barDivider);
                kit::DrawDropDown(P(), Theme(), m_zoomField, chrome::ZoomLabel(m_view.Zoom(), m_view.IsFit()), m_drop.id == kZoomDrop,
                              { m_full != nullptr, In(m_zoomField, m_mouse), false, false });
            }

            void PaintPrepass(D2D1_SIZE_F size)
            {
                const auto& c = Theme();
                DrawText(m_prepassMessage + L"…", kit::LineFont(14.f, true), D2D1_RECT_F{ kPad, kPad, size.width - kPad, kPad + 24 },
                         c.text);
                DrawText(L"Nothing leaves this PC. Windows reads the text.", kit::LineFont(12.f), D2D1_RECT_F{ kPad, kPad + 26, size.width - kPad, kPad + 44 },
                         c.textDim);
                const auto track = D2D1_RECT_F{ kPad, kPad + 58, size.width - kPad, kPad + 62 };
                P().FillRounded(track, 2.f, c.line, 1.f);
                auto done = track;
                done.right = track.left + (track.right - track.left) * float(m_prepassProgress);
                P().FillRounded(done, 2.f, c.accent, 1.f);
                m_row.Draw(P(), Theme(), m_buttons);
            }

            void PaintPicture()
            {
                if (auto* preview = m_tool->Preview(); preview && preview->Size().w >= 1 && preview->Size().h >= 1)
                    if (m_host.DrawPreview(*preview, m_view.Zoom() * m_host.Scale(), [this](double perPixel) { return Placed(perPixel); }))
                        return;
                if (!m_picture)
                    return;
                if (m_alpha)
                    PaintChecker();
                const auto placed = Placed(double(m_full->width) / m_picture->Pixels().w);
                P().DrawPicture(*m_picture, placed.lies, placed.sharp);
            }

            // A checkerboard of fixed screen size behind a transparent picture.
            void PaintChecker()
            {
                const bool dark = Theme().dark;
                if (!m_checker || m_checkerDark != dark)
                {
                    const uint32_t a = dark ? 0xFF3A3A3A : 0xFFFFFFFF, b = dark ? 0xFF2C2C2C : 0xFFE0E0E0;
                    theme::Pixels tile{ {}, 16, 16 };
                    for (int y = 0; y < 16; ++y)
                        for (int x = 0; x < 16; ++x)
                            tile.px.push_back(((x < 8) == (y < 8)) ? a : b);
                    m_checker = P().MakePicture(std::move(tile));
                    m_checkerDark = dark;
                }
                const auto lies = PictureTransform(1.0);
                const float w = float(m_full->width), h = float(m_full->height);
                const sd::Painter::Figure outline{ lies.At(0, 0), { { .to = lies.At(w, 0) }, { .to = lies.At(w, h) }, { .to = lies.At(0, h) } } };
                if (const auto shape = P().MakeShape({ &outline, 1 }); shape && m_checker)
                    P().FillShape(*shape, *m_checker);
            }

            // The blur or pixelation of the whole picture, at preview size, for DrawEffect.
            const sd::Painter::Picture* EffectLayer(Effect effect)
            {
                const int i = effect == Effect::Blur ? 0 : 1;
                if (m_layers[i])
                    return m_layers[i].get();
                if (!m_layerPending[i] && m_full)
                {
                    m_layerPending[i] = true;
                    std::thread([this, post = m_host.Post(), full = m_full, effect, i, generation = m_generation, alive = m_alive] {
                        Raster reduced = ShrinkStraight(*full, kLayerEdge);
                        const double s = static_cast<double>(reduced.width) / full->width;
                        if (effect == Effect::Blur)
                            BlurAll(reduced, BlurSigma(full->width, full->height) * s);
                        else
                            PixelateAll(reduced, std::max(1, static_cast<int>(std::lround(PixelBlock(full->width, full->height) * s))));
                        auto layer = std::make_shared<theme::Pixels>(Shrink(reduced, kLayerEdge));   // premultiplied, same size
                        if (alive->load())
                            post([this, layer, i, generation] {
                                if (generation != m_generation || layer->w == 0)
                                    return;
                                m_layers[i] = P().MakePicture(std::move(*layer));
                                Redraw();
                            });
                    }).detach();
                }
                return nullptr;
            }

            // ---- The side panel ---------------------------------------------------------------------
            struct Item
            {
                size_t control = 0;
                D2D1_RECT_F rect{};
                std::vector<D2D1_RECT_F> parts;   // chips, swatches, a slider's track
                bool segmented = false;           // a choice's options are segments (their track around them), not chips
            };

            float TextHeight(const std::wstring& text, float width)
            {
                const auto size = P().TextSize(text.empty() ? L" " : text, kNoteFont, width);
                return size.height > 0.f ? size.height : kNoteFont.dip * 1.4f;
            }

            void LayoutPanel(const D2D1_RECT_F& panel)
            {
                m_controls.clear();
                m_tool->BuildPanel(m_controls);
                m_items.clear();
                const float left = panel.left + chrome::kPanelPadX, right = panel.right - chrome::kPanelPadX, width = right - left;
                float y = ContentTop() - m_scroll;
                for (size_t i = 0; i < m_controls.size(); ++i)
                {
                    const auto& c = m_controls[i];
                    Item item;
                    item.control = i;
                    // Two half-width controls in a row.
                    const bool pairWithPrevious = c.half && i > 0 && m_controls[i - 1].half && !m_items.empty() &&
                                                  m_items.back().rect.left == left && m_items.back().rect.right < right - 1 &&
                                                  m_controls[i - 1].kind == c.kind;
                    if (pairWithPrevious)
                    {
                        const auto& prev = m_items.back().rect;
                        item.rect = D2D1_RECT_F{ prev.right + kGap, prev.top, right, prev.bottom };
                        m_items.push_back(item);
                        continue;
                    }
                    const float halfRight = c.half ? left + (width - kGap) / 2 : right;
                    switch (c.kind)
                    {
                    case ControlKind::Section:
                        y += 6;
                        item.rect = D2D1_RECT_F{ left, y, right, y + 16 };
                        y += 16 + kGap;
                        break;
                    case ControlKind::Note:
                    {
                        const float h = TextHeight(c.text, width);
                        item.rect = D2D1_RECT_F{ left, y, right, y + h };
                        y += h + kGap;
                        break;
                    }
                    case ControlKind::Button:
                    case ControlKind::Toggle:
                    case ControlKind::Number:
                    case ControlKind::Dropdown:
                        item.rect = D2D1_RECT_F{ left, y, halfRight, y + kRow };
                        y += kRow + kGap;
                        break;
                    case ControlKind::Choice:
                    {
                        std::vector<float> widths;
                        if (c.icons.size() == c.options.size() && !c.icons.empty())
                        {
                            // Tiles of an icon over a name, five to a row.
                            const float w = (width - 4 * 4) / 5;
                            widths.assign(c.options.size(), w);
                            item.parts = chrome::Flow(widths, left, right, y, 50, 4, 4);
                        }
                        else
                        {
                            for (const auto& option : c.options)
                                widths.push_back(TextWidth(option, kControlText, true));
                            // One segmented control when it fits, else chips.
                            if (!c.chips)
                                item.parts = chrome::Segments(widths, left, y, width);
                            item.segmented = !item.parts.empty();
                            if (!item.segmented)
                            {
                                for (size_t k = 0; k < widths.size(); ++k)
                                    widths[k] = std::min(width, kit::ChipWidth(P(), c.options[k]));
                                item.parts = chrome::Flow(widths, left, right, y, kRow, 6, 6);
                            }
                        }
                        float bottom = y;
                        for (const auto& part : item.parts)
                            bottom = std::max(bottom, part.bottom);
                        item.rect = D2D1_RECT_F{ left, y, right, bottom };
                        y = bottom + kGap;
                        break;
                    }
                    case ControlKind::Slider:
                        // The label and value over the bar; the knob is 16 DIPs.
                        item.rect = D2D1_RECT_F{ left, y, right, y + 32 };
                        item.parts.push_back(D2D1_RECT_F{ left + 8, y + 24, right - 8, y + 28 });
                        y += 32 + kGap;
                        break;
                    case ControlKind::Swatches:
                    {
                        // 26 DIP colours 8 apart; the kit's swatch keeps room for its ring around them.
                        float x = left - 4;
                        if (!c.label.empty())
                            x += 60;
                        for (size_t s = 0; s < c.swatches.size(); ++s)
                        {
                            item.parts.push_back(D2D1_RECT_F{ x, y, x + 34, y + 34 });
                            x += 34;
                        }
                        item.rect = D2D1_RECT_F{ left, y, right, y + 34 };
                        y += 34 + kGap;
                        break;
                    }
                    case ControlKind::Icons:
                    {
                        // One row of square buttons, as many as fit.
                        const float n = float(std::max<size_t>(1, c.icons.size()));
                        const float side = std::min(kRow, (width - (n - 1) * 3) / n);
                        for (size_t k = 0; k < c.icons.size(); ++k)
                        {
                            const float x = left + k * (side + 3);
                            item.parts.push_back(D2D1_RECT_F{ x, y, x + side, y + side });
                        }
                        item.rect = D2D1_RECT_F{ left, y, right, y + side };
                        y += side + kGap;
                        break;
                    }
                    case ControlKind::Pictures:
                    {
                        // Two tiles a row.
                        const float w = (width - kGap) / 2;
                        for (size_t k = 0; k < c.pictures.size(); ++k)
                        {
                            const float x = left + (k % 2) * (w + kGap), top = y + (k / 2) * (kTileH + kGap);
                            item.parts.push_back(D2D1_RECT_F{ x, top, x + w, top + kTileH });
                        }
                        const float rows = float((c.pictures.size() + 1) / 2);
                        item.rect = D2D1_RECT_F{ left, y, right, y + std::max(0.f, rows * (kTileH + kGap) - kGap) };
                        y += rows * (kTileH + kGap);
                        break;
                    }
                    }
                    m_items.push_back(std::move(item));
                }
                m_contentHeight = y + m_scroll - ContentTop();
            }

            void PaintPanel(D2D1_SIZE_F size)
            {
                const auto frame = Frame(size);
                const auto& panel = frame.panel;
                kit::DrawSidePanel(P(), Theme(), panel, m_tool->ToolName());

                // The tool's controls, scrollable under its name.
                LayoutPanel(panel);
                const float top = ContentTop() - 4, bottom = panel.bottom;
                const float overflow = std::max(0.f, m_contentHeight - (bottom - top) + chrome::kPanelPadY);
                if (m_scroll > overflow)
                {
                    m_scroll = overflow;
                    LayoutPanel(panel);
                }
                P().Clip(D2D1_RECT_F{ panel.left + 1, top, panel.right, bottom });
                for (const auto& item : m_items)
                    PaintControl(m_controls[item.control], item);
                P().Unclip();
                if (m_drop.id.empty())
                    PaintTip();

                // The footer: what the window is doing or will do, Cancel and Apply.
                std::wstring why;
                const bool canApply = m_full && m_tool->CanApply(&why);
                std::wstring status = m_status;
                if (status.empty())
                    status = !canApply && !why.empty() ? why : PictureSummary() + L"Enter applies · Esc cancels · Ctrl+Z undoes";
                if (Busy())
                    status = (m_status.empty() ? std::wstring(L"Working") : m_status);
                if (m_buttons.size() >= 6)
                {
                    m_buttons[0].enabled = m_undoAt > 0 || m_tool->TextInput();
                    m_buttons[1].enabled = m_undoAt + 1 < m_undo.size();
                    m_buttons[2].enabled = m_buttons[3].enabled = Switcher() && !Busy();
                    m_buttons[5].enabled = canApply && !Busy();
                    m_buttons[5].text = m_tool->ApplyLabel();
                    LayoutFooter(frame.footer);
                }
                kit::DrawFooterBar(P(), Theme(), frame.footer, status, m_buttons.size() >= 6 ? m_buttons[4].rect.left : frame.footer.right, -1.f);
                m_row.Draw(P(), Theme(), m_buttons);
            }

            // "4032 × 3024 · 3.4 MB · " for the picture on show, or nothing while it loads.
            std::wstring PictureSummary() const
            {
                if (!m_full)
                    return {};
                std::wstring text = std::format(L"{} × {} · ", m_full->width, m_full->height);
                if (m_fileBytes > 0)
                    text += SizeText(m_fileBytes) + L" · ";
                return text;
            }

            void PaintControl(const Control& c, const Item& item)
            {
                const auto& t = Theme();
                const float alpha = c.enabled ? 1.f : kDisabledAlpha;
                const auto ink = theme::WithAlpha(t.text, alpha);
                const auto dim = theme::WithAlpha(t.textDim, alpha);
                const bool hot = m_hotControl == c.id && !c.id.empty();
                const ControlState state{ c.enabled, hot, false, false };
                switch (c.kind)
                {
                case ControlKind::Section:
                    kit::DrawSectionLabel(P(), Theme(), item.rect, c.label);
                    break;
                case ControlKind::Note:
                    DrawText(c.text, kNoteFont, item.rect, dim);
                    break;
                case ControlKind::Button:
                    kit::DrawButton(P(), Theme(), item.rect, c.label, c.icon, c.primary, state);
                    break;
                case ControlKind::Toggle:
                {
                    DrawText(c.label, kit::LineFont(kControlText), D2D1_RECT_F{ item.rect.left, item.rect.top, item.rect.right - 84, item.rect.bottom }, ink);
                    kit::DrawToggle(P(), Theme(), D2D1_RECT_F{ item.rect.right - 84, item.rect.top, item.rect.right, item.rect.bottom }, c.on, state);
                    break;
                }
                case ControlKind::Choice:
                {
                    const bool tiles = c.icons.size() == c.options.size() && !c.icons.empty();
                    const bool segmented = item.segmented;
                    const size_t n = std::min(item.parts.size(), c.options.size());
                    for (size_t i = 0; i < n; ++i)
                    {
                        const bool chosen = static_cast<int>(i) == c.selected;
                        const ControlState part{ c.enabled, hot && m_hotPart == static_cast<int>(i), false, false };
                        if (tiles)
                            kit::DrawToolTile(P(), Theme(), item.parts[i], c.icons[i], c.options[i], chosen, part);
                        else if (segmented)
                            kit::DrawSegment(P(), Theme(), item.parts[i], c.options[i], chosen,
                                        n == 1 ? Part::Only : i == 0 ? Part::First : i + 1 == n ? Part::Last : Part::Middle, part);
                        else
                            kit::DrawChip(P(), Theme(), item.parts[i], c.options[i], chosen, part);
                    }
                    break;
                }
                case ControlKind::Number:
                {
                    const bool editing = m_editId == c.id;
                    kit::DrawField(P(), Theme(), item.rect, editing, false, state);
                    const auto inner = D2D1_RECT_F{ item.rect.left + 10, item.rect.top, item.rect.right - 10, item.rect.bottom };
                    DrawText(c.label, kit::LineFont(12.f), inner, dim);
                    std::wstring value = editing ? m_editText : Number(c.value, c.decimals);
                    if (!c.text.empty())
                        value += L" " + c.text;
                    if (editing && (platform::MonotonicMilliseconds() / 530) % 2 == 0)
                        value.insert(m_editText.size(), L"|");
                    DrawText(value, kit::LineFont(kControlText, false, kit::Side::Right), inner, ink);
                    break;
                }
                case ControlKind::Slider:
                {
                    DrawText(c.label, kit::LineFont(kControlText), D2D1_RECT_F{ item.rect.left, item.rect.top, item.rect.right - 70, item.rect.top + 18 }, ink);
                    DrawText(Number(c.value, c.decimals) + c.text, kit::LineFont(kControlText, false, kit::Side::Right),
                             D2D1_RECT_F{ item.rect.right - 70, item.rect.top, item.rect.right, item.rect.top + 18 }, dim);
                    const auto fraction = [&](double v) { return c.max > c.min ? float((v - c.min) / (c.max - c.min)) : 0.f; };
                    // Filled from the middle when the range is centred on zero (straighten), else from the left.
                    kit::DrawSlider(P(), Theme(), item.parts[0], fraction(c.value), c.min < 0 && c.max > 0 ? fraction(0) : 0.f, { c.enabled, hot, m_sliderId == c.id, false });
                    break;
                }
                case ControlKind::Swatches:
                {
                    if (!c.label.empty())
                        DrawText(c.label, kit::LineFont(13.f), D2D1_RECT_F{ item.rect.left, item.rect.top, item.rect.left + 58, item.rect.bottom }, ink);
                    for (size_t i = 0; i < item.parts.size(); ++i)
                    {
                        const auto& r = item.parts[i];
                        const bool selected = static_cast<int>(i) == c.selected;
                        kit::DrawSwatch(P(), Theme(), r, D2(c.swatches[i]), 0, t.text, selected, { c.enabled, hot && m_hotPart == static_cast<int>(i), false, false });
                        if (c.custom && i + 1 == item.parts.size())
                        {
                            // The colour picker chip: a small "+" badge.
                            const auto badge = D2D1_POINT_2F{ r.right - 7, r.bottom - 7 };
                            P().FillCircle(badge, 6.f, t.panel);
                            P().OutlineCircle(badge, 5.5f, t.chipLine, 1.f);
                            kit::DrawGlyph(P(), 0xE710, 7.f, D2D1_RECT_F{ badge.x - 6, badge.y - 6, badge.x + 6, badge.y + 6 }, t.text);   // Add
                        }
                    }
                    break;
                }
                case ControlKind::Dropdown:
                {
                    const bool open = m_drop.id == c.id;
                    kit::DrawDropDown(P(), Theme(), item.rect, L"", open, state);   // the box and its chevron; the text is drawn here
                    float x = item.rect.left + 12;
                    if (!c.label.empty())
                    {
                        const float w = TextWidth(c.label, 12.f) + 10;
                        DrawText(c.label, kit::LineFont(12.f), D2D1_RECT_F{ x, item.rect.top, x + w, item.rect.bottom }, dim);
                        x += w;
                    }
                    const std::wstring value = c.selected >= 0 && c.selected < static_cast<int>(c.options.size()) ? c.options[c.selected] : c.text;
                    DrawText(value, c.fonts ? FontFormat(value) : kit::LineFont(kControlText), D2D1_RECT_F{ x, item.rect.top, item.rect.right - 28, item.rect.bottom },
                             ink);
                    break;
                }
                case ControlKind::Icons:
                    for (size_t i = 0; i < item.parts.size() && i < c.icons.size(); ++i)
                        kit::DrawIconButton(P(), Theme(), item.parts[i], c.icons[i], i < c.flags.size() && c.flags[i],
                                       { c.enabled, hot && m_hotPart == static_cast<int>(i), false, false });
                    break;
                case ControlKind::Pictures:
                    for (size_t i = 0; i < item.parts.size() && i < c.pictures.size(); ++i)
                    {
                        // On a light card whatever the theme: signatures are dark ink.
                        const auto& r = item.parts[i];
                        const bool tileHot = hot && m_hotPart == static_cast<int>(i);
                        FillRound(r, t.paper, 6.f);
                        StrokeRound(r, tileHot ? t.accent : t.controlLine, tileHot ? 1.5f : 1.f, 6.f);
                        if (const auto* thumb = ThumbFor(c.pictures[i]))
                        {
                            const float s = std::min((r.right - r.left - 16) / thumb->Pixels().w, (r.bottom - r.top - 12) / thumb->Pixels().h);
                            const float w = thumb->Pixels().w * s, h = thumb->Pixels().h * s;
                            const float x = (r.left + r.right - w) / 2, y = (r.top + r.bottom - h) / 2;
                            P().DrawPicture(*thumb, D2D1_RECT_F{ x, y, x + w, y + h }, alpha);
                        }
                        if (tileHot)
                        {
                            // The remove mark.
                            const auto x = RemoveRect(r);
                            const bool on = In(x, m_mouse);
                            if (on)
                                FillRound(x, t.danger, 9.f);
                            kit::DrawGlyph(P(), 0xE711, 10.f, x, on ? t.onDanger : t.paperText);   // Cancel
                        }
                    }
                    break;
                }
            }

            // A Pictures tile's remove mark, in its top-right corner.
            static D2D1_RECT_F RemoveRect(const D2D1_RECT_F& tile) { return D2D1_RECT_F{ tile.right - 22, tile.top + 4, tile.right - 4, tile.top + 22 }; }

            // How a font family's name is shown: in the family itself, at the controls' size (the
            // interface font for a symbol font, whose name would be unreadable).
            sd::Painter::Font FontFormat(const std::wstring& family) const
            {
                if (!P().HasFont(family))
                    return kit::LineFont(kControlText);
                auto font = kit::LineFont(14.f);
                font.family = family.c_str();
                return font;
            }

            // A Pictures tile's picture, loaded on a worker the first time it is asked for.
            const sd::Painter::Picture* ThumbFor(const std::wstring& path)
            {
                const auto it = m_thumbs.find(path);
                if (it != m_thumbs.end())
                    return it->second.get();
                m_thumbs[path];   // pending
                std::thread([this, post = m_host.Post(), path, alive = m_alive] {
                    const platform::ComApartmentForThread com(false);
                    Raster r;
                    std::wstring error;
                    auto thumb = std::make_shared<theme::Pixels>();
                    if (SUCCEEDED(LoadRaster(path, r, error, 512)))
                        *thumb = Shrink(r, 256);
                    if (alive->load())
                        post([this, path, thumb] {
                            if (thumb->w && thumb->h)
                                m_thumbs[path] = P().MakePicture(std::move(*thumb));
                            Redraw();
                        });
                }).detach();
                return nullptr;
            }

            // The name of the icon button under the mouse, below it.
            void PaintTip()
            {
                for (const auto& item : m_items)
                {
                    const auto& c = m_controls[item.control];
                    if (c.kind != ControlKind::Icons || c.id != m_hotControl || m_hotPart < 0 || m_hotPart >= static_cast<int>(c.options.size()) ||
                        m_hotPart >= static_cast<int>(item.parts.size()))
                        continue;
                    const auto& text = c.options[m_hotPart];
                    const auto& r = item.parts[m_hotPart];
                    const auto size = m_size;
                    const float w = TextWidth(text, 12.f) + 16, h = 24;
                    const float x = std::clamp((r.left + r.right - w) / 2, PanelRect(size).left + 4, size.width - w - 4);
                    const auto tip = D2D1_RECT_F{ x, r.bottom + 4, x + w, r.bottom + 4 + h };
                    FillRound(D2D1_RECT_F{ tip.left, tip.top + 1, tip.right, tip.bottom + 2 }, Theme().shadow, 5.f);
                    FillRound(tip, Theme().window, 5.f);
                    StrokeRound(tip, Theme().controlLine, 1.f, 5.f);
                    DrawText(text, kit::LineFont(12.f, false, kit::Side::Middle), tip, Theme().text);
                }
            }

            // ---- A dropdown's list -------------------------------------------------------------------
            // Drawn over the window below (or above) its field; typing filters it, the arrows, Page
            // Up/Down, Home and End move through it, Enter picks and Esc closes.
            struct DropList
            {
                std::string id;
                std::vector<std::wstring> options;
                bool fonts = false;
                bool search = true;       // a search line on top (not for the zoom's short list)
                int selected = -1;
                std::wstring filter;
                std::vector<int> shown;   // indexes into options
                int hot = 0;              // into shown
                int first = 0;            // the first row shown
                D2D1_RECT_F field{}, rect{};
            };

            void OpenDrop(const Control& c, const D2D1_RECT_F& field)
            {
                m_drop = {};
                m_drop.id = c.id;
                m_drop.options = c.options;
                m_drop.fonts = c.fonts;
                m_drop.selected = c.selected;
                m_drop.field = field;
                FilterDrop();
                for (size_t i = 0; i < m_drop.shown.size(); ++i)
                    if (m_drop.shown[i] == c.selected)
                        m_drop.hot = static_cast<int>(i);
                m_drop.first = std::max(0, m_drop.hot - kDropRows / 2);
                ShowDropHot();
                Blink();   // the search line's caret
                Redraw();
            }

            void CloseDrop()
            {
                if (m_drop.id.empty())
                    return;
                m_drop = {};
                Blink();
                Redraw();
            }

            void FilterDrop()
            {
                m_drop.shown.clear();
                const std::wstring needle = LowerAnyLetter(m_drop.filter);
                // Names that start with the typed text first, then names that hold it.
                std::vector<int> later;
                for (size_t i = 0; i < m_drop.options.size(); ++i)
                {
                    const std::wstring name = LowerAnyLetter(m_drop.options[i]);
                    const size_t at = needle.empty() ? 0 : name.find(needle);
                    if (at == 0)
                        m_drop.shown.push_back(static_cast<int>(i));
                    else if (at != std::wstring::npos)
                        later.push_back(static_cast<int>(i));
                }
                m_drop.shown.insert(m_drop.shown.end(), later.begin(), later.end());
                m_drop.hot = 0;
                m_drop.first = 0;
            }

            void ShowDropHot()
            {
                const int n = static_cast<int>(m_drop.shown.size());
                m_drop.hot = std::clamp(m_drop.hot, 0, std::max(0, n - 1));
                if (m_drop.hot < m_drop.first)
                    m_drop.first = m_drop.hot;
                if (m_drop.hot >= m_drop.first + kDropRows)
                    m_drop.first = m_drop.hot - kDropRows + 1;
                m_drop.first = std::clamp(m_drop.first, 0, std::max(0, n - kDropRows));
            }

            void PickDrop(int row)
            {
                if (row < 0 || row >= static_cast<int>(m_drop.shown.size()))
                    return;
                ControlEvent e;
                e.id = m_drop.id;
                e.index = m_drop.shown[row];
                CloseDrop();
                if (e.id == kZoomDrop)
                    PickZoom(e.index);
                else
                    Handle(m_tool->OnControl(e));
            }

            float DropRowsTop() const { return m_drop.rect.top + (m_drop.search ? 36.f : 6.f); }

            // The zoom field's list: Fit and a few sizes.
            static constexpr char kZoomDrop[] = "\x01zoom";   // not a tool control's id

            void OpenZoomDrop()
            {
                if (m_drop.id == kZoomDrop)
                {
                    CloseDrop();
                    return;
                }
                Control zoom;
                zoom.id = kZoomDrop;
                const auto choices = chrome::ZoomChoices();
                for (size_t i = 0; i < choices.size(); ++i)
                {
                    zoom.options.push_back(choices[i].label);
                    if ((choices[i].zoom == 0 && m_view.IsFit()) || (!m_view.IsFit() && std::abs(choices[i].zoom - m_view.Zoom()) < 1e-3))
                        zoom.selected = static_cast<int>(i);
                }
                OpenDrop(zoom, m_zoomField);
                m_drop.search = false;
                Blink();
            }

            void PickZoom(int option)
            {
                const auto choices = chrome::ZoomChoices();
                if (option < 0 || option >= static_cast<int>(choices.size()))
                    return;
                const auto canvas = CanvasRect(m_size);
                const PointD centre{ (canvas.left + canvas.right) / 2, (canvas.top + canvas.bottom) / 2 };
                if (choices[option].zoom == 0)
                    m_view.Fit(kFitMargin);
                else
                    m_view.ZoomAt(choices[option].zoom, centre);
                Redraw();
            }

            int DropRowAt(D2D1_POINT_2F p) const
            {
                if (!In(m_drop.rect, p) || p.y < DropRowsTop())
                    return -1;
                const int row = m_drop.first + static_cast<int>((p.y - DropRowsTop()) / kDropRow);
                return row < static_cast<int>(m_drop.shown.size()) && row < m_drop.first + kDropRows ? row : -1;
            }

            void PaintDrop(D2D1_SIZE_F size)
            {
                if (m_drop.id.empty())
                    return;
                const auto& t = Theme();
                const int rows = std::max(1, std::min(kDropRows, static_cast<int>(m_drop.shown.size())));
                const float h = (m_drop.search ? 36.f : 6.f) + rows * kDropRow + 6;
                const float w = std::max(m_drop.search ? 280.f : 120.f, m_drop.field.right - m_drop.field.left);
                const float x = std::max(8.f, std::min(m_drop.field.right - w, size.width - w - 8));
                float top = m_drop.field.bottom + 4;
                if (top + h > size.height - 8)
                    top = std::max(8.f, m_drop.field.top - 4 - h);
                m_drop.rect = D2D1_RECT_F{ x, top, x + w, top + h };
                FillRound(D2D1_RECT_F{ x - 1, top + 1, x + w + 1, top + h + 4 }, t.shadow, 8.f);
                FillRound(m_drop.rect, t.window, 8.f);
                StrokeRound(m_drop.rect, t.controlLine, 1.f, 8.f);
                if (m_drop.search)
                    PaintDropSearch(x, top, w);
                if (m_drop.shown.empty())
                {
                    DrawText(L"No match", kit::LineFont(12.f), D2D1_RECT_F{ x + 14, DropRowsTop(), x + w - 14, DropRowsTop() + kDropRow }, t.textDim);
                    return;
                }
                PaintDropRows(x, w, top, h, rows);
            }

            void PaintDropSearch(float x, float top, float w)
            {
                const auto& t = Theme();
                const auto search = D2D1_RECT_F{ x + 6, top + 6, x + w - 6, top + 32 };
                FillRound(search, t.control, kControlRadius);
                kit::DrawGlyph(P(), 0xE721, 12.f, D2D1_RECT_F{ search.left + 8, search.top, search.left + 26, search.bottom }, t.textDim);
                const auto searchText = D2D1_RECT_F{ search.left + 30, search.top, search.right - 8, search.bottom };
                if (m_drop.filter.empty())
                    DrawText(m_drop.fonts ? L"Type to find a font" : L"Type to search", kit::LineFont(12.f), searchText, t.textFaint);
                else
                    DrawText(m_drop.filter + ((platform::MonotonicMilliseconds() / 530) % 2 == 0 ? L"|" : L""), kit::LineFont(kControlText), searchText, t.text);
            }

            void PaintDropRows(float x, float w, float top, float h, int rows)
            {
                const auto& t = Theme();
                P().Clip(D2D1_RECT_F{ x, DropRowsTop(), x + w, top + h - 4 });
                for (int i = 0; i < rows && m_drop.first + i < static_cast<int>(m_drop.shown.size()); ++i)
                {
                    const int row = m_drop.first + i;
                    const int option = m_drop.shown[row];
                    const auto r = D2D1_RECT_F{ x + 6, DropRowsTop() + i * kDropRow, x + w - 12, DropRowsTop() + (i + 1) * kDropRow };
                    if (row == m_drop.hot)
                        FillRound(r, t.controlHover, kControlRadius);
                    if (option == m_drop.selected)
                        FillRound(D2D1_RECT_F{ r.left, r.top + 7, r.left + 3, r.bottom - 7 }, t.accent, 1.5f);
                    const auto& name = m_drop.options[option];
                    DrawText(name, m_drop.fonts ? FontFormat(name) : kit::LineFont(kControlText), D2D1_RECT_F{ r.left + 10, r.top, r.right - 6, r.bottom }, t.text);
                }
                P().Unclip();
                const int n = static_cast<int>(m_drop.shown.size());
                if (n > kDropRows)
                {
                    // Where the rows shown are in the whole list.
                    const float track = rows * kDropRow;
                    const float thumb = std::max(20.f, track * kDropRows / n);
                    const float y = DropRowsTop() + (track - thumb) * m_drop.first / std::max(1, n - kDropRows);
                    FillRound(D2D1_RECT_F{ x + w - 8, y, x + w - 5, y + thumb }, t.textFaint, 1.5f);
                }
            }

            // Keys while a dropdown's list is open; true when used.
            bool DropKey(UINT vk)
            {
                if (m_drop.id.empty())
                    return false;
                switch (vk)
                {
                case VK_ESCAPE:
                case VK_TAB: CloseDrop(); return true;
                case VK_RETURN: PickDrop(m_drop.hot); return true;
                case VK_UP: --m_drop.hot; break;
                case VK_DOWN: ++m_drop.hot; break;
                case VK_PRIOR: m_drop.hot -= kDropRows - 1; break;
                case VK_NEXT: m_drop.hot += kDropRows - 1; break;
                case VK_HOME: m_drop.hot = 0; break;
                case VK_END: m_drop.hot = static_cast<int>(m_drop.shown.size()) - 1; break;
                case VK_BACK:
                    if (!m_drop.filter.empty())
                    {
                        m_drop.filter.pop_back();
                        FilterDrop();
                    }
                    break;
                default: return true;   // typed text arrives as WM_CHAR
                }
                ShowDropHot();
                Redraw();
                return true;
            }

            // The control (and part) under a point in the panel.
            const Item* ItemAt(D2D1_POINT_2F p, int* part) const
            {
                const auto size = m_size;
                const auto panel = PanelRect(size);
                if (p.y < ContentTop() - 4 || p.y > panel.bottom || p.x < panel.left)
                    return nullptr;
                for (const auto& item : m_items)
                {
                    for (size_t i = 0; i < item.parts.size(); ++i)
                        if (In(item.parts[i], p) || (m_controls[item.control].kind == ControlKind::Slider && In(item.rect, p)))
                        {
                            if (part)
                                *part = static_cast<int>(i);
                            return &item;
                        }
                    const auto kind = m_controls[item.control].kind;
                    if (In(item.rect, p) && kind != ControlKind::Choice && kind != ControlKind::Swatches && kind != ControlKind::Icons &&
                        kind != ControlKind::Pictures)
                    {
                        if (part)
                            *part = -1;
                        return &item;
                    }
                }
                return nullptr;
            }

            double SliderValue(const Control& c, const Item& item, float x) const
            {
                const auto& track = item.parts[0];
                const double f = std::clamp((x - track.left) / std::max(1.f, track.right - track.left), 0.f, 1.f);
                const double step = std::pow(10.0, -c.decimals);
                return std::clamp(std::round((c.min + f * (c.max - c.min)) / step) * step, c.min, c.max);
            }

            void PanelDown(D2D1_POINT_2F p)
            {
                CommitEdit();
                int part = -1;
                const Item* item = ItemAt(p, &part);
                if (!item)
                    return;
                const Control c = m_controls[item->control];
                if (!c.enabled || c.id.empty())
                    return;
                ControlEvent e;
                e.id = c.id;
                switch (c.kind)
                {
                case ControlKind::Button:
                    Handle(m_tool->OnControl(e));
                    break;
                case ControlKind::Toggle:
                    e.on = !c.on;
                    Handle(m_tool->OnControl(e));
                    break;
                case ControlKind::Choice:
                    if (part >= 0 && part != c.selected)
                    {
                        e.index = part;
                        Handle(m_tool->OnControl(e));
                    }
                    break;
                case ControlKind::Number:
                    m_editId = c.id;
                    m_editText = Number(c.value, c.decimals);
                    Blink();   // caret blink
                    Redraw();
                    break;
                case ControlKind::Slider:
                    m_sliderId = c.id;
                    m_host.Capture(true);
                    e.value = SliderValue(c, *item, p.x);
                    e.final = false;
                    Handle(m_tool->OnControl(e));
                    break;
                case ControlKind::Swatches:
                    if (part < 0)
                        break;
                    e.index = part;
                    if (c.custom && part + 1 == static_cast<int>(c.swatches.size()) && (part == c.selected || c.swatches[part].a == 0))
                    {
                        if (!PickColour(c.swatches[part], e.rgb))
                            break;
                    }
                    Handle(m_tool->OnControl(e));
                    break;
                case ControlKind::Dropdown:
                    if (m_drop.id == c.id)
                        CloseDrop();
                    else
                        OpenDrop(c, item->rect);
                    break;
                case ControlKind::Icons:
                    if (part < 0)
                        break;
                    e.index = part;
                    Handle(m_tool->OnControl(e));
                    break;
                case ControlKind::Pictures:
                    if (part < 0)
                        break;
                    e.index = part;
                    e.on = In(RemoveRect(item->parts[part]), p);
                    Handle(m_tool->OnControl(e));
                    break;
                default:
                    break;
                }
            }

            bool PickColour(const Color& current, uint32_t& rgb)
            {
                rgb = (uint32_t(uint8_t(current.r * 255)) << 16) | (uint32_t(uint8_t(current.g * 255)) << 8) | uint8_t(current.b * 255);
                if (!m_host.PickColour(rgb))
                    return false;
                if (rgb == 0)
                    rgb = 0x010101;   // 0 means "no colour picked" to tools
                return true;
            }

            void CommitEdit()
            {
                if (m_editId.empty())
                    return;
                const std::string id = std::exchange(m_editId, {});
                Blink();
                wchar_t* end = nullptr;
                const double v = std::wcstod(m_editText.c_str(), &end);
                if (end != m_editText.c_str())
                {
                    ControlEvent e;
                    e.id = id;
                    e.value = v;
                    for (const auto& c : m_controls)
                        if (c.id == id)
                            e.value = std::clamp(v, c.min, c.max > c.min ? c.max : v);
                    Handle(m_tool->OnControl(e));
                }
                Redraw();
            }

            bool EditKey(UINT vk)
            {
                if (m_editId.empty())
                    return false;
                if (vk == VK_RETURN || vk == VK_TAB)
                {
                    const std::string was = m_editId;
                    CommitEdit();
                    if (vk == VK_TAB)
                    {
                        // On to the next (or previous) number field.
                        std::vector<std::string> fields;
                        for (const auto& c : m_controls)
                            if (c.kind == ControlKind::Number && c.enabled)
                                fields.push_back(c.id);
                        const auto at = std::find(fields.begin(), fields.end(), was);
                        if (at != fields.end() && fields.size() > 1)
                        {
                            const size_t i = size_t(at - fields.begin());
                            const size_t next = Shift() ? (i + fields.size() - 1) % fields.size() : (i + 1) % fields.size();
                            for (const auto& c : m_controls)
                                if (c.id == fields[next])
                                {
                                    m_editId = c.id;
                                    m_editText = Number(c.value, c.decimals);
                                    Blink();
                                }
                        }
                    }
                    return true;
                }
                if (vk == VK_ESCAPE)
                {
                    m_editId.clear();
                    Blink();
                    Redraw();
                    return true;
                }
                if (vk == VK_BACK)
                {
                    if (!m_editText.empty())
                        m_editText.pop_back();
                    Redraw();
                    return true;
                }
                return true;   // everything else goes to WM_CHAR
            }

            // ---- Tool responses and undo --------------------------------------------------------------
            void Handle(const Response& r)
            {
                if (r.changed)
                    RecordUndo();
                if (r.redraw || r.panel || r.changed)
                    Redraw();
            }

            void RecordUndo()
            {
                auto state = m_tool->State();
                if (!m_undo.empty() && m_undo[m_undoAt] == state)
                    return;
                if (!m_undo.empty())
                    m_undo.resize(m_undoAt + 1);
                m_undo.push_back(std::move(state));
                if (m_undo.size() > 200)
                    m_undo.erase(m_undo.begin());
                m_undoAt = m_undo.size() - 1;
                Redraw();
            }

            void Undo()
            {
                if (m_dragging)
                    return;
                // Typing records a step a word at a time: what was typed since comes back first.
                if (!m_undo.empty())
                    RecordUndo();
                if (m_undoAt == 0)
                    return;
                m_tool->Restore(m_undo[--m_undoAt]);
                m_status.clear();
                Redraw();
            }

            void Redo()
            {
                if (m_undoAt + 1 >= m_undo.size() || m_dragging)
                    return;
                m_tool->Restore(m_undo[++m_undoAt]);
                m_status.clear();
                Redraw();
            }

            void Apply()
            {
                std::wstring why;
                if (!m_full || Busy())
                    return;
                if (!m_tool->CanApply(&why))
                {
                    SetStatus(why);
                    return;
                }
                Finish();
            }

            // Takes the window away and hands over what the tool made.
            void Finish()
            {
                auto apply = std::move(m_apply);
                auto closed = std::move(m_closed);
                auto params = m_tool->Params();
                m_host.Close();   // deletes this
                if (apply)
                    apply(std::move(params));
                if (closed)
                    closed();
            }

            void Closing() override
            {
                m_alive->store(false);
                m_stop.request_stop();
            }

            // ---- Input ------------------------------------------------------------------------------
            bool Shift() const { return m_modifiers.shift; }
            bool Ctrl() const { return m_modifiers.ctrl; }
            bool Alt() const { return m_modifiers.alt; }

            Pointer PointerAt(D2D1_POINT_2F p) const
            {
                Pointer ptr;
                ptr.at = m_view.ToImage(PointD{ p.x, p.y });
                ptr.tolerance = 7.0 / std::max(1e-6, m_view.Zoom());
                ptr.shift = Shift();
                ptr.ctrl = Ctrl();
                ptr.alt = Alt();
                return ptr;
            }

            bool OverCanvas(D2D1_POINT_2F p) const { return In(CanvasRect(m_size), p); }

            CursorShape CursorAt(D2D1_POINT_2F p, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (m_mode != Mode::Editor)
                    return CursorShape::Arrow;
                if (m_panning)
                    return CursorShape::Move;
                if (OverCanvas(p) && m_full)
                    return m_space ? CursorShape::Hand : Busy() ? CursorShape::Busy : m_tool->CursorAt(PointerAt(p));
                return ItemAt(p, nullptr) ? CursorShape::Hand : CursorShape::Arrow;
            }

            void Down(D2D1_POINT_2F p, Press button, int clicks, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                const bool main = button == Press::Main;
                // A second click soon after the first is none of a button's.
                if (main && clicks == 2 && m_row.At(m_buttons, p) >= 0)
                    return;
                if (main && m_row.Down(m_buttons, p))
                {
                    if (m_row.Held())
                    {
                        m_host.Capture(true);
                        Redraw();
                    }
                    return;
                }
                if (m_mode != Mode::Editor)
                    return;
                if (!m_drop.id.empty())
                {
                    // A click picks from the open list, or closes it.
                    const bool inList = In(m_drop.rect, p), onField = In(m_drop.field, p);
                    if (inList)
                        PickDrop(DropRowAt(p));   // the search line keeps it open
                    else
                        CloseDrop();
                    if (inList || onField || !main || clicks == 2 || OverCanvas(p))
                        return;
                }
                if (main && clicks != 2 && In(m_zoomField, p))
                {
                    CommitEdit();
                    if (m_full)
                        OpenZoomDrop();
                    return;
                }
                if (!OverCanvas(p))
                {
                    if (main)
                        PanelDown(p);
                    return;
                }
                CommitEdit();
                if (!m_full)
                    return;
                if (!main || m_space)
                {
                    m_panning = true;
                    m_panFrom = p;
                    m_host.Capture(true);
                    return;
                }
                if (Busy())
                    return;
                m_dragging = true;
                m_host.Capture(true);
                Pointer pointer = PointerAt(p);
                pointer.clicks = clicks;
                Handle(m_tool->PointerDown(pointer));
            }

            void Move(D2D1_POINT_2F p, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (m_row.Move(m_buttons, p))
                    Redraw();
                if (m_row.Held() || m_mode != Mode::Editor)
                    return;
                if (In(m_zoomField, p) != In(m_zoomField, m_mouse))
                    Redraw();   // the zoom field's hover
                m_mouse = p;
                if (!m_drop.id.empty())
                {
                    const int row = DropRowAt(p);
                    if (row >= 0 && row != m_drop.hot)
                    {
                        m_drop.hot = row;
                        Redraw();
                    }
                    return;
                }
                if (m_panning)
                {
                    m_view.PanBy(p.x - m_panFrom.x, p.y - m_panFrom.y);
                    m_panFrom = p;
                    Redraw();
                    return;
                }
                if (!m_sliderId.empty())
                {
                    Slide(m_sliderId, p.x, false);
                    return;
                }
                if (m_dragging)
                {
                    Handle(m_tool->PointerMove(PointerAt(p)));
                    return;
                }
                // Hover: grips light up on the canvas, controls in the panel.
                if (OverCanvas(p) && m_full)
                    Handle(m_tool->Hover(PointerAt(p)));
                int part = -1;
                const Item* item = OverCanvas(p) ? nullptr : ItemAt(p, &part);
                const std::string hot = item ? m_controls[item->control].id : std::string();
                if (hot != m_hotControl || part != m_hotPart)
                {
                    m_hotControl = hot;
                    m_hotPart = part;
                    Redraw();
                }
            }

            void Leave() override
            {
                if (m_row.Leave())
                    Redraw();
                if (m_mode == Mode::Editor && !m_hotControl.empty())
                {
                    m_hotControl.clear();
                    Redraw();
                }
            }

            void Up(D2D1_POINT_2F p, Press button, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (button == Press::Main && m_row.Held())
                {
                    const auto action = m_row.Up(m_buttons, p);
                    m_host.Capture(false);
                    Redraw();
                    if (action)
                        action();   // may close the window: nothing after this touches members
                    return;
                }
                if (m_mode != Mode::Editor)
                    return;
                if (m_panning)
                {
                    m_panning = false;
                    m_host.Capture(false);
                }
                else if (!m_sliderId.empty())
                {
                    const std::string id = std::exchange(m_sliderId, {});
                    m_host.Capture(false);
                    Slide(id, p.x, true);
                }
                else if (m_dragging)
                {
                    m_dragging = false;
                    m_host.Capture(false);
                    Handle(m_tool->PointerUp(PointerAt(p)));
                }
            }

            void Slide(const std::string& id, float x, bool final)
            {
                for (const auto& item : m_items)
                    if (m_controls[item.control].id == id)
                    {
                        ControlEvent e;
                        e.id = id;
                        e.value = SliderValue(m_controls[item.control], item, x);
                        e.final = final;
                        Handle(m_tool->OnControl(e));
                    }
            }

            void CaptureLost(bool toUs) override
            {
                if (m_row.Cancel())
                    Redraw();
                if (m_mode != Mode::Editor)
                    return;
                if (m_dragging && !toUs)
                {
                    m_dragging = false;
                    Handle(m_tool->PointerCancel());
                }
                m_panning = false;
            }

            void Wheel(D2D1_POINT_2F p, int delta, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (m_mode != Mode::Editor)
                    return;
                if (!m_drop.id.empty())
                {
                    const int n = static_cast<int>(m_drop.shown.size());
                    m_drop.first = std::clamp(m_drop.first - delta / kNotch * 3, 0, std::max(0, n - kDropRows));
                    Redraw();
                    return;
                }
                if (OverCanvas(p))
                {
                    if (m_full)
                    {
                        m_wheel += delta;
                        const int notches = m_wheel / kNotch;
                        m_wheel -= notches * kNotch;
                        if (notches)
                            m_view.Step(notches, { p.x, p.y });
                        Redraw();
                    }
                }
                else
                {
                    m_scroll = std::max(0.f, m_scroll - delta / 120.f * 48.f);
                    Redraw();
                }
            }

            void Char(wchar_t ch, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (m_mode != Mode::Editor)
                    return;
                if (!m_drop.id.empty())
                {
                    if (ch >= 0x20 && ch != 0x7F && m_drop.filter.size() < 40)
                    {
                        m_drop.filter.push_back(ch);
                        FilterDrop();
                        Redraw();
                    }
                    return;
                }
                if (!m_editId.empty())
                {
                    if ((ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L',' || (ch == L'-' && m_editText.empty()))
                    {
                        if (m_editText.size() < 12)
                            m_editText.push_back(ch == L',' ? L'.' : ch);
                        Redraw();
                    }
                    return;
                }
                // Typed text (Enter, Esc, Tab and Backspace arrive as keys instead). Ctrl with Alt is
                // AltGr, which types characters on many keyboards.
                if (m_tool->TextInput() && ch >= 0x20 && ch != 0x7F && (!Ctrl() || Alt()))
                    Handle(m_tool->Char(ch));
            }

            void Key(unsigned vk, Modifiers modifiers) override
            {
                m_modifiers = modifiers;
                if (m_mode == Mode::Editor)
                    OnKey(vk);
                else if (vk == VK_ESCAPE)
                    m_host.Close();
            }

            void KeyUp(unsigned vk) override
            {
                if (vk == VK_SPACE)
                    m_space = false;
            }

            void OnKey(UINT vk)
            {
                if (DropKey(vk) || EditKey(vk))
                    return;
                const bool ctrl = Ctrl(), shift = Shift();
                if (ctrl && shift && vk == 'F')
                {
                    // The font list, as in word processors.
                    for (const auto& item : m_items)
                        if (m_controls[item.control].kind == ControlKind::Dropdown && m_controls[item.control].fonts && m_controls[item.control].enabled)
                        {
                            OpenDrop(m_controls[item.control], item.rect);
                            return;
                        }
                }
                const auto canvas = CanvasRect(m_size);
                const PointD centre{ (canvas.left + canvas.right) / 2, (canvas.top + canvas.bottom) / 2 };
                // A tool taking typed text gets the keys first (Enter ends the text, not the editor).
                if (m_tool->TextInput() && !(ctrl && (vk == 'Z' || vk == 'Y' || vk == '0' || vk == '1' || vk == VK_OEM_PLUS || vk == VK_OEM_MINUS)))
                {
                    Handle(m_tool->Key(vk, shift, ctrl));
                    return;
                }
                switch (vk)
                {
                case VK_RETURN:
                    Apply();
                    return;
                case VK_ESCAPE:
                    if (m_dragging)
                    {
                        m_dragging = false;
                        m_host.Capture(false);
                        Handle(m_tool->PointerCancel());
                        return;
                    }
                    if (m_tool->Escape())
                    {
                        // The tool dropped a half-done step (a picture to place, a selection).
                        Redraw();
                        return;
                    }
                    m_host.Close();
                    return;
                case VK_SPACE:
                    m_space = true;
                    return;
                case VK_NEXT:
                    ShowFile((m_index + 1) % m_files.size());
                    return;
                case VK_PRIOR:
                    ShowFile(m_index ? m_index - 1 : m_files.size() - 1);
                    return;
                default:
                    break;
                }
                if (ctrl)
                {
                    switch (vk)
                    {
                    case 'Z':
                        shift ? Redo() : Undo();
                        return;
                    case 'Y':
                        Redo();
                        return;
                    case '0':
                    case VK_NUMPAD0:
                        m_view.Fit(kFitMargin);
                        Redraw();
                        return;
                    case '1':
                    case VK_NUMPAD1:
                        m_view.ZoomAt(1.0, centre);
                        Redraw();
                        return;
                    case VK_OEM_PLUS:
                    case VK_ADD:
                        m_view.Step(1, centre);
                        Redraw();
                        return;
                    case VK_OEM_MINUS:
                    case VK_SUBTRACT:
                        m_view.Step(-1, centre);
                        Redraw();
                        return;
                    default:
                        break;
                    }
                }
                if (m_full && !Busy())
                    Handle(m_tool->Key(vk, shift, ctrl));
            }

            // ---- The painter tools draw with ----------------------------------------------------------
            class Overlay final : public IPainter
            {
            public:
                Overlay(View& v, const D2D1_RECT_F& canvas) : m_v(v), m_canvas(canvas)
                {
                    const auto& t = v.Theme();
                    m_colors.dark = t.dark;
                    m_colors.accent = FromD2(t.accent);
                    m_colors.onAccent = FromD2(t.onAccent);
                    m_colors.text = FromD2(t.text);
                    m_colors.textDim = FromD2(t.textDim);
                    m_colors.shade = Color{ 0, 0, 0, t.dark ? 0.6f : 0.5f };
                    m_colors.line = Color{ 1, 1, 1, 0.95f };
                    m_colors.handle = Color{ 1, 1, 1, 1 };
                }
                const Colors& Theme() const override { return m_colors; }
                double Zoom() const override { return m_v.m_view.Zoom(); }
                void FillRect(const RectD& r, Color c) override { m_v.P().FillBox(Rect(m_v.m_view.ToView(r)), D2(c)); }
                void StrokeRect(const RectD& r, Color c, float widthDip, bool dashed) override
                {
                    static constexpr float kDashes[] = { 4.f, 3.f };
                    m_v.P().OutlineBox(Rect(m_v.m_view.ToView(r)), D2(c), widthDip, dashed ? std::span<const float>(kDashes) : std::span<const float>());
                }
                void Line(PointD a, PointD b, Color c, float widthDip) override
                {
                    const auto va = m_v.m_view.ToView(a), vb = m_v.m_view.ToView(b);
                    m_v.P().Line({ float(va.x), float(va.y) }, { float(vb.x), float(vb.y) }, D2(c), 1.f, widthDip);
                }
                void ShadeOutside(const RectD& keep, Color c) override
                {
                    const auto k = Rect(m_v.m_view.ToView(keep));
                    const auto& v = m_canvas;
                    m_v.P().FillBox({ v.left, v.top, v.right, k.top }, D2(c));
                    m_v.P().FillBox({ v.left, k.bottom, v.right, v.bottom }, D2(c));
                    m_v.P().FillBox({ v.left, k.top, k.left, k.bottom }, D2(c));
                    m_v.P().FillBox({ k.right, k.top, v.right, k.bottom }, D2(c));
                }
                void DrawEffect(const RectD& r, Effect effect) override
                {
                    const auto* layer = m_v.EffectLayer(effect);
                    const auto v = Rect(m_v.m_view.ToView(r));
                    if (!layer || !m_v.P().CanDraw(*layer))
                    {
                        // Still being made, or too large for the graphics card: a veil, so the cover reads as a cover.
                        m_v.P().FillBox(v, { 0.5f, 0.5f, 0.5f, 0.85f });
                        return;
                    }
                    m_v.P().Clip(v);
                    const auto placed = m_v.Placed(double(m_v.m_full->width) / layer->Pixels().w);
                    m_v.P().DrawPicture(*layer, placed.lies, placed.sharp);
                    m_v.P().Unclip();
                }
                void Grip(PointD at, bool hot) override
                {
                    const auto p = m_v.m_view.ToView(at);
                    const float s = hot ? 6.f : 4.5f;
                    const D2D1_RECT_F r{ float(p.x) - s, float(p.y) - s, float(p.x) + s, float(p.y) + s };
                    m_v.P().FillBox(r, hot ? m_v.Theme().accent : D2D1_COLOR_F{ 1, 1, 1, 1 });
                    m_v.P().OutlineBox(r, hot ? m_v.Theme().onAccent : m_v.Theme().accent, 1.5f);
                }
                void Tag(PointD at, const std::wstring& text, Color back, Color fore) override
                {
                    const auto p = m_v.m_view.ToView(at);
                    const float w = m_v.TextWidth(text, 12.f) + 14.f, h = 22.f;
                    const float x = std::clamp(float(p.x), m_canvas.left + 4, std::max(m_canvas.left + 4, m_canvas.right - w - 4));
                    const float y = std::clamp(float(p.y), m_canvas.top + 4, std::max(m_canvas.top + 4, m_canvas.bottom - h - 4));
                    const D2D1_RECT_F r{ x, y, x + w, y + h };
                    m_v.P().FillRounded(r, 4.f, D2(back), 1.f);
                    m_v.DrawText(text, kit::LineFont(12.f, false, kit::Side::Middle), r, D2(fore));
                }

            private:
                View& m_v;
                D2D1_RECT_F m_canvas;
                Colors m_colors;
            };

            // ---- State ------------------------------------------------------------------------------
            EditorHost& m_host;
            std::vector<std::wstring> m_files;
            std::shared_ptr<ICanvasTool> m_tool;
            std::function<void(nlohmann::json)> m_apply;
            std::function<void()> m_closed;   // still set when the window closes without applying
            std::shared_ptr<std::atomic<bool>> m_alive;
            std::stop_source m_stop;
            D2D1_SIZE_F m_size{};
            Modifiers m_modifiers;   // of the event being handled
            std::vector<kit::Button> m_buttons;
            kit::ButtonRow m_row;

            Mode m_mode = Mode::Editor;
            std::unique_ptr<Prepass> m_prepass;   // until it starts
            std::wstring m_prepassMessage;
            double m_prepassProgress = 0;

            size_t m_index = 0;
            uint64_t m_generation = 0;
            std::shared_ptr<const Raster> m_full;
            bool m_alpha = false;
            std::wstring m_loadError;
            std::shared_ptr<sd::Painter::Picture> m_picture;     // a copy of it for the screen
            std::shared_ptr<sd::Painter::Picture> m_checker;
            bool m_checkerDark = false;
            std::shared_ptr<sd::Painter::Picture> m_layers[2];   // Effect::Blur, Effect::Pixelate
            bool m_layerPending[2]{};

            ViewTransform m_view;
            SizeD m_viewImage;
            D2D1_RECT_F m_tab{}, m_zoomField{}, m_barDivider{}, m_barText{};   // on the tool bar
            uint64_t m_fileBytes = 0;   // the picture's file, for the footer
            bool m_dragging = false, m_panning = false, m_space = false;
            D2D1_POINT_2F m_panFrom{};
            int m_wheel = 0;

            std::vector<Control> m_controls;
            std::vector<Item> m_items;
            float m_scroll = 0, m_contentHeight = 0;
            std::string m_hotControl;
            int m_hotPart = -1;
            std::string m_editId, m_sliderId;
            std::wstring m_editText;
            std::wstring m_status;
            int m_jobs = 0;

            std::vector<nlohmann::json> m_undo;
            size_t m_undoAt = 0;

            D2D1_POINT_2F m_mouse{};
            DropList m_drop;
            std::map<std::wstring, std::shared_ptr<sd::Painter::Picture>> m_thumbs;   // null while loading, or unreadable
        };
    }

    double PreviewScale(double needed, SizeD size, double limit)
    {
        const double scale = std::min(1.0, std::exp2(std::ceil(std::log2(std::max(needed, 1.0 / 64)))));
        return std::min(scale, limit / std::max(size.w, size.h));
    }

    std::unique_ptr<EditorView> MakeEditorView(EditorRequest request, EditorHost& host)
    {
        return std::make_unique<View>(std::move(request), host);
    }
}
