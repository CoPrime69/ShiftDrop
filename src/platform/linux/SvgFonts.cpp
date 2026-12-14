// The Linux side of platform/SvgFonts.h: fontconfig picks the file for each family, so the Windows
// names SVG files use (Arial, Times New Roman...) get the system's stand-ins (Liberation, DejaVu...),
// as every other Linux program draws them. Some builds of lunasvg (Fedora's, through plutovg) also scan
// the font folders themselves, but only under each font's own name; others (vcpkg's) don't scan.
#include "platform/SvgFonts.h"

#include <fontconfig/fontconfig.h>
#include <lunasvg/lunasvg.h>

namespace sd::platform
{
    void AddSvgFonts()
    {
        FcConfig* config = FcInitLoadConfigAndFonts();
        if (!config)
            return;
        // The CSS generic families, and the families Windows adds (platform/win/SvgFonts.cpp).
        static const char* const families[] = {
            "sans-serif", "serif", "monospace", "cursive", "fantasy",
            "Arial", "Helvetica", "Times New Roman", "Courier New", "Segoe UI", "Verdana", "Georgia", "Calibri", "Comic Sans MS", "Impact",
        };
        for (const char* family : families)
            for (int style = 0; style < 4; ++style)
            {
                const bool bold = style == 1 || style == 3, italic = style >= 2;
                FcPattern* pattern = FcPatternCreate();
                if (!pattern)
                    continue;
                FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8*>(family));
                FcPatternAddInteger(pattern, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
                FcPatternAddInteger(pattern, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
                FcConfigSubstitute(config, pattern, FcMatchPattern);
                FcDefaultSubstitute(pattern);
                FcResult result = FcResultNoMatch;
                if (FcPattern* match = FcFontMatch(config, pattern, &result))
                {
                    // lunasvg takes a file's first face only, so a face further into a collection
                    // (.ttc) is left out rather than registered as the wrong weight or style.
                    FcChar8* file = nullptr;
                    int index = 0;
                    FcPatternGetInteger(match, FC_INDEX, 0, &index);
                    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file && index == 0)
                        lunasvg_add_font_face_from_file(family, bold, italic, reinterpret_cast<const char*>(file));
                    FcPatternDestroy(match);
                }
                FcPatternDestroy(pattern);
            }
        FcConfigDestroy(config);
    }
}
