// The wheel's look is locked: this draws it in the states it can be in, and compares every byte with a
// recorded picture (tests/platform/win/wheel). The pictures hold the canvas's own bytes
// (premultiplied BGRA, kept as they are in a PNG), drawn by Direct2D's software rasterizer, so they
// don't depend on a graphics card. They do depend on Windows' fonts and its Direct2D: they are of CI's
// windows-2022, and on another PC the comparison is skipped, but never on CI (docs/BUILDING.md).
//
// SHIFTDROP_RECORD_WHEEL: a folder to write the pictures to instead of comparing them, for a change of
// look that is meant, or when CI's Windows changed.
// SHIFTDROP_WHEEL_DIFFERENT: a folder that gets each picture that came out different.
#include "Overlay.h"
#include "TestUtil.h"
#include "Utf.h"
#include "Wic.h"

#include <windows.h>
#include <wil/result_macros.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>

using Microsoft::WRL::ComPtr;

namespace sd
{
    // Overlay's friend: puts a wheel in a state and draws it, with no window, cursor or clock.
    struct WheelPictures
    {
        struct Picture
        {
            UINT w = 0, h = 0;
            std::vector<BYTE> px;
        };

        Overlay wheel;
        bool ready = false;

        explicit WheelPictures(Style style = Style::Solid, bool dark = false, float scale = 1.f, int rings = 1)
            : wheel(nullptr, { { L"Convert", L"Shift", 0xE895, true }, { L"Tools", L"", 0xE90F }, { L"Reduce size", L"", 0xE73F }, { L"File actions", L"", 0xE8B7 } }, {}, {}, {})
        {
            ready = wheel.InitGraphics();
            if (!ready)
                return;
            wheel.m_painter = std::make_unique<D2DPainter>(wheel.m_d2d.Get(), wheel.m_dwrite.Get(), wheel.m_textFamily, wheel.m_iconFamily);
            wheel.m_painter->SetScale(scale);
            wheel.m_scale = scale;
            wheel.m_appearance.style = style;
            wheel.m_palette = theme::MakePalette(style, dark, accent::Preset(accent::Choice::Tide));
            wheel.m_motion = true;
            wheel.m_mode = Overlay::Mode::Wheel;
            wheel.Measure(rings);
            wheel.m_tileOut = std::round(wheel::kInnerOutDip * scale);   // as ShowProbe leaves it until there are slices
            wheel.m_lastPt = POINT{ wheel.m_size.cx / 2, wheel.m_size.cy / 2 };
        }

        void Show(WheelContent content, int page = 0)
        {
            wheel.m_content = std::move(content);
            wheel.Arrange(page);
        }
        // The highlight on a slot, `t` of the way there, as OnFrame leaves it.
        void Hover(int slot, float t)
        {
            wheel.m_hot = slot;
            if (wheel.Selectable(slot))
            {
                wheel.m_detail = slot;
                wheel.m_hotT[static_cast<size_t>(slot)] = t;
            }
            else if (wheel.Explains(slot))
            {
                wheel.m_why = slot;
                wheel.m_whyT = t;
            }
        }
        void Section(int ring) { wheel.m_ring = ring; }
        void OnlySections(size_t count) { wheel.m_rings.resize(count); }   // the others are turned off
        void NoMotion() { wheel.m_motion = false; }                        // Windows' animation effects are off
        // A slice the highlight is fading out of.
        void StillLit(int slot, float t) { wheel.m_hotT[static_cast<size_t>(slot)] = t; }
        void Opening(float t) { wheel.m_openT = t; }
        void Closing(float t, bool dropped, float away)
        {
            wheel.m_mode = Overlay::Mode::Closing;
            wheel.m_closeT = t;
            wheel.m_dropped = dropped;
            wheel.m_away = away;
        }
        // The drag picture, 64 x 64 hanging below the cursor, with the cursor `x`, `y` px from the centre.
        void Drag(int x, int y, float badge)
        {
            wheel.m_inDrag = true;
            wheel.m_lastPt = POINT{ std::lround(wheel.m_c.x) + x, std::lround(wheel.m_c.y) + y };
            wheel.m_picture = RECT{ -32, -40, 32, 24 };
            const auto picture = wheel.PictureRect();
            if (!picture)
                return;
            const auto size = wheel::BadgeSize(*wheel.m_painter, wheel.State());
            const float half = wheel.m_inner / wheel.m_scale - 4.f;
            const auto plan = wheel::PlanCentre(wheel::Rect{ -half, wheel::kMainTopDip, half, wheel::kDetailBottomDip }, picture, size.width, size.height, true);
            wheel.m_badge = plan.badge;
            wheel.m_badgeAt = D2D1::Point2F(wheel.m_c.x + plan.x * wheel.m_scale, wheel.m_c.y + plan.y * wheel.m_scale);
            wheel.m_badgeT = badge;
        }
        // Turning to another wheel or page, `t` of the way there.
        void Turn(WheelContent next, int ring, int page, int direction, float t)
        {
            wheel.m_prevLayout = wheel.m_layout;
            wheel.m_prevShown = wheel.m_shown;
            wheel.m_prevFits = wheel.m_fits;
            wheel.m_ring = ring;
            Show(std::move(next), page);
            wheel.m_switchDir = direction;
            wheel.m_switchT = t;
        }
        // What is under the Glass style: soft bands of colour, as a blurred screen is.
        void Backdrop()
        {
            constexpr UINT n = 80;
            wheel.m_backdropPx.w = wheel.m_backdropPx.h = n;
            for (UINT y = 0; y < n; ++y)
                for (UINT x = 0; x < n; ++x)
                    wheel.m_backdropPx.px.push_back(0xFF000000u | (40 + x * 2) << 16 | (200 - y * 2) << 8 | (80 + (x + y) % 100));
            wheel.m_backdropStep = 6.f * wheel.m_scale;
            wheel.m_backdropOrigin = POINT{ -8, -8 };
        }

        HRESULT Draw(Picture& out)
        {
            auto factory = wic::Factory();
            RETURN_HR_IF_NULL(E_FAIL, factory);
            out.w = static_cast<UINT>(wheel.m_size.cx);
            out.h = static_cast<UINT>(wheel.m_size.cy);
            ComPtr<IWICBitmap> bitmap;
            RETURN_IF_FAILED(factory->CreateBitmap(out.w, out.h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap));
            // As Canvas::Begin makes its target, but always the software rasterizer, on a WIC bitmap.
            const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            ComPtr<ID2D1RenderTarget> target;
            RETURN_IF_FAILED(wheel.m_d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target));
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            target->BeginDraw();
            target->SetTransform(D2D1::Matrix3x2F::Identity());
            target->Clear(D2D1::ColorF(0, 0.f));
            wheel.m_rt = target.Get();
            wheel.DrawWheel();
            wheel.m_rt = nullptr;
            wheel.m_painter->SetBackdrop(nullptr, 1.f, {});   // its bitmap was this target's
            RETURN_IF_FAILED(target->EndDraw());
            out.px.resize(static_cast<size_t>(out.w) * out.h * 4);
            return bitmap->CopyPixels(nullptr, out.w * 4, static_cast<UINT>(out.px.size()), out.px.data());
        }
    };
}

using namespace sd;
using namespace sd::test;

namespace
{
    using Picture = WheelPictures::Picture;

    HRESULT Save(const Picture& picture, const std::wstring& path)
    {
        auto factory = wic::Factory();
        RETURN_HR_IF_NULL(E_FAIL, factory);
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        RETURN_IF_FAILED(factory->CreateStream(&stream));
        RETURN_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
        RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        RETURN_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
        RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
        RETURN_IF_FAILED(frame->Initialize(nullptr));
        RETURN_IF_FAILED(frame->SetSize(picture.w, picture.h));
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;   // the bytes as they are, not converted
        RETURN_IF_FAILED(frame->SetPixelFormat(&format));
        RETURN_HR_IF(E_FAIL, format != GUID_WICPixelFormat32bppBGRA);
        RETURN_IF_FAILED(frame->WritePixels(picture.h, picture.w * 4, static_cast<UINT>(picture.px.size()), const_cast<BYTE*>(picture.px.data())));
        RETURN_IF_FAILED(frame->Commit());
        return encoder->Commit();
    }

    WheelSlice Named(const wchar_t* label, const wchar_t* detail = L"", bool enabled = true)
    {
        return WheelSlice{ label, L"x", enabled, 0, false, detail };
    }
    WheelSlice Icon(const wchar_t* label, wchar_t icon, const wchar_t* detail = L"", bool mirror = false)
    {
        return WheelSlice{ label, L"x", true, icon, mirror, detail };
    }
    // Convert for a photo: names alone, one dimmed with its reason.
    WheelContent Formats()
    {
        return { { Named(L"PNG", L"PNG, lossless"), Named(L"JPG", L"JPEG, quality 92"), Named(L"WebP", L"WebP, quality 85"), Named(L"AVIF", L"AVIF, quality 60"),
                   Named(L"HEIC", L"Needs HEIF Image Extensions", false), Named(L"TIFF", L"TIFF, lossless"), Named(L"BMP", L"Bitmap, uncompressed") },
                 L"3 files" };
    }
    // Tools: icons above labels of one and two lines, one of them mirrored.
    WheelContent Tools(size_t count)
    {
        const std::vector<WheelSlice> all = {
            Icon(L"Rotate right", 0xE7AD, L"Rotate 90° clockwise"), Icon(L"1920 px", 0xE740, L"Fit within 1920 px"), Icon(L"Flip", 0xE8AB, L"Mirror left to right"),
            Icon(L"50%", 0xE73F, L"Half the width and height"), Icon(L"Rotate left", 0xE7AD, L"Rotate 90° counter-clockwise", true), Icon(L"1080 px", 0xE740, L"Fit within 1080 px"),
            Named(L"Compress", L"Smaller JPEG (WebP and AVIF stay), quality 75"), Named(L"Under 1 MB", L"Best quality that fits in 1 MB"), Icon(L"Crop", 0xE7A8, L"Crop"),
            Icon(L"Redact", 0xE72E, L"Cover what should not be seen"),
        };
        WheelContent content;
        content.centerText = L"1 file";
        for (size_t i = 0; i < count; ++i)
            content.slices.push_back(all[i % all.size()]);
        return content;
    }
    // Reduce size: a hovered slice has a headline of its own.
    WheelContent Reduce()
    {
        WheelContent content;
        content.centerText = L"8.4 MB";
        for (const auto* label : { L"−90%", L"−80%", L"−70%", L"−60%", L"−50%", L"−40%", L"−30%", L"−20%" })
        {
            content.slices.push_back(Named(label, L"was 8.4 MB"));
            content.slices.back().headline = L"≈ 4.2 MB";
        }
        return content;
    }

    // Slices with no detail, dimmed under an icon, and with more to say than a badge is wide; and a count
    // that takes two lines.
    WheelContent Plain()
    {
        auto dimmed = Icon(L"Crop", 0xE7A8, L"Not for this picture");
        dimmed.enabled = false;
        return { { Named(L"PNG"), dimmed, Icon(L"Flip", 0xE8AB), Named(L"Fit", L"The best quality that still fits in the size you chose, in as many tries as it takes") },
                 L"12,345 files chosen" };
    }

    struct State
    {
        const wchar_t* name;
        std::function<HRESULT(Picture&)> draw;
    };
    template <class Set>
    std::function<HRESULT(Picture&)> With(Style style, bool dark, float scale, int rings, Set set)
    {
        return [=](Picture& out) {
            WheelPictures w(style, dark, scale, rings);
            RETURN_HR_IF(E_FAIL, !w.ready);
            set(w);
            return w.Draw(out);
        };
    }

    // The states the drawing tells apart. A slice picked by key is drawn as a hovered one, and the wheel
    // has no focus mark of its own, so the keyboard has no pictures of its own either. Not here: the
    // placeholder build's plain ring, which is another build.
    const std::vector<State>& States()
    {
        using W = WheelPictures;
        constexpr auto solid = Style::Solid, glass = Style::Glass;
        static const std::vector<State> states = {
            { L"one-ring-light", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); }) },
            { L"one-ring-dark", With(solid, true, 1.f, 1, [](W& w) { w.Show(Formats()); }) },
            { L"hovered-light", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Hover(1, 1.f); }) },
            { L"hovered-dark", With(solid, true, 1.f, 1, [](W& w) { w.Show(Tools(8)); w.Hover(4, 1.f); }) },
            { L"hover-halfway", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Hover(1, 0.4f); w.StillLit(0, 0.6f); }) },
            { L"dimmed-with-reason", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Hover(4, 1.f); }) },
            { L"headline", With(solid, true, 1.f, 1, [](W& w) { w.Section(2); w.Show(Reduce()); w.Hover(3, 0.7f); }) },
            { L"two-rings-light", With(solid, false, 1.f, 2, [](W& w) { w.Section(1); w.Show(Tools(13)); w.Hover(2, 1.f); }) },
            { L"two-rings-dark", With(solid, true, 1.f, 2, [](W& w) { w.Section(1); w.Show(Tools(16)); w.Hover(11, 1.f); }) },
            { L"pages", With(solid, false, 1.f, 2, [](W& w) { w.Section(1); w.Show(Tools(25)); w.Hover(15, 1.f); }) },
            { L"one-slice", With(solid, false, 1.f, 1, [](W& w) { w.Show(Tools(1)); w.Hover(0, 0.5f); }) },
            { L"two-slices", With(solid, true, 1.f, 1, [](W& w) { w.Show(Tools(2)); }) },
            { L"nothing", With(solid, false, 1.f, 1, [](W& w) { w.Show({ {}, L"Not all images" }); }) },
            { L"badge", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Drag(0, 0, 1.f); }) },
            { L"badge-with-detail", With(solid, true, 1.f, 1, [](W& w) { w.Section(2); w.Show(Reduce()); w.Hover(0, 1.f); w.Drag(0, -20, 0.6f); }) },
            { L"picture-over-a-slice", With(solid, false, 1.f, 1, [](W& w) { w.Show(Tools(8)); w.Hover(0, 1.f); w.Drag(0, -93, 0.f); }) },
            { L"opening", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Opening(0.3f); }) },
            { L"closing-after-a-drop", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Hover(2, 1.f); w.Closing(0.5f, true, 0.f); }) },
            { L"closing-left", With(solid, true, 1.f, 1, [](W& w) { w.Show(Formats()); w.Closing(0.5f, false, 0.8f); }) },
            { L"turning-section", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Turn(Tools(8), 1, 0, 1, 0.35f); }) },
            { L"turning-section-back", With(solid, true, 1.f, 1, [](W& w) { w.Section(1); w.Show(Tools(8)); w.Turn(Formats(), 0, 0, -1, 0.6f); }) },
            { L"turning-page", With(solid, true, 1.f, 2, [](W& w) { w.Section(1); w.Show(Tools(25)); w.Turn(Tools(25), 1, 1, 1, 0.6f); }) },
            { L"no-motion", With(solid, false, 1.f, 1, [](W& w) { w.NoMotion(); w.Show(Formats()); w.Opening(0.3f); w.Hover(3, 1.f); }) },
            { L"one-section", With(solid, false, 1.f, 1, [](W& w) { w.OnlySections(1); w.Show(Formats()); }) },
            { L"no-sections", With(solid, true, 1.f, 1, [](W& w) { w.OnlySections(0); w.Show(Formats()); }) },
            { L"no-detail", With(solid, false, 1.f, 1, [](W& w) { w.Show(Plain()); w.Hover(0, 1.f); }) },
            { L"dimmed-with-icon", With(solid, false, 1.f, 1, [](W& w) { w.Show(Plain()); w.Hover(1, 0.5f); }) },
            { L"badge-with-reason", With(solid, false, 1.f, 1, [](W& w) { w.Show(Formats()); w.Hover(4, 0.7f); w.Drag(0, 0, 1.f); }) },
            { L"badge-without-detail", With(solid, true, 1.f, 1, [](W& w) { w.Show(Plain()); w.Hover(2, 1.f); w.Drag(0, 10, 1.f); }) },
            { L"badge-scaled-150", With(solid, false, 1.5f, 1, [](W& w) { w.Show(Plain()); w.Hover(3, 1.f); w.Drag(0, 0, 1.f); }) },
            { L"glass-light", With(glass, false, 1.f, 1, [](W& w) { w.Backdrop(); w.Show(Formats()); w.Hover(1, 1.f); }) },
            { L"glass-dark", With(glass, true, 1.f, 2, [](W& w) { w.Backdrop(); w.Section(1); w.Show(Tools(14)); w.Hover(9, 1.f); }) },
            { L"glass-no-snapshot", With(glass, true, 1.f, 1, [](W& w) { w.Show(Formats()); }) },
            { L"scaled-150", With(solid, false, 1.5f, 1, [](W& w) { w.Show(Tools(8)); w.Hover(6, 1.f); }) },
            { L"scaled-125-dark", With(solid, true, 1.25f, 2, [](W& w) { w.Section(3); w.Show(Tools(12)); w.Hover(0, 1.f); }) },
        };
        return states;
    }

    std::wstring Variable(const wchar_t* name)
    {
        wchar_t value[MAX_PATH]{};
        return GetEnvironmentVariableW(name, value, MAX_PATH) ? std::wstring(value) : std::wstring();
    }

    // Windows Server 2022, what the pictures are of: its build, whose Direct2D and fonts drew them.
    bool RecordedHere()
    {
        wchar_t build[16]{};
        DWORD size = sizeof(build);
        return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &size) ==
                   ERROR_SUCCESS &&
               std::wstring_view(build) == L"20348";
    }
}

TEST(WheelDrawing, EveryStateLooksAsRecorded)
{
    const auto record = Variable(L"SHIFTDROP_RECORD_WHEEL"), different = Variable(L"SHIFTDROP_WHEEL_DIFFERENT");
    if (record.empty() && Variable(L"CI").empty() && !RecordedHere())
        GTEST_SKIP() << "the recorded pictures are of Windows Server 2022, whose fonts differ from this PC's";
    const std::wstring recorded = Widen(SHIFTDROP_WHEEL_PICTURES);
    for (const auto& state : States())
    {
        SCOPED_TRACE(Narrow(state.name));
        Picture now;
        const HRESULT hr = state.draw(now);
        ASSERT_TRUE(SUCCEEDED(hr)) << std::hex << hr;
        if (!record.empty())
        {
            ASSERT_TRUE(SUCCEEDED(Save(now, record + L"\\" + state.name + L".png")));
            continue;
        }
        formats::Image then;
        ASSERT_TRUE(ReadPixels(recorded + L"\\" + state.name + L".png", then)) << "no recorded picture";
        ASSERT_EQ(then.width, now.w);
        ASSERT_EQ(then.height, now.h);
        size_t changed = 0;
        int most = 0;
        for (size_t i = 0; i < now.px.size(); i += 4)
        {
            int d = 0;
            for (size_t c = 0; c < 4; ++c)
                d = std::max(d, std::abs(int(now.px[i + c]) - int(then.bgra[i + c])));
            changed += d != 0;
            most = std::max(most, d);
        }
        EXPECT_EQ(changed, 0u) << "pixels differ, by at most " << most;
        if (changed && !different.empty())
            EXPECT_TRUE(SUCCEEDED(Save(now, different + L"\\" + state.name + L".png")));
    }
}

// The same state drawn twice is the same picture: what makes the comparison above mean anything.
TEST(WheelDrawing, DrawsTheSameEveryTime)
{
    Picture a, b;
    ASSERT_TRUE(SUCCEEDED(States()[3].draw(a)));
    ASSERT_TRUE(SUCCEEDED(States()[3].draw(b)));
    EXPECT_EQ(a.px, b.px);
    EXPECT_TRUE(std::any_of(a.px.begin(), a.px.end(), [](BYTE v) { return v != 0; }));
}
