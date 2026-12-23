#pragma once
#include "Features.h"
#include "Settings.h"
#include "SettingsPages.h"
#include "WheelContents.h"

#include <gtk/gtk.h>

#include <functional>
#include <memory>

namespace sd::linuxapp
{
    // The Settings window in GTK: Windows' pages, cards, order and words (SettingsPages.h), less what
    // Linux doesn't have yet, with the few that name Windows in Linux's words. Every choice applies at once.
    class SettingsWindow
    {
    public:
        struct State
        {
            Features features;
            Preferences preferences;
            Appearance appearance;
            bool startAtSignIn = false;
            bool fileManagerMenu = false;   // ShiftDrop is in the file manager's right-click menu
            bool shelf = false;             // the Float shelf is on
            std::vector<std::wstring> ocrLanguages;   // the text recognition languages; none without Tesseract
            int ocrChoice = 0;                        // 0 automatic, else 1 + the index in ocrLanguages
        };
        using FeaturesChange = std::function<void(const Features&)>;
        using PreferencesChange = std::function<void(const Preferences&)>;
        using Command = std::function<void(UINT id)>;   // what the tray menu also offers, by its ids (resource.h)

        SettingsWindow(GtkApplication* app, FeaturesChange onFeatures, PreferencesChange onPreferences, Command command);
        ~SettingsWindow();
        SettingsWindow(const SettingsWindow&) = delete;
        SettingsWindow& operator=(const SettingsWindow&) = delete;

        // Opens the window, or brings it to the front, on `page`.
        void Show(SettingsTree tree, State state, settings::Page page = settings::Page::General);

        // The Float shelf came or went, from wherever: an open window's switch shows it.
        void ShowShelf(bool on);

        // What an item is called on Linux, where the shared words name Windows.
        struct Words
        {
            std::wstring title, description;
        };
        static Words WordsOf(settings::Item item);
        static bool HasItem(settings::Item item);   // Linux has this setting

    private:
        struct Window;
        std::unique_ptr<Window> m;
    };
}
