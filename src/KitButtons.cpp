#include "KitButtons.h"

#include <utility>

namespace sd::kit
{
    int ButtonRow::At(const std::vector<Button>& buttons, D2D1_POINT_2F p)
    {
        for (size_t i = 0; i < buttons.size(); ++i)
        {
            const auto& r = buttons[i].rect;
            if (buttons[i].visible && p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom)
                return static_cast<int>(i);
        }
        return -1;
    }

    void ButtonRow::Draw(Painter& painter, const theme::EditorPalette& colors, const std::vector<Button>& buttons) const
    {
        for (size_t i = 0; i < buttons.size(); ++i)
        {
            const auto& b = buttons[i];
            const bool hot = static_cast<int>(i) == m_hot;
            const ControlState state{ b.enabled, hot, hot && static_cast<int>(i) == m_pressed, false };
            if (b.visible && b.flat)
                DrawIconButton(painter, colors, b.rect, b.icon, false, state);
            else if (b.visible)
                DrawButton(painter, colors, b.rect, b.text, b.icon, b.primary, state);
        }
    }

    bool ButtonRow::Move(const std::vector<Button>& buttons, D2D1_POINT_2F p)
    {
        const int hot = At(buttons, p);
        return std::exchange(m_hot, hot) != hot;
    }

    bool ButtonRow::Leave()
    {
        return std::exchange(m_hot, -1) >= 0;
    }

    bool ButtonRow::Cancel()
    {
        return std::exchange(m_pressed, -1) >= 0;
    }

    bool ButtonRow::Down(const std::vector<Button>& buttons, D2D1_POINT_2F p)
    {
        const int at = At(buttons, p);
        if (at >= 0 && buttons[static_cast<size_t>(at)].enabled)
            m_pressed = at;
        return at >= 0;
    }

    std::function<void()> ButtonRow::Up(const std::vector<Button>& buttons, D2D1_POINT_2F p)
    {
        const int pressed = std::exchange(m_pressed, -1);
        if (pressed >= 0 && At(buttons, p) == pressed && buttons[static_cast<size_t>(pressed)].enabled)
            return buttons[static_cast<size_t>(pressed)].action;
        return {};
    }
}
