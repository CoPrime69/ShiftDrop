#pragma once
#include "Settings.h"
#include "WheelModel.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

typedef struct _GtkApplication GtkApplication;

namespace sd::linuxapp
{
    // The wheel on the files it is given, in a window with no frame: pick a slice with the pointer or the
    // arrow keys, scroll for the other sections; Esc, the centre or another window closes it. The desktop
    // places it, as Wayland lets no app say where: at the mouse with the GNOME Shell extension
    // (packaging/linux/gnome-shell), else in the middle of the screen as a rule.
    class WheelWindow
    {
    public:
        using Run = std::function<void(std::vector<std::wstring> files, std::wstring actionId)>;

        WheelWindow(GtkApplication* app, std::vector<WheelRing> rings, wheel::WheelModel::Provider provider, Run run);
        ~WheelWindow();
        WheelWindow(const WheelWindow&) = delete;
        WheelWindow& operator=(const WheelWindow&) = delete;

        // Opens on `files`, in place of the files it was open on. `held`: they are still under the mouse, in
        // another window, and may be dragged onto a slice.
        void Open(std::vector<std::wstring> files, const Appearance& appearance, bool dark, bool held = false);
        // Opens for files that are being dragged, which it learns from the drag once it is over the wheel.
        // With none, it closes again.
        void OpenForDrag(const Appearance& appearance, bool dark);
        void NextSection();   // while they are: the drag has the mouse wheel and the keys
        bool IsOpen() const;

    private:
        struct State;
        void Show(const Appearance& appearance, bool dark);   // a new window, on what the wheel has
        std::unique_ptr<State> m;
    };
}
