#pragma once
#include <cstddef>
#include <functional>
#include <string>

namespace sd
{
    // What the app's logic (AppCore.h) tells the top panel: a job's progress and what came of it. Each
    // platform's panel is one of these (Windows': Island.h).
    class TopPanel
    {
    public:
        enum class Outcome { Success, Partial, Failure };

        // Convert-and-carry: what a finished job's result offers. Each is optional; the code behind them
        // lives with the Float shelf (src/shelf/Carry.h). A result with any of them has its buttons at
        // its end, left to right: Open, Show in folder, Float, Copy, and × (put the panel away).
        struct ResultActions
        {
            std::function<void()> drag;              // the result was dragged: drag the outputs out (modal)
            std::function<void()> open;              // the Open button: the file itself in its default app
            std::function<void()> reveal;            // the Show in folder button (a click on the result does it too)
            std::function<std::wstring()> toShelf;   // the Float button; returns the line shown afterwards
            std::function<std::wstring()> copy;      // the Copy button; returns the line shown afterwards
            size_t files;                            // how many outputs they carry ("drag the files out"); 0 in ResultActions{}
            bool Any() const { return drag || open || reveal || toShelf || copy; }
        };

        virtual void HideSwitcher() = 0;   // the wheel closed and nothing was dropped
        // "Converting 4 files…". With `onCancel`, the panel shows a × that calls it (once).
        virtual void ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel = {}) = 0;
        // Files finished so far; a fraction moves the bar within the current file (video, audio).
        virtual void SetProgress(double done) = 0;
        // With `actions`, the result can be dragged out and has Float and Copy buttons.
        virtual void ShowResult(Outcome outcome, const std::wstring& title, const std::wstring& subtitle, ResultActions actions = {}) = 0;

    protected:
        ~TopPanel() = default;
    };
}
