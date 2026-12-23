#pragma once
#include "Painter.h"
#include "pdf/PageMarks.h"
#include "photo/Annotations.h"
#include "photo/TextBox.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// A mark's text, laid out by the platform: DirectWrite on Windows (platform/win/MarkText.cpp). The same
// layout is drawn, measured, gives typing its lines and caret positions, and a PDF its glyphs.
namespace sd::photo
{
    inline constexpr float kNoLimit = 100000.f;   // a layout width or height that never binds

    struct TextStyle
    {
        const wchar_t* family = L"Segoe UI";
        int weight = 400;
        bool italic = false, underline = false;
        double size = 16;
        float width = kNoLimit, height = kNoLimit;   // the box it is laid out in
        bool wrap = false;                           // words longer than the box break where they must
        Align align = Align::Left;
        bool middle = false;                         // centred down the box, else from its top
    };

    // The glyphs of a text at the places they are drawn, for writing the text into a PDF (MarksToPdf.h).
    struct FontFile
    {
        std::string key;      // the same face, the same key
        std::string bytes;    // the whole file
        uint32_t index = 0;   // the face in it
    };
    struct TextGlyphs
    {
        struct Run
        {
            std::shared_ptr<void> face;                          // the platform's; the same one for the same face
            bool (*read)(void* face, FontFile& out) = nullptr;   // false: its file can't be had
            pdf::MarkGlyphs glyphs;
        };
        std::vector<Run> runs;
        std::vector<RectD> lines;   // underlines and strike-throughs
    };

    class LaidOutText
    {
    public:
        virtual ~LaidOutText() = default;
        virtual SizeD Size() const = 0;            // the widest line, trailing spaces included, and all lines
        virtual void SetWidth(float width) = 0;    // of the box its lines line up in
        virtual TextLayoutInfo Describe() const = 0;
        // With its box's top left at `at`; `clipped`: only what is inside the box.
        virtual void Draw(Painter& painter, PointD at, const D2D1_COLOR_F& ink, bool clipped) const = 0;
        virtual TextGlyphs Glyphs(PointD at) const = 0;
    };
    // Null when it can't be.
    std::unique_ptr<LaidOutText> LayOutText(const std::wstring& text, const TextStyle& style);

    // The font families installed on this PC, sorted, by the names the platform finds them by. Made once.
    const std::vector<std::wstring>& SystemFontFamilies();
    // The family a text in `family` is really drawn in, by its name in that list: another, where there is no
    // such font (Segoe UI, which marks start in, is Windows').
    std::wstring FontInUse(const std::wstring& family);
}
