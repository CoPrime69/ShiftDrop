#pragma once
#include "KitDrawing.h"

#include <functional>
#include <string>
#include <vector>

// The push buttons of an editor's window: drawn with the kit, and what the mouse does to them. The
// window says where they are (`rect`), and gives the mouse to a ButtonRow before it looks at it itself.
namespace sd::kit
{
    struct Button
    {
        std::wstring text;
        wchar_t icon = 0;          // a glyph of the icon font, drawn before the text
        bool primary = false;
        bool enabled = true;
        D2D1_RECT_F rect{};        // DIPs, set by the window's layout
        std::function<void()> action;
        bool visible = true;       // hidden buttons are neither drawn nor clicked
        bool flat = false;         // an icon alone with no box, like the tool bar's undo and redo (DrawIconButton)
    };

    class ButtonRow
    {
    public:
        // The button under a point, or -1.
        static int At(const std::vector<Button>& buttons, D2D1_POINT_2F p);
        void Draw(Painter& painter, const theme::EditorPalette& colors, const std::vector<Button>& buttons) const;

        // Each is true when the buttons now look different.
        bool Move(const std::vector<Button>& buttons, D2D1_POINT_2F p);
        bool Leave();
        bool Cancel();   // the mouse was taken away while one was held down

        bool Held() const { return m_pressed >= 0; }
        // True when a button is there, so the press is not the window's; Held() if it can be clicked.
        bool Down(const std::vector<Button>& buttons, D2D1_POINT_2F p);
        // Lets go of the one held down: what it does, when the mouse is still on it. That may close the
        // window: call it last.
        std::function<void()> Up(const std::vector<Button>& buttons, D2D1_POINT_2F p);

    private:
        int m_hot = -1, m_pressed = -1;
    };
}
