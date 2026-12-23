#pragma once
#include "PanelDrawing.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

// A job's panel without a window: its progress, then what came of it, what the mouse is on, and how far
// each of its animations is. The window tells it where the pointer is and how much time went by, and
// draws it. It behaves as Windows' top panel does with a job (Island.h), but floats where the desktop
// puts it, so it fades in rather than hanging from the screen's edge.
namespace sd::panel
{
    class PanelModel
    {
    public:
        // `painter` measures the texts, and is what Draw draws with.
        explicit PanelModel(Painter& painter) : m_painter(painter) {}

        struct Look
        {
            theme::Palette palette{};
            Style style = Style::Solid;
            float scale = 1.f;          // pixels per DIP (Scale())
            float workWidth = 1920.f;   // the screen's, in pixels
            bool motion = true;         // false: no animations
        };
        // For the next job: what is shown keeps its look.
        void SetLook(const Look& look);

        float Width() const { return m_room.width; }     // of the window it is drawn in
        float Height() const { return m_room.height; }
        D2D1_RECT_F Pill() const;                         // the panel itself in that, at its full size

        void ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel);
        void SetProgress(double done);
        void ShowResult(TopPanel::Outcome outcome, const std::wstring& title, const std::wstring& subtitle, TopPanel::ResultActions actions);
        void Retract();

        // The pointer, in the window's pixels; nullopt once it left.
        void PointerAt(std::optional<D2D1_POINT_2F> at);
        // A click there: cancels the job, runs the button, shows the result's files, or puts the panel away.
        void Click(D2D1_POINT_2F at);
        // The result's files can be dragged out from there. While they are, the result stays.
        bool CanDragFrom(D2D1_POINT_2F at) const;
        void Dragging(bool on);                           // false: let go, and the panel goes

        // `ms` went by. False once nothing moves or waits any more.
        bool Tick(float ms);
        bool Hidden() const { return m_view == View::Hidden; }
        bool Leaving() const { return m_leaving; }
        View Shown() const { return m_view; }
        float Opacity() const;                            // of the whole panel
        void Draw();
        std::wstring Spoken() const;                      // for screen readers

    private:
        PanelState State() const;
        void Present(View view);
        int ButtonAt(D2D1_POINT_2F at) const;
        void Run(size_t button);

        Painter& m_painter;
        Look m_look;
        Room m_room;
        std::vector<WheelRing> m_rings;   // none: the sections are the wheel's here

        View m_view = View::Hidden;
        std::wstring m_title, m_subtitle;
        size_t m_total = 0;
        double m_done = 0.0;
        std::function<void()> m_onCancel;
        bool m_cancelled = false, m_overCancel = false;
        TopPanel::Outcome m_outcome = TopPanel::Outcome::Success;
        TopPanel::ResultActions m_actions{};
        std::vector<Button> m_buttons;
        bool m_buttonDone[5]{};
        int m_overButton = -1;
        bool m_over = false, m_dragging = false;
        Spots m_spots;                    // as last drawn

        float m_w = 0.f, m_h = 0.f;       // the pill's size, easing toward its content's
        float m_bar = 0.f, m_spin = 0.f, m_contentT = 1.f;
        float m_openT = 0.f, m_leaveT = 0.f;
        float m_shownMs = 0.f;            // a result, since it came or the mouse left it
        bool m_leaving = false;
    };
}
