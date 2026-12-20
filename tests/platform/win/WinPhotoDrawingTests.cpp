// The photo tools' results look as they did: this draws backgrounds, collages and every kind of mark with
// Direct2D's software rasterizer, and compares them with recorded pictures (Pictures.h). Edit Photos has
// its own tests (PhotoTests.cpp): its maths is the same on the GPU and on the CPU.
#include "Pictures.h"
#include "TestUtil.h"
#include "photo/Compose.h"

#include <d2d1_1.h>

#include <cmath>

using namespace sd;
using namespace sd::test;

namespace
{
    // Something in every part of it, and no two pictures alike.
    photo::Picture Photo(UINT w, UINT h, int tone)
    {
        auto r = std::make_shared<canvas::Raster>();
        EXPECT_TRUE(r->Allocate(w, h));
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x)
            {
                uint8_t* p = r->At(x, y);
                p[0] = static_cast<uint8_t>(x * 200 / w + 20);
                p[1] = static_cast<uint8_t>(y * 200 / h + 30);
                p[2] = static_cast<uint8_t>((((x / 23) + (y / 19)) % 2 ? 190 : 70) + tone % 60);
                p[3] = 255;
            }
        return photo::Picture::Of(std::move(r));
    }

    void Check(const std::string& name, double width, double height, double scale, const std::function<HRESULT(ID2D1DeviceContext*)>& draw)
    {
        const SIZE size{ static_cast<LONG>(std::ceil(width * scale)), static_cast<LONG>(std::ceil(height * scale)) };
        CheckPicture(L"photo", Widen(name), [&](Picture& out) -> HRESULT {
            Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
            RETURN_IF_FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()));
            HRESULT drawn = E_FAIL;
            RETURN_IF_FAILED(DrawPicture(d2d.Get(), size, out, [&](ID2D1RenderTarget* target) {
                Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
                drawn = target->QueryInterface(IID_PPV_ARGS(&dc));
                if (SUCCEEDED(drawn))
                    drawn = draw(dc.Get());
            }));
            return drawn;
        });
    }

    void CheckBackground(const std::string& name, const photo::BackgroundParams& p, double scale = 1.0)
    {
        const auto picture = Photo(360, 240, 0);
        const auto behind = Photo(200, 320, 40);
        const auto layout = photo::LayoutBackground(picture.width, picture.height, p);
        Check(name, layout.width, layout.height, scale, [&](ID2D1DeviceContext* dc) {
            photo::Bitmaps bitmaps;
            photo::BackgroundCache cache;
            return photo::DrawBackground(dc, 0, scale, picture, p, layout, behind, bitmaps, cache);
        });
    }

    void CheckCollage(const std::string& name, const photo::CollageParams& p, double scale = 1.0)
    {
        const std::vector<photo::Picture> pictures = { Photo(300, 200, 0), Photo(200, 300, 12), Photo(260, 260, 24), Photo(400, 180, 36), Photo(180, 240, 48) };
        std::vector<canvas::SizeD> sizes;
        for (const auto& one : pictures)
            sizes.push_back({ double(one.width), double(one.height) });
        const auto layout = photo::LayoutCollage(sizes, p);
        Check(name, layout.width, layout.height, scale, [&](ID2D1DeviceContext* dc) {
            photo::Bitmaps bitmaps;
            return photo::DrawCollage(dc, 0, scale, pictures, p, layout, bitmaps);
        });
    }

    void CheckMarks(const std::string& name, photo::Annotations marks, double scale = 1.0)
    {
        const auto picture = Photo(640, 480, 10);
        const std::map<std::wstring, photo::Picture> images = { { L"placed.png", Photo(90, 60, 50) } };
        Check(name, picture.width, picture.height, scale, [&](ID2D1DeviceContext* dc) {
            photo::Bitmaps bitmaps;
            return photo::DrawAnnotated(dc, 0, scale, picture, marks, images, bitmaps);
        });
    }

    photo::Annotation Make(photo::Mark kind, canvas::PointD a, canvas::PointD b, uint32_t colour = 0xE81123)
    {
        photo::Annotation m;
        m.kind = kind;
        m.a = a;
        m.b = b;
        m.color = colour;
        m.fontSize = 24;
        return m;
    }

    photo::Annotations EveryMark()
    {
        using photo::Mark;
        photo::Annotations all;
        all.Add(Make(Mark::Arrow, { 30, 40 }, { 170, 90 }));
        all.Add(Make(Mark::Rect, { 200, 30 }, { 300, 90 }, 0x0078D4));
        auto filled = Make(Mark::Rect, { 320, 30 }, { 420, 90 }, 0x107C10);
        filled.fill = true;
        all.Add(filled);
        all.Add(Make(Mark::Ellipse, { 440, 30 }, { 540, 90 }, 0xFFB900));
        auto disc = Make(Mark::Ellipse, { 560, 30 }, { 620, 90 }, 0x8764B8);
        disc.fill = true;
        all.Add(disc);
        auto callout = Make(Mark::Callout, { 40, 130 }, { 210, 200 }, 0xFFFFFF);
        callout.text = L"Look at this";
        callout.tip = { 120, 260 };
        all.Add(callout);
        all.Add(Make(Mark::Number, { 260, 160 }, {}));
        all.Add(Make(Mark::Number, { 320, 160 }, {}, 0xFFFFFF));
        auto loupe = Make(Mark::Magnifier, { 400, 170 }, { 540, 190 });
        loupe.radius = 28;
        all.Add(loupe);
        auto placed = Make(Mark::Image, { 40, 300 }, { 175, 390 });
        placed.image = L"placed.png";
        all.Add(placed);
        auto pen = Make(Mark::Pen, {}, {}, 0x00B7C3);
        for (int i = 0; i <= 24; ++i)
            pen.points.push_back({ 210.0 + i * 8, 340 + 40 * std::sin(i / 3.0) });
        all.Add(pen);
        auto dot = Make(Mark::Pen, {}, {}, 0x00B7C3);
        dot.points = { { 420, 400 } };
        dot.width = 14;
        all.Add(dot);
        auto marker = Make(Mark::Highlighter, {}, {}, 0xFFF100);
        marker.points = { { 440, 300 }, { 520, 310 }, { 600, 296 } };
        marker.width = 26;
        all.Add(marker);
        all.Add(Make(Mark::Check, { 450, 350 }, { 490, 390 }, 0x107C10));
        all.Add(Make(Mark::Cross, { 520, 350 }, { 560, 390 }));
        auto words = Make(Mark::Text, { 40, 420 }, {}, 0xFFFFFF);
        words.text = L"Words on the picture";
        all.Add(words);
        return all;
    }

    photo::Annotations EveryText()
    {
        using photo::Align;
        photo::Annotations all;
        const auto add = [&](double y, const wchar_t* text, const std::function<void(photo::Annotation&)>& set) {
            auto m = Make(photo::Mark::Text, { 30, y }, { 300, y + 60 }, 0x202020);
            m.text = text;
            set(m);
            all.Add(m);
        };
        add(20, L"Bold on a backdrop", [](auto& m) { m.weight = 700, m.fill = true, m.color = 0xFFB900; });
        add(70, L"Italic, underlined", [](auto& m) { m.italic = m.underline = true, m.font = L"Georgia"; });
        add(120, L"Wrapped at the width of its box, centred in it", [](auto& m) { m.wrap = true, m.align = Align::Centre, m.weight = 400; });
        add(220, L"Wrapped, and lined up on the right of its box", [](auto& m) { m.wrap = m.fill = true, m.align = Align::Right, m.font = L"Arial"; });
        add(330, L"Two lines\nof its own", [](auto& m) { m.fontSize = 36, m.color = 0xE81123; });
        return all;
    }
}

TEST(PhotoDrawing, BackgroundsLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    using photo::Fill;
    photo::BackgroundParams p;
    CheckBackground("background", p);
    CheckBackground("background-preview", p, 0.5);
    p.angle = 30;
    p.shadow = 100;
    p.radius = 100;
    CheckBackground("background-angle", p);
    p.fill = Fill::Solid;
    p.shadow = p.radius = 0;
    CheckBackground("background-plain", p);
    p = {};
    p.fill = Fill::Blur;
    CheckBackground("background-blur", p);
    p.fill = Fill::Image;
    p.blur = 0;
    p.aspect = photo::AspectChoices()[1].id;
    CheckBackground("background-image", p);
    p.blur = 70;
    p.padding = 25;
    CheckBackground("background-image-blur", p);
    p.aspect = photo::kFitToPicture;
    p.radius = 60;
    CheckBackground("background-fit", p);
}

TEST(PhotoDrawing, CollagesLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    using photo::CollageKind;
    photo::CollageParams p;
    p.size = 600;
    CheckCollage("collage-grid", p);
    p.kind = CollageKind::Row;
    CheckCollage("collage-row", p);
    p.kind = CollageKind::Column;
    CheckCollage("collage-column", p);
    p.kind = CollageKind::Featured;
    p.radius = 60;
    p.spacing = 60;
    p.background = 0x203040;
    CheckCollage("collage-featured", p);
    CheckCollage("collage-preview", p, 0.4);
    p.kind = CollageKind::Grid;
    p.fit = true;
    p.order = { 4, 2, 0, 1, 3 };
    CheckCollage("collage-fit", p);
}

TEST(PhotoDrawing, MarksLookAsRecorded)
{
    if (!RecordedHere())
        GTEST_SKIP() << kOtherPc;
    CheckMarks("marks", EveryMark());
    CheckMarks("marks-preview", EveryMark(), 0.5);
    CheckMarks("marks-text", EveryText());
    CheckMarks("marks-text-preview", EveryText(), 0.6);
}
