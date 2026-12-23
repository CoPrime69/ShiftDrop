#pragma once
#include "FileMove.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

typedef struct _GtkApplication GtkApplication;

namespace sd::linuxapp
{
    // File actions › Rename in GTK: Windows' RenameWindow, control for control, with the same words
    // (rename/RenamePattern.h). The pattern stays from one time to the next, and Rename stays off until
    // every name works, so nothing is renamed halfway or replaced.
    class RenameWindow
    {
    public:
        using Confirm = std::function<void(std::vector<Rename> renames)>;

        explicit RenameWindow(GtkApplication* app);
        ~RenameWindow();
        RenameWindow(const RenameWindow&) = delete;
        RenameWindow& operator=(const RenameWindow&) = delete;

        // Opens on `files`, in place of what it showed.
        void Show(std::vector<std::wstring> files, Confirm onConfirm);

    private:
        struct State;
        std::unique_ptr<State> m;
    };
}
