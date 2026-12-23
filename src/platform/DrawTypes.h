#pragma once
// The plain drawing types shared code names: a colour, a point, a size, a rectangle. As WinTypes.h: on
// Windows these are Direct2D's own, so nothing changes there; elsewhere the same members under the same
// names, and no stand-in for anything Direct2D does.
#ifdef _WIN32
#include <d2d1.h>
#else
struct D2D1_COLOR_F
{
    float r, g, b, a;
};
struct D2D1_POINT_2F
{
    float x, y;
};
struct D2D1_SIZE_F
{
    float width, height;
};
struct D2D1_RECT_F
{
    float left, top, right, bottom;
};
#endif
