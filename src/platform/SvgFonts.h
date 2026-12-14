#pragma once

// The fonts SVG text is drawn with (formats/Svg.cpp). lunasvg draws text only with fonts it has been
// given, and ours (vcpkg's default) does not scan the fonts folder. The usual families and the CSS
// generic ones' fallbacks are added the first time an SVG with text is drawn: a few files read once,
// not hundreds parsed.
namespace sd::platform
{
    // Adds them to lunasvg. formats/Svg.cpp calls it once.
    void AddSvgFonts();
}
