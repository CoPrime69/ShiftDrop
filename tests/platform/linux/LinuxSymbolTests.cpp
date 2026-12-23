// Text is as bold as it should be, and every tool has a symbol to show (platform/linux/IconNames.h).
#include "TestUtil.h"
#include "Utf.h"
#include "mediaeditor/EditorApi.h"
#include "mediaeditor/EditorUi.h"
#include "photo/MarkText.h"
#include "photo/Render.h"
#include "platform/linux/IconNames.h"

#include <gtest/gtest.h>

using namespace sd;

namespace
{
    long Ink(int weight)
    {
        photo::TextStyle style;
        style.weight = weight;
        style.size = 32;
        const auto text = photo::LayOutText(L"The same words", style);
        canvas::Raster out;
        std::wstring error;
        EXPECT_TRUE(text && SUCCEEDED(photo::DrawToRaster(400, 80, [&](Painter& painter) {
            text->Draw(painter, {}, { 0.f, 0.f, 0.f, 1.f }, false);
            return S_OK;
        }, out, error, nullptr))) << Narrow(error);
        long ink = 0;
        for (size_t i = 3; i < out.px.size(); i += 4)
            ink += out.px[i];
        return ink;
    }
}

TEST(LinuxSymbols, BoldTextIsBolder)
{
    const long normal = Ink(400), semibold = Ink(600), bold = Ink(700);
    ASSERT_GT(normal, 0);
    EXPECT_GT(semibold, normal * 11 / 10);
    EXPECT_GT(bold, normal * 12 / 10);
}

TEST(LinuxSymbols, EveryToolHasOne)
{
    const auto drawn = [](wchar_t icon) { return linuxapp::IconName(icon) || !linuxapp::IconStrokes(icon).empty(); };
    test::TempDir dir;
    const test::Recipes recipes(dir);
    for (const auto& r : recipes.store.All())
        if (r.icon)
        {
            EXPECT_TRUE(drawn(r.icon)) << r.id << " has U+" << std::hex << static_cast<int>(r.icon);
        }
    using mediatools::EditorTool;
    for (const auto first : { EditorTool::TrimVideo, EditorTool::TrimAudio })
        for (const auto tool : mediatools::SiblingTools(first))
            EXPECT_TRUE(drawn(mediatools::ToolIcon(tool))) << mediatools::ToolAction(tool);
    namespace icon = mediatools::ui::icon;
    for (const wchar_t* symbol : { icon::Play, icon::Pause, icon::Back, icon::Forward, icon::ZoomIn, icon::ZoomOut, icon::Fit, icon::Delete, icon::Add, icon::Up, icon::Down,
                                   icon::Picture, icon::Warning, icon::Close, icon::Music })
        EXPECT_TRUE(drawn(*symbol)) << "U+" << std::hex << static_cast<int>(*symbol);
}
