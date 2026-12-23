#pragma once
#include "Settings.h"
#include "shelf/ShelfCore.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

typedef struct _GtkApplication GtkApplication;

namespace sd::linuxapp
{
    // The Float shelf's window (what it holds and does is ShelfCore's). Wayland lets no app say where its
    // window goes or keep it above the others, so here it is a small window with no frame: it opens where
    // the desktop puts it, is moved by its header, and never pins to the screen's edge or folds. While it
    // is open it is found like any window; closed, the tray, Settings or the next file bring it back.
    class Shelf final : public ShelfCore
    {
    public:
        struct Needs
        {
            std::function<void(const std::wstring& path)> open;                    // in its default app
            std::function<void(const std::vector<std::wstring>& files)> reveal;    // in the file manager
            std::function<void()> switched;                                        // on or off, by itself too
        };
        Shelf(GtkApplication* app, std::wstring storePath, Needs needs);
        ~Shelf();

        // Loads the saved shelf, and opens it if it was on and has something on it.
        void Start(const Appearance& appearance, bool dark);
        void SetAppearance(const Appearance& appearance, bool dark);
        // In front, on if it was off: the app icon's menu, "shiftdrop --shelf".
        void Present();

    private:
        bool Ready() const override;
        Painter& Paint() override;
        void Refresh() override;
        void Appear() override;
        void Leave() override;
        void Animate() override;
        void StayOnTop() override;
        void Post(std::function<void()> run) override;
        FileLook LookAt(const std::wstring& path, unsigned px, std::stop_token stop) const override;
        bool IsGone(const std::wstring& path) const override;
        void Open(const std::vector<std::wstring>& files) override;
        void ShowInFolder(const std::vector<std::wstring>& files) override;
        void DragOut(const std::vector<std::wstring>&) override {}   // GTK does the dragging (JobPanel.cpp)
        bool ToClipboard(const std::vector<std::wstring>& files) override;
        void PictureToClipboard(const std::wstring& file) override;

        struct Window;
        friend struct Window;
        std::unique_ptr<Window> m;
        std::shared_ptr<bool> m_living = std::make_shared<bool>(true);   // what the worker posted checks it
    };
}
