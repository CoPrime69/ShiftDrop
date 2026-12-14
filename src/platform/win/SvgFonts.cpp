// The Win32 side of platform/SvgFonts.h: the usual families from the Windows fonts folder.
#include "Utf.h"
#include "platform/SvgFonts.h"

#include <windows.h>

#include <lunasvg/lunasvg.h>

#include <string>

namespace sd::platform
{
    void AddSvgFonts()
    {
        wchar_t windows[MAX_PATH] = {};
        if (!GetWindowsDirectoryW(windows, MAX_PATH))
            return;
        const std::string fonts = Narrow(windows) + "\\Fonts\\";
        struct Face
        {
            const char* family;
            const char* regular;
            const char* bold;
            const char* italic;
            const char* boldItalic;
        };
        static const Face faces[] = {
            { "Arial", "arial.ttf", "arialbd.ttf", "ariali.ttf", "arialbi.ttf" },          // sans-serif
            { "Times New Roman", "times.ttf", "timesbd.ttf", "timesi.ttf", "timesbi.ttf" }, // serif
            { "Courier New", "cour.ttf", "courbd.ttf", "couri.ttf", "courbi.ttf" },         // monospace
            { "Segoe UI", "segoeui.ttf", "segoeuib.ttf", "segoeuii.ttf", "segoeuiz.ttf" },
            { "Verdana", "verdana.ttf", "verdanab.ttf", "verdanai.ttf", "verdanaz.ttf" },
            { "Georgia", "georgia.ttf", "georgiab.ttf", "georgiai.ttf", "georgiaz.ttf" },
            { "Calibri", "calibri.ttf", "calibrib.ttf", "calibrii.ttf", "calibriz.ttf" },
            { "Comic Sans MS", "comic.ttf", "comicbd.ttf", "comici.ttf", "comicz.ttf" },      // cursive
            { "Impact", "impact.ttf", nullptr, nullptr, nullptr },                            // fantasy
        };
        for (const auto& f : faces)
        {
            const char* files[] = { f.regular, f.bold, f.italic, f.boldItalic };
            for (int i = 0; i < 4; ++i)
                if (files[i])
                    lunasvg_add_font_face_from_file(f.family, i == 1 || i == 3, i >= 2, (fonts + files[i]).c_str());
        }
    }
}
