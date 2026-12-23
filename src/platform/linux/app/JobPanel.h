#pragma once
#include "Settings.h"
#include "TopPanel.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

typedef struct _GtkApplication GtkApplication;

namespace sd::linuxapp
{
    // A job's progress and result, as Windows' top panel shows them (PanelDrawing.h), in a small window
    // with no frame that takes the wheel's place. Wayland lets no app keep a window at the screen's edge or
    // above the others, so when another window is picked it is out of sight: the app then says the rest
    // in notifications (InSight). Any key puts it away, as it can't keep the keyboard from coming to it.
    class JobPanel
    {
    public:
        // `missed`: the result it was given never came into sight, and it has closed again.
        JobPanel(GtkApplication* app, std::function<void()> missed);
        ~JobPanel();
        JobPanel(const JobPanel&) = delete;
        JobPanel& operator=(const JobPanel&) = delete;

        // Opens on a job, in place of the one it showed.
        void ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel, const Appearance& appearance, int panelSize, bool dark);
        void SetProgress(double done);
        // `files` are what can be dragged out of it, when `actions` has a drag.
        void ShowResult(TopPanel::Outcome outcome, const std::wstring& title, const std::wstring& subtitle, TopPanel::ResultActions actions,
                        std::vector<std::wstring> files, const Appearance& appearance, int panelSize, bool dark);
        void Close();
        // It is open and the window being used, or about to be: whoever is at the computer sees it.
        bool InSight() const;

    private:
        struct State;
        std::unique_ptr<State> m;
    };
}
