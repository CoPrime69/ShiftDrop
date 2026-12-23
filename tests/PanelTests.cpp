// The top panel's size and layout (PanelLayout.h), the same on every system. Windows' drag picture over
// the wheel is in platform/win/WinPanelTests.cpp.
#include "PanelLayout.h"
#include "Settings.h"
#include "TestUtil.h"
#include "platform/Ini.h"

#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <optional>

using namespace sd;
using namespace sd::test;

namespace
{
    // ---- The top panel's size -------------------------------------------------------------------

    // The wheel names and the hint as the panel shows them, measured generously (0.6 em a letter
    // for the semibold names, 0.55 em for the hint) so a real font is never wider.
    const std::vector<std::wstring> kNames{ L"Convert", L"Tools", L"Reduce size", L"File actions" };
    const std::wstring kHint = L"Scroll or Shift+1\u20134";

    std::vector<float> NameWidths(float scale)
    {
        std::vector<float> out;
        for (const auto& name : kNames)
            out.push_back(static_cast<float>(name.size()) * 0.6f * panel::kTabFontDip * scale);
        return out;
    }
    float HintWidth(float scale) { return static_cast<float>(kHint.size()) * 0.55f * panel::kHintFontDip * scale; }

    float PanelScale(WheelSize size, float dpi, float heightPx) { return panel::Scale(SizeScale(size, dpi, heightPx)); }

    // The switcher as Island lays it out on a monitor `workWidth` pixels wide.
    panel::Switcher Fit(float scale, float workWidth)
    {
        const float available = panel::MaxContentWidth(scale, workWidth) - 2.f * panel::kInsetDip * scale;
        return panel::FitSwitcher(NameWidths(scale), HintWidth(scale), scale, available);
    }

    constexpr WheelSize kSizes[] = { WheelSize::Auto, WheelSize::Small, WheelSize::Medium, WheelSize::Large };

    template <class T>
    constexpr bool kHasHideCursor = requires(T t) { t.hideCursor; };
}

TEST(Panel, SizeScaleFollowsTheSetting)
{
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Medium, 1.f, 1080.f), 1.f);
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Small, 1.f, 1080.f), 0.85f);
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Large, 1.5f, 1080.f), 1.8f);
    // Auto: 1080p at 100% is the reference, 1440p gets larger (1.33, kept to 1.3), small screens stay readable.
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Auto, 1.f, 1080.f), 1.f);
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Auto, 1.f, 1440.f), 1.3f);
    EXPECT_FLOAT_EQ(SizeScale(WheelSize::Auto, 1.f, 768.f), 0.9f);
    EXPECT_NEAR(SizeScale(WheelSize::Auto, 1.25f, 1440.f), 1.25f * 1152.f / 1080.f, 1e-4f);
}

TEST(Panel, IsLargerThanTheWheelAndFollowsTheSizeSetting)
{
    for (const auto size : kSizes)
        EXPECT_FLOAT_EQ(PanelScale(size, 1.25f, 1440.f), 1.4f * SizeScale(size, 1.25f, 1440.f));
    EXPECT_LT(PanelScale(WheelSize::Small, 1.f, 1080.f), PanelScale(WheelSize::Medium, 1.f, 1080.f));
    EXPECT_LT(PanelScale(WheelSize::Medium, 1.f, 1080.f), PanelScale(WheelSize::Large, 1.f, 1080.f));
    EXPECT_LT(PanelScale(WheelSize::Auto, 1.f, 1080.f), PanelScale(WheelSize::Auto, 1.f, 1440.f));
}

// ---- Settings › Top panel size ----------------------------------------------------------------------

TEST(Panel, SizePercentKeepsToTheSlidersSteps)
{
    EXPECT_EQ(panel::SizePercent(100), 100);
    EXPECT_EQ(panel::SizePercent(160), 160);
    EXPECT_EQ(panel::SizePercent(300), 300);
    EXPECT_EQ(panel::SizePercent(155), 160);   // a hand edit lands on the nearest step
    EXPECT_EQ(panel::SizePercent(154), 150);
    EXPECT_EQ(panel::SizePercent(99), 100);
    EXPECT_EQ(panel::SizePercent(50), 50);
    EXPECT_EQ(panel::SizePercent(70), 70);
    EXPECT_EQ(panel::SizePercent(55), 60);
    EXPECT_EQ(panel::SizePercent(49), 50);
    EXPECT_EQ(panel::SizePercent(0), 50);
    EXPECT_EQ(panel::SizePercent(-40), 50);
    EXPECT_EQ(panel::SizePercent(301), 300);
    EXPECT_EQ(panel::SizePercent(100000), 300);
}

TEST(Panel, SizeSliderMultipliesTheSizeSetting)
{
    for (const auto size : kSizes)
        for (const float dpi : { 1.f, 1.25f, 1.5f, 2.f })
        {
            const float wheel = SizeScale(size, dpi, 1440.f);
            // 100% is the panel as it was; every other step multiplies it, Size setting and DPI included.
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 100), panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 100), 1.4f * wheel) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 200), 2.f * panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 160), 1.6f * panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 300), 3.f * panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 999), panel::Scale(wheel, 300)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 50), 0.5f * panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 80), 0.8f * panel::Scale(wheel)) << dpi;
            EXPECT_FLOAT_EQ(panel::Scale(wheel, 10), panel::Scale(wheel, 50)) << dpi;
        }
    // Small, Medium and Large keep their order at any slider value.
    EXPECT_LT(panel::Scale(SizeScale(WheelSize::Small, 1.f, 1080.f), 200), panel::Scale(SizeScale(WheelSize::Medium, 1.f, 1080.f), 200));
    EXPECT_LT(panel::Scale(SizeScale(WheelSize::Medium, 1.f, 1080.f), 200), panel::Scale(SizeScale(WheelSize::Large, 1.f, 1080.f), 200));
}

TEST(Panel, SizeSliderScalesEverythingTogether)
{
    // On a screen with room to spare, 200% doubles the tabs, gaps, hint and the whole switcher.
    const float s = PanelScale(WheelSize::Auto, 1.f, 1080.f);
    const auto one = Fit(s, 100000.f), two = Fit(2.f * s, 100000.f);
    ASSERT_TRUE(one.hint && two.hint);
    EXPECT_FLOAT_EQ(two.pad, 2.f * one.pad);
    EXPECT_FLOAT_EQ(two.iconGap, 2.f * one.iconGap);
    EXPECT_FLOAT_EQ(two.hintGap, 2.f * one.hintGap);
    ASSERT_EQ(two.tabs.size(), one.tabs.size());
    for (size_t i = 0; i < one.tabs.size(); ++i)
        EXPECT_NEAR(two.tabs[i], 2.f * one.tabs[i], 0.01f) << i;
    EXPECT_NEAR(two.width, 2.f * one.width, 0.05f);
    EXPECT_FLOAT_EQ(panel::MaxContentWidth(2.f * s, 100000.f), 2.f * panel::MaxContentWidth(s, 100000.f));
}

TEST(Panel, SizeSliderNeverRunsOffTheScreen)
{
    const auto names = NameWidths(1.f);   // DIPs
    // The window's lowest edge, from the top of the work area (Island::Layout).
    const auto bottom = [](float s) { return (panel::kTopGapDip + panel::kMaxHeightDip + panel::kPadDip) * s; };
    const auto check = [&](WheelSize size, float dpi, float width, float height) {
        const float base = PanelScale(size, dpi, height);
        // 100% is never changed, whatever the screen.
        EXPECT_FLOAT_EQ(panel::FitScale(base, base, names, width, height), base);
        for (int percent = panel::kSizeMinPercent; percent <= panel::kSizeMaxPercent; percent += panel::kSizeStepPercent)
        {
            const float asked = panel::Scale(SizeScale(size, dpi, height), percent);
            const float s = panel::FitScale(asked, base, names, width, height);
            EXPECT_LE(s, asked + 1e-5f) << percent;
            if (percent <= 100)
                EXPECT_FLOAT_EQ(s, asked) << percent;   // 100% and below are drawn as asked
            else
                EXPECT_GE(s, base) << percent;   // growth is cut back, but never below 100%
            if (s > base + 1e-4f)
            {
                // Grown: every name is still whole and the window stays in the top half of the screen.
                const auto fit = Fit(s, width);
                EXPECT_FLOAT_EQ(fit.nameScale, 1.f) << percent;
                EXPECT_LE(fit.width + 2.f * panel::kInsetDip * s, panel::MaxContentWidth(s, width) + 0.05f) << percent;
                EXPECT_LE(bottom(s), height / 2.f + 0.05f) << percent;
            }
        }
    };
    for (const auto size : kSizes)
    {
        check(size, 1.f, 1920.f, 1032.f);
        check(size, 1.5f, 1920.f, 1032.f);
        check(size, 1.f, 1366.f, 728.f);
        check(size, 1.25f, 2560.f, 1392.f);
        check(size, 1.5f, 800.f, 560.f);
        check(size, 1.f, 3840.f, 400.f);
    }

    // 1080p at 100%, Auto: all of 300% fits.
    const float base = PanelScale(WheelSize::Auto, 1.f, 1032.f);
    EXPECT_FLOAT_EQ(panel::FitScale(3.f * base, base, names, 1920.f, 1032.f), 3.f * base);
    // A 1366 px laptop at Large: 300% is cut down to what fits across, still well above 100%.
    const float large = PanelScale(WheelSize::Large, 1.f, 728.f);
    const float cut = panel::FitScale(3.f * large, large, names, 1366.f, 728.f);
    EXPECT_LT(cut, 3.f * large);
    EXPECT_GT(cut, 1.5f * large);
    // A short, wide screen: the height is what limits it.
    const float wide = panel::FitScale(3.f * 1.4f, 1.4f, names, 3840.f, 400.f);
    EXPECT_NEAR(bottom(wide), 200.f, 0.01f);
    // A screen too small for any growth keeps the size it had.
    EXPECT_FLOAT_EQ(panel::FitScale(9.f, 2.52f, names, 800.f, 560.f), 2.52f);
    // Below 100% the panel is smaller even there.
    EXPECT_FLOAT_EQ(panel::FitScale(1.26f, 2.52f, names, 800.f, 560.f), 1.26f);
}

TEST(Panel, SizeSliderIsSavedInAppearance)
{
    TempDir dir;
    const auto ini = dir / L"settings.ini";
    // No file, or no key: 100%.
    EXPECT_EQ(LoadPreferences(dir / L"missing.ini").panelSize, 100);
    WriteText(ini, "[Appearance]\r\nSize=large\r\nStyle=glass\r\n");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 100);

    auto p = LoadPreferences(ini);
    p.panelSize = 160;
    SavePreferences(p, ini);
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"PanelSize", -1), 160u);
    EXPECT_EQ(LoadPreferences(ini).panelSize, 160);
    // The tray's Size and Style are left alone, and saving them keeps the panel size.
    auto a = LoadAppearance(ini);
    EXPECT_EQ(a.size, WheelSize::Large);
    EXPECT_EQ(a.style, Style::Glass);
    a.size = WheelSize::Small;
    SaveAppearance(a, ini);
    EXPECT_EQ(LoadPreferences(ini).panelSize, 160);

    // A hand edit out of range or between steps is read as the nearest step.
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"155");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 160);
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"900");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 300);
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"20");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 50);
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"50");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 50);
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"big");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 100);
    platform::WriteIniValue(ini, L"Appearance", L"PanelSize", L"0");
    EXPECT_EQ(LoadPreferences(ini).panelSize, 100);
}

TEST(Panel, AutoIsReadableOn1440p)
{
    // 2560x1440 at 100% and 125%: names of about 24 px and a panel about 80 px tall (it was 17 and 57).
    for (const float dpi : { 1.f, 1.25f })
    {
        const float s = PanelScale(WheelSize::Auto, dpi, 1440.f);
        EXPECT_GE(panel::kTabFontDip * s, 22.f) << dpi;
        EXPECT_GE(panel::kHintFontDip * s, 19.f) << dpi;
        EXPECT_GE(panel::kSwitcherHeightDip * s, 75.f) << dpi;
        const auto fit = Fit(s, 2560.f);
        EXPECT_TRUE(fit.hint);
        EXPECT_FLOAT_EQ(fit.nameScale, 1.f);
        EXPECT_FLOAT_EQ(fit.pad, panel::kTabPadDip * s);   // nothing had to shrink
    }
    // 1080p at 100%: 18 px names.
    EXPECT_NEAR(panel::kTabFontDip * PanelScale(WheelSize::Auto, 1.f, 1080.f), 18.2f, 0.01f);
}

TEST(Panel, TheWindowHasRoomForTheShadowAndTheTallestPanel)
{
    const auto room = panel::RoomFor(1.4f, 1920.f);
    EXPECT_EQ(room.pad, 34.f);            // 24 DIPs
    EXPECT_EQ(room.maxContent, 1008.f);   // 720 DIPs
    EXPECT_EQ(room.width, 1076.f);
    EXPECT_EQ(room.height, 169.f);        // 72 DIPs, and the room above and below
    // On a narrow screen the panel gives way, the room for its shadow doesn't.
    const auto narrow = panel::RoomFor(1.4f, 640.f);
    EXPECT_EQ(narrow.pad, room.pad);
    EXPECT_LT(narrow.maxContent, 640.f);
    EXPECT_EQ(narrow.width, narrow.maxContent + 2.f * narrow.pad);
}

TEST(Panel, FitsA1366PixelScreen)
{
    // 1366x768 at 100%, every size: the whole switcher, hint and all, and the window fits on screen.
    for (const auto size : kSizes)
    {
        const float s = PanelScale(size, 1.f, 768.f);
        const auto fit = Fit(s, 1366.f);
        EXPECT_TRUE(fit.hint) << static_cast<int>(size);
        EXPECT_FLOAT_EQ(fit.nameScale, 1.f);
        EXPECT_LE(fit.width + 2.f * panel::kInsetDip * s, panel::MaxContentWidth(s, 1366.f));
        const float window = panel::MaxContentWidth(s, 1366.f) + 2.f * 24.f * s;   // Island's shadow room
        EXPECT_LE(window, 1366.f + 1.f);
    }
    // At 150% and Large the hint gives way before the tabs get any smaller.
    const float s = PanelScale(WheelSize::Large, 1.5f, 768.f);
    const auto fit = Fit(s, 1366.f);
    EXPECT_FALSE(fit.hint);
    EXPECT_FLOAT_EQ(fit.nameScale, 1.f);
    EXPECT_LE(fit.width, panel::MaxContentWidth(s, 1366.f) - 2.f * panel::kInsetDip * s + 0.01f);
}

TEST(Panel, NarrowScreenGivesUpGapsThenHintThenNames)
{
    const float s = 1.4f;
    const auto names = NameWidths(s);
    const float hint = HintWidth(s);
    const auto full = panel::FitSwitcher(names, hint, s, 100000.f);
    ASSERT_TRUE(full.hint);
    EXPECT_FLOAT_EQ(full.pad, panel::kTabPadDip * s);
    EXPECT_FLOAT_EQ(full.iconGap, panel::kIconGapDip * s);
    EXPECT_FLOAT_EQ(full.width, std::accumulate(full.tabs.begin(), full.tabs.end(), 0.f) + full.hintGap + hint + full.hintEnd);

    // A little too narrow: the gaps shrink, the hint and the names stay.
    const auto tighter = panel::FitSwitcher(names, hint, s, full.width - 20.f);
    EXPECT_TRUE(tighter.hint);
    EXPECT_FLOAT_EQ(tighter.nameScale, 1.f);
    EXPECT_LT(tighter.pad, full.pad);
    EXPECT_GE(tighter.pad, panel::kTabPadMinDip * s);
    EXPECT_NEAR(tighter.width, full.width - 20.f, 0.05f);

    // Narrower than the smallest gaps allow with the hint: the hint goes, the tabs get their room back.
    const float text = std::accumulate(names.begin(), names.end(), 0.f);
    const float bare = text + 4.f * (2.f * panel::kTabPadDip + panel::kIconDip + panel::kIconGapDip) * s;
    const auto noHint = panel::FitSwitcher(names, hint, s, bare);
    EXPECT_FALSE(noHint.hint);
    EXPECT_FLOAT_EQ(noHint.nameScale, 1.f);
    EXPECT_NEAR(noHint.pad, panel::kTabPadDip * s, 0.01f);
    EXPECT_NEAR(noHint.width, bare, 0.05f);

    // Narrower still: smallest gaps, and only then the names are shortened (with "...").
    const float least = text + 4.f * (2.f * panel::kTabPadMinDip + panel::kIconDip + panel::kIconGapMinDip) * s;
    const auto cut = panel::FitSwitcher(names, hint, s, least - 40.f);
    EXPECT_FALSE(cut.hint);
    EXPECT_FLOAT_EQ(cut.pad, panel::kTabPadMinDip * s);
    EXPECT_LT(cut.nameScale, 1.f);
    EXPECT_NEAR(cut.width, least - 40.f, 0.05f);
    for (size_t i = 0; i < names.size(); ++i)
        EXPECT_GT(cut.tabs[i], (2.f * panel::kTabPadMinDip + panel::kIconDip + panel::kIconGapMinDip) * s);

    // Whatever the room, down to the bare icons with the smallest gaps, the layout never overflows it.
    for (float available = full.width + 50.f; available >= least - text; available -= 37.f)
        EXPECT_LE(panel::FitSwitcher(names, hint, s, available).width, available + 0.05f) << available;
}

TEST(Panel, NoHintNoNames)
{
    const auto fit = panel::FitSwitcher({ 50.f, 60.f }, 0.f, 1.f, 1000.f);
    EXPECT_FALSE(fit.hint);
    EXPECT_FLOAT_EQ(fit.width, 2.f * (2.f * 12.f + 18.f + 7.f) + 110.f);
    EXPECT_FLOAT_EQ(panel::FitSwitcher({}, 0.f, 1.f, 1000.f).width, 0.f);
}

// ---- settings.ini [Appearance] without HideCursor ------------------------------------------------

TEST(Panel, ApproachEasesAndLands)
{
    // One time constant closes about 63% of the gap, whatever the frame rate.
    float v = 0.f;
    panel::Approach(v, 1.f, 60.f, 60.f, 0.002f);
    EXPECT_NEAR(v, 1.f - std::exp(-1.f), 1e-6f);
    float stepped = 0.f;
    for (int i = 0; i < 4; ++i)
        panel::Approach(stepped, 1.f, 15.f, 60.f, 0.002f);
    EXPECT_NEAR(stepped, v, 1e-5f) << "four 15 ms frames go as far as one 60 ms frame";
    // Downward too, and it lands exactly once within the snap distance (so the frame timer can stop).
    float h = 300.f;
    int frames = 0;
    while (h != 120.f && frames < 1000)
    {
        panel::Approach(h, 120.f, 16.f, 60.f, 0.3f);
        ++frames;
        EXPECT_GE(h, 120.f);
    }
    EXPECT_EQ(h, 120.f);
    EXPECT_LT(frames, 40);
    // Nothing moves in no time, and a value at its target stays there.
    float still = 5.f;
    panel::Approach(still, 9.f, 0.f, 60.f, 0.f);
    EXPECT_EQ(still, 5.f);
    panel::Approach(still, 5.f, 16.f, 60.f, 0.f);
    EXPECT_EQ(still, 5.f);
}

TEST(Panel, AppearanceHasNoHideCursorSetting)
{
    static_assert(!kHasHideCursor<Appearance>, "the pointer is never hidden over the wheel");
    TempDir dir;
    const auto ini = dir / L"settings.ini";

    // A file from an older version still has the key: it is ignored, and the next save removes it.
    WriteText(ini, "[Appearance]\r\nSize=large\r\nStyle=glass\r\nHideCursor=1\r\nTheme=dark\r\n");
    auto a = LoadAppearance(ini);
    EXPECT_EQ(a.size, WheelSize::Large);
    EXPECT_EQ(a.style, Style::Glass);
    a.size = WheelSize::Small;
    SaveAppearance(a, ini);
    EXPECT_EQ(platform::ReadIniNumber(ini, L"Appearance", L"HideCursor", -1), static_cast<unsigned>(-1));   // not there
    EXPECT_EQ(platform::ReadIniString(ini, L"Appearance", L"Theme", L"", 16), L"dark");   // the rest of the section is left alone
    const auto b = LoadAppearance(ini);
    EXPECT_EQ(b.size, WheelSize::Small);
    EXPECT_EQ(b.style, Style::Glass);

    // No file: Auto and Solid; the default too.
    const auto c = LoadAppearance(dir / L"missing.ini");
    EXPECT_EQ(c.size, WheelSize::Auto);
    EXPECT_EQ(c.style, Style::Solid);
    EXPECT_EQ(Appearance{}.size, WheelSize::Auto);
    // Saved choices are read as they were: Auto and Medium both.
    a.size = WheelSize::Auto;
    SaveAppearance(a, ini);
    EXPECT_EQ(LoadAppearance(ini).size, WheelSize::Auto);
    a.size = WheelSize::Medium;
    SaveAppearance(a, ini);
    EXPECT_EQ(LoadAppearance(ini).size, WheelSize::Medium);
    // A value it doesn't know: Auto.
    platform::WriteIniValue(ini, L"Appearance", L"Size", L"huge");
    EXPECT_EQ(LoadAppearance(ini).size, WheelSize::Auto);
}

// ---- The dragged item's picture over the wheel --------------------------------------------------
