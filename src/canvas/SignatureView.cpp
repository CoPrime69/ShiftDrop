#include "canvas/SignatureView.h"
#include "EditorChrome.h"
#include "KitButtons.h"
#include "KitDrawing.h"
#include "Log.h"
#include "photo/Annotations.h"
#include "photo/Drawing.h"
#include "photo/PhotoEngine.h"
#include "photo/Signatures.h"
#include "platform/Threads.h"
#include "platform/WinTypes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <thread>

namespace sd::canvas
{
    namespace
    {
        using Done = std::function<void(std::shared_ptr<const Raster>, bool)>;

        constexpr float kPad = 16.f;
        constexpr float kRow = 32.f;
        constexpr float kInkWidth = 2.6f;   // DIPs
        constexpr float kRenderScale = 4.f; // pixels per DIP in the saved signature
        constexpr uint32_t kInks[] = { 0x111111, 0x1F3A93 };

        D2D1_COLOR_F Rgb(uint32_t rgb) { return { ((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, 1.f }; }

        struct Opened
        {
            std::shared_ptr<Raster> original, clear;
            std::wstring error;
        };

        struct Inked
        {
            std::shared_ptr<Raster> ink;
            std::wstring error;
        };

        class SignatureView final : public HostedView
        {
        public:
            SignatureView(bool fromPicture, Done done, ViewHost& host)
                : m_host(host), m_picture(fromPicture), m_done(std::move(done)), m_alive(std::make_shared<std::atomic<bool>>(true))
            {
                m_buttons.push_back(kit::Button{ L"Cancel", 0, false, true, {}, [this] { m_host.Close(); } });
                m_buttons.push_back(kit::Button{ L"Add", 0, true, false, {}, [this] { Add(); } });
            }

            std::wstring Title() const override { return L"Add a signature"; }
            void Start() override
            {
                if (m_picture)
                    m_host.Post()([this] { ChoosePicture(); });   // straight to the Open dialog, once the pad shows
            }
            void Closing() override { m_alive->store(false); }

        private:
            Painter& P() const { return m_host.ViewPainter(); }
            const theme::EditorPalette& Theme() const { return m_host.Colours(); }

            // ---- Layout -----------------------------------------------------------------------------
            D2D1_RECT_F Card(D2D1_SIZE_F size) const { return D2D1_RECT_F{ kPad, 96, size.width - kPad, size.height - 112 }; }
            // Draw and From a photo: a segmented choice (its track, then the two options; Layout).
            D2D1_RECT_F Tab(int i) const { return m_tabs[static_cast<size_t>(i)]; }
            D2D1_RECT_F ToolRow(D2D1_SIZE_F size) const { return D2D1_RECT_F{ kPad, size.height - 100, size.width - kPad, size.height - 100 + kRow }; }
            D2D1_RECT_F ClearButton(D2D1_SIZE_F size) const
            {
                const auto r = ToolRow(size);
                return D2D1_RECT_F{ r.left, r.top, r.left + 96, r.bottom };
            }
            D2D1_RECT_F Swatch(D2D1_SIZE_F size, int i) const
            {
                const auto r = ToolRow(size);
                const float x = r.right - 2 * 36.f + i * 36.f;
                return D2D1_RECT_F{ x, r.top + 2, x + 28, r.top + 30 };
            }
            D2D1_RECT_F ClearToggle(D2D1_SIZE_F size) const
            {
                const auto r = ToolRow(size);
                return D2D1_RECT_F{ r.left, r.top, r.left + 250, r.bottom };
            }
            D2D1_RECT_F AnotherButton(D2D1_SIZE_F size) const
            {
                const auto r = ToolRow(size);
                return D2D1_RECT_F{ r.right - 150, r.top, r.right, r.bottom };
            }
            D2D1_RECT_F RememberToggle(D2D1_SIZE_F size) const
            {
                return D2D1_RECT_F{ kPad, size.height - kPad - kRow, std::min(size.width - kPad - 220, kPad + 230), size.height - kPad };
            }

            void Layout(D2D1_SIZE_F size) override
            {
                m_size = size;
                const auto tabs = chrome::Segments({ P().TextWidth(L"Draw", kit::LineFont(kit::kControlText, true)),
                                                     P().TextWidth(L"From a photo", kit::LineFont(kit::kControlText, true)) },
                                                   kPad, 50, std::max(200.f, size.width - 2 * kPad));
                for (size_t i = 0; i < tabs.size() && i < std::size(m_tabs); ++i)
                    m_tabs[i] = tabs[i];
                if (m_buttons.size() < 2)
                    return;
                const float y = size.height - kPad - kRow;
                m_buttons[0].rect = D2D1_RECT_F{ size.width - kPad - 208, y, size.width - kPad - 108, y + kRow };
                m_buttons[1].rect = D2D1_RECT_F{ size.width - kPad - 100, y, size.width - kPad, y + kRow };
            }

            static bool In(const D2D1_RECT_F& r, D2D1_POINT_2F p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }

            bool HasInk() const { return m_picture ? (m_seeThrough ? m_clear : m_original) != nullptr : !m_strokes.empty(); }

            // ---- Painting ---------------------------------------------------------------------------
            void Paint(D2D1_SIZE_F size) override
            {
                using kit::LineFont;
                using kit::Side;
                auto& p = P();
                const auto& c = Theme();
                m_buttons[1].enabled = HasInk() && !m_saving;
                p.Text(L"Add a signature", LineFont(chrome::kPanelTitle, true), { kPad, 14, size.width - kPad, 40 }, c.text);
                const wchar_t* tabs[] = { L"Draw", L"From a photo" };
                for (int i = 0; i < 2; ++i)
                    kit::DrawSegment(p, c, Tab(i), tabs[i], m_picture == (i == 1), i == 0 ? kit::Part::First : kit::Part::Last, { true, m_hot == 10 + i, false, false });
                p.Text(L"Stays on this PC", LineFont(12.f, false, Side::Right), { size.width - 220, 52, size.width - kPad, 80 }, c.textDim);

                const auto card = Card(size);
                kit::FillRound(p, card, c.paper, 8.f);   // light in both themes: signatures are dark ink
                kit::StrokeRound(p, card, c.controlLine, 1.f, 8.f);
                if (m_picture)
                    PaintPicture(card);
                else
                    PaintDrawing(card);

                if (m_picture)
                {
                    if (m_original)
                    {
                        const auto t = ClearToggle(size);
                        p.Text(L"Make the white see-through", LineFont(kit::kControlText), { t.left, t.top, t.right - 52, t.bottom }, c.text);
                        const float cy = (t.top + t.bottom) / 2;
                        kit::DrawSwitch(p, c, { t.right - 44, cy - 10, t.right - 4, cy + 10 }, m_seeThrough, { true, m_hot == 3, false, false });
                        kit::DrawButton(p, c, AnotherButton(size), L"Another picture…", 0, false, { true, m_hot == 4, false, false });
                    }
                }
                else
                {
                    kit::DrawButton(p, c, ClearButton(size), L"Clear", 0xE894, false, { !m_strokes.empty(), m_hot == 1, false, false });   // Clear
                    for (int i = 0; i < 2; ++i)
                    {
                        // The ink colours are the signature's, not the theme's.
                        const auto r = Swatch(size, i);
                        kit::DrawSwatch(p, c, { r.left - 3, r.top - 3, r.right + 3, r.bottom + 3 }, Rgb(kInks[i]), 0, c.text, static_cast<int>(m_ink) == i,
                                        { true, false, false, false });
                    }
                }
                const auto remember = RememberToggle(size);
                p.Text(L"Remember for next time", LineFont(kit::kControlText), { remember.left, remember.top, remember.right - 52, remember.bottom }, c.text);
                const float cy = (remember.top + remember.bottom) / 2;
                kit::DrawSwitch(p, c, { remember.right - 44, cy - 10, remember.right - 4, cy + 10 }, m_remember, { true, m_hot == 2, false, false });
                if (!m_status.empty())
                    p.Text(m_status, LineFont(12.f), { kPad, size.height - 64, size.width - kPad, size.height - 50 }, c.textDim);
                m_row.Draw(p, c, m_buttons);
            }

            void PaintDrawing(const D2D1_RECT_F& card)
            {
                auto& p = P();
                // A line to sign on, as on a form.
                const float base = card.top + (card.bottom - card.top) * 0.7f;
                p.Line({ card.left + 24, base }, { card.right - 24, base }, Theme().paperLine, 1.f, 1.f);
                if (m_strokes.empty())
                    p.Text(L"Sign here with the mouse or a pen", kit::LineFont(13.f, false, kit::Side::Middle), { card.left, base + 8, card.right, base + 30 }, Theme().paperFaint);
                const auto ink = Rgb(kInks[m_ink]);
                p.Clip(card);
                for (const auto& stroke : m_strokes)
                {
                    if (stroke.empty())
                        continue;
                    const auto at = [&](PointD q) { return D2D1_POINT_2F{ card.left + float(q.x), card.top + float(q.y) }; };
                    if (stroke.size() == 1)
                    {
                        p.FillCircle(at(stroke[0]), kInkWidth / 2, ink);
                        continue;
                    }
                    // Smoothed as the saved signature is (Annotations' pen strokes).
                    Painter::Figure figure{ at(stroke[0]), {}, true };
                    for (const auto& q : photo::SmoothStroke(stroke))
                        figure.segments.push_back({ .to = at(q.end), .bend = at(q.control) });
                    if (const auto shape = p.MakeShape({ &figure, 1 }))
                        p.Stroke(*shape, ink, kInkWidth);
                }
                p.Unclip();
            }

            void PaintPicture(const D2D1_RECT_F& card)
            {
                auto& p = P();
                const auto& shown = m_seeThrough ? m_clear : m_original;
                if (!shown)
                {
                    const std::wstring text = m_loading ? std::wstring(L"Opening…") : m_error.empty() ? std::wstring(L"Choose a photo or a scan of your signature on white paper.")
                                                                                                      : L"Can't use that picture: " + m_error;
                    p.Text(text, kit::LineFont(13.f, false, kit::Side::Middle), { card.left + 16, card.top + 16, card.right - 16, (card.top + card.bottom) / 2 - 4 }, Theme().paperText);
                    if (!m_loading)
                        kit::DrawButton(p, Theme(), ChooseButton(card), L"Choose a picture…", 0xE898, true, { true, m_hot == 5, false, false });   // Upload: an up arrow
                    return;
                }
                const auto* picture = m_drawn.Get(p, shown);
                if (!picture)
                    return;
                const float room = 16;
                const float s = std::min({ (card.right - card.left - 2 * room) / shown->width, (card.bottom - card.top - 2 * room) / shown->height, 2.f });
                const float w = shown->width * s, h = shown->height * s;
                const float x = (card.left + card.right - w) / 2, y = (card.top + card.bottom - h) / 2;
                p.DrawPicture(*picture, D2D1_RECT_F{ x, y, x + w, y + h }, 1.f);
            }

            D2D1_RECT_F ChooseButton(const D2D1_RECT_F& card) const
            {
                const float cx = (card.left + card.right) / 2, cy = (card.top + card.bottom) / 2;
                return { cx - 90, cy + 4, cx + 90, cy + 4 + kRow };
            }

            // ---- Actions ----------------------------------------------------------------------------
            void ChoosePicture()
            {
                if (m_saving)
                    return;   // the pad closes when that is done, and a dialog of its own must not be open then
                std::wstring path;
                if (!m_host.PickImage(path))
                    return;
                m_loading = true;
                m_error.clear();
                ++m_generation;
                m_host.Redraw();
                std::thread([this, post = m_host.Post(), path, generation = m_generation, alive = m_alive] {
                    const platform::ComApartmentForThread com(false);
                    auto out = std::make_shared<Opened>();
                    auto original = std::make_shared<Raster>();
                    if (SUCCEEDED(LoadRaster(path, *original, out->error, 2400)))
                    {
                        auto clear = std::make_shared<Raster>(*original);
                        photo::PaperToTransparent(*clear);
                        if (photo::TrimToInk(*clear, 12))
                            out->clear = std::move(clear);
                        out->original = std::move(original);
                        if (!out->clear)
                            out->error = L"no ink was found on it";
                    }
                    else if (out->error.empty())
                        out->error = L"it could not be opened";
                    if (alive->load())
                        post([this, out, generation] {
                            if (generation != m_generation)
                                return;
                            m_loading = false;
                            m_error = out->error;
                            if (out->original)
                            {
                                m_original = std::move(out->original);
                                m_clear = std::move(out->clear);
                                m_seeThrough = m_clear != nullptr;
                            }
                            m_host.Redraw();
                        });
                }).detach();
            }

            void Add()
            {
                if (!HasInk() || m_saving)
                    return;
                if (m_picture)
                {
                    Finish(m_seeThrough ? m_clear : m_original);
                    return;
                }
                // The strokes drawn again, larger, on a transparent picture of the writing area.
                const auto card = Card(m_size);
                photo::Annotations marks;
                for (const auto& stroke : m_strokes)
                {
                    photo::Annotation a;
                    a.kind = photo::Mark::Pen;
                    a.color = kInks[m_ink];
                    a.width = kInkWidth * kRenderScale;
                    for (const auto& p : stroke)
                        a.points.push_back({ p.x * kRenderScale, p.y * kRenderScale });
                    marks.Add(std::move(a));
                }
                const UINT w = static_cast<UINT>(std::ceil((card.right - card.left) * kRenderScale));
                const UINT h = static_cast<UINT>(std::ceil((card.bottom - card.top) * kRenderScale));
                m_saving = true;
                m_status = L"Saving the signature…";
                m_host.Redraw();
                std::thread([this, post = m_host.Post(), marks = std::move(marks), w, h, alive = m_alive] {
                    const platform::ComApartmentForThread com(false);
                    auto out = std::make_shared<Inked>();
                    Raster paper;
                    auto ink = std::make_shared<Raster>();
                    if (!paper.Allocate(w, h))
                        out->error = L"there isn't enough memory";
                    else if (SUCCEEDED(photo::RenderAnnotated(paper, marks, {}, *ink, out->error)) && photo::TrimToInk(*ink, 8))
                        out->ink = std::move(ink);
                    else if (out->error.empty())
                        out->error = L"it could not be drawn";
                    if (alive->load())
                        post([this, out] {
                            m_saving = false;
                            if (out->ink)
                            {
                                Finish(std::move(out->ink));
                                return;
                            }
                            m_status = L"The signature could not be made: " + out->error;
                            log::Warn(L"signature: {}", m_status);
                            m_host.Redraw();
                        });
                }).detach();
            }

            void Finish(std::shared_ptr<const Raster> ink)
            {
                auto done = std::move(m_done);
                const bool remember = m_remember;
                m_host.Close();   // deletes this
                if (done && ink)
                    done(std::move(ink), remember);
            }

            int HotAt(D2D1_POINT_2F p) const
            {
                const auto size = m_size;
                for (int i = 0; i < 2; ++i)
                    if (In(Tab(i), p))
                        return 10 + i;
                if (In(RememberToggle(size), p))
                    return 2;
                if (m_picture)
                {
                    if (m_original && In(ClearToggle(size), p))
                        return 3;
                    if (m_original && In(AnotherButton(size), p))
                        return 4;
                    if (!m_original && !m_loading && In(ChooseButton(Card(size)), p))
                        return 5;
                    return -1;
                }
                if (In(ClearButton(size), p))
                    return 1;
                for (int i = 0; i < 2; ++i)
                    if (In(Swatch(size, i), p))
                        return 20 + i;
                return -1;
            }

            void Click(int hot)
            {
                switch (hot)
                {
                case 1: m_strokes.clear(); break;
                case 2: m_remember = !m_remember; break;
                case 3: m_seeThrough = !m_seeThrough; break;
                case 4:
                case 5: ChoosePicture(); break;
                case 10:
                case 11: m_picture = hot == 11; m_status.clear(); break;
                case 20:
                case 21: m_ink = static_cast<size_t>(hot - 20); break;
                default: return;
                }
                m_host.Redraw();
            }

            // ---- Input ------------------------------------------------------------------------------
            CursorShape CursorAt(D2D1_POINT_2F p, Modifiers) override
            {
                return !m_picture && In(Card(m_size), p) ? CursorShape::Cross : HotAt(p) >= 0 || m_row.At(m_buttons, p) >= 0 ? CursorShape::Hand : CursorShape::Arrow;
            }

            void Down(D2D1_POINT_2F p, Press button, int clicks, Modifiers) override
            {
                if (button != Press::Main)
                    return;
                // A second click soon after the first is none of a button's.
                if (clicks == 2 && m_row.At(m_buttons, p) >= 0)
                    return;
                if (m_row.Down(m_buttons, p))
                {
                    if (m_row.Held())
                    {
                        m_host.Capture(true);
                        m_host.Redraw();
                    }
                    return;
                }
                const auto card = Card(m_size);
                if (!m_picture && In(card, p) && !m_saving)
                {
                    m_strokes.push_back({ PointD{ p.x - card.left, p.y - card.top } });
                    m_writing = true;
                    m_host.Capture(true);
                    m_host.Redraw();
                    return;
                }
                Click(HotAt(p));
            }

            void Move(D2D1_POINT_2F p, Modifiers) override
            {
                if (m_row.Move(m_buttons, p))
                    m_host.Redraw();
                if (m_row.Held())
                    return;
                if (m_writing && !m_strokes.empty())
                {
                    const auto card = Card(m_size);
                    const PointD at{ p.x - card.left, p.y - card.top };
                    auto& stroke = m_strokes.back();
                    if (std::hypot(at.x - stroke.back().x, at.y - stroke.back().y) >= 0.75)
                    {
                        stroke.push_back(at);
                        m_host.Redraw();
                    }
                    return;
                }
                const int hot = HotAt(p);
                if (hot != m_hot)
                {
                    m_hot = hot;
                    m_host.Redraw();
                }
            }

            void Up(D2D1_POINT_2F p, Press button, Modifiers) override
            {
                if (button != Press::Main)
                    return;
                if (m_row.Held())
                {
                    const auto action = m_row.Up(m_buttons, p);
                    m_host.Capture(false);
                    m_host.Redraw();
                    if (action)
                        action();   // may close the window: nothing after this touches members
                }
                else if (m_writing)
                {
                    m_writing = false;
                    m_host.Capture(false);
                    m_host.Redraw();
                }
            }

            void Leave() override
            {
                if (m_row.Leave())
                    m_host.Redraw();
            }

            void CaptureLost(bool) override
            {
                if (m_row.Cancel())
                    m_host.Redraw();
                m_writing = false;
            }

            void Key(unsigned vk, Modifiers modifiers) override
            {
                switch (vk)
                {
                case VK_ESCAPE: m_host.Close(); return;
                case VK_RETURN: Add(); return;
                case VK_DELETE:
                    m_strokes.clear();
                    m_host.Redraw();
                    return;
                case 'Z':
                    if (modifiers.ctrl && !m_strokes.empty() && !m_writing)
                    {
                        m_strokes.pop_back();   // the last stroke
                        m_host.Redraw();
                    }
                    return;
                case 'O':
                    if (modifiers.ctrl)
                    {
                        m_picture = true;
                        ChoosePicture();
                        m_host.Redraw();
                    }
                    return;
                default: return;
                }
            }

            ViewHost& m_host;
            D2D1_SIZE_F m_size{};
            std::vector<kit::Button> m_buttons;
            kit::ButtonRow m_row;
            bool m_picture = false;
            Done m_done;
            std::shared_ptr<std::atomic<bool>> m_alive;
            std::vector<std::vector<PointD>> m_strokes;   // DIPs in the writing area
            size_t m_ink = 0;
            bool m_writing = false, m_remember = true, m_seeThrough = true, m_loading = false, m_saving = false;
            std::shared_ptr<Raster> m_original, m_clear;
            std::wstring m_error, m_status;
            uint64_t m_generation = 0;
            photo::Pictures m_drawn;
            int m_hot = -1;
            D2D1_RECT_F m_tabs[2]{};
        };
    }

    std::unique_ptr<HostedView> MakeSignatureView(bool fromPicture, Done done, ViewHost& host)
    {
        return std::make_unique<SignatureView>(fromPicture, std::move(done), host);
    }
}
