// The Settings window in GTK (SettingsWindow.h): Windows' SettingsWindow.cpp, card for card.
#include "ocr/Ocr.h"
#include "platform/linux/app/SettingsWindow.h"
#include "platform/linux/app/FileManagerMenu.h"
#include "Accent.h"
#include "AppVersion.h"
#include "Brand.h"
#include "OutputPath.h"
#include "PanelLayout.h"
#include "Utf.h"
#include "resource.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <vector>

namespace sd::linuxapp
{
    using settings::Item;
    using settings::Page;

    namespace
    {
        // Windows' choices are its own terminals; here the desktop has one, or you name yours.
        constexpr const wchar_t* kTerminals[] = { L"Your desktop\u2019s", L"Custom command" };

        constexpr char kSourceUrl[] = "https://github.com/CoPrime69/ShiftDrop";

        // The pages Linux has: updates come with the system's own.
        constexpr Page kPages[] = { Page::General, Page::Appearance, Page::Wheel, Page::Output, Page::Advanced, Page::About };

        const char* PageIconName(Page page)
        {
            switch (page)
            {
            case Page::General: return "emblem-system-symbolic";
            case Page::Appearance: return "applications-graphics-symbolic";
            case Page::Wheel: return "view-app-grid-symbolic";
            case Page::Output: return "document-save-symbolic";
            case Page::Advanced: return "preferences-other-symbolic";
            default: return "help-about-symbolic";
            }
        }

        std::string N(std::wstring_view text) { return Narrow(text); }

        GtkWidget* Label(std::wstring_view text, const char* cssClass = nullptr, bool wrap = false)
        {
            GtkWidget* l = gtk_label_new(N(text).c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.f);
            if (wrap)
            {
                gtk_label_set_wrap(GTK_LABEL(l), TRUE);
                gtk_label_set_natural_wrap_mode(GTK_LABEL(l), GTK_NATURAL_WRAP_WORD);
            }
            if (cssClass)
                gtk_widget_add_css_class(l, cssClass);
            return l;
        }

        void Describe(GtkWidget* w, std::wstring_view label, std::wstring_view description = {})
        {
            gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, N(label).c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, N(description).c_str(), -1);
        }

        // Calls `run` on `signal`, for as long as the widget lives.
        void On(gpointer widget, const char* signal, std::function<void()> run)
        {
            g_signal_connect_data(widget, signal, G_CALLBACK(+[](gpointer, std::function<void()>* f) { (*f)(); }), new std::function<void()>(std::move(run)),
                                  [](gpointer f, GClosure*) { delete static_cast<std::function<void()>*>(f); }, GConnectFlags(0));
        }
        // The same for "notify::..." and others with one argument more.
        void OnNotify(gpointer widget, const char* signal, std::function<void()> run)
        {
            g_signal_connect_data(widget, signal, G_CALLBACK(+[](gpointer, gpointer, std::function<void()>* f) { (*f)(); }), new std::function<void()>(std::move(run)),
                                  [](gpointer f, GClosure*) { delete static_cast<std::function<void()>*>(f); }, GConnectFlags(0));
        }

        void Clear(GtkWidget* box)
        {
            while (GtkWidget* child = gtk_widget_get_first_child(box))
                gtk_box_remove(GTK_BOX(box), child);
        }
    }

    SettingsWindow::Words SettingsWindow::WordsOf(Item item)
    {
        switch (item)
        {
        case Item::StartWithWindows: return { L"Start at sign-in", L"Run " SD_NAME L" in the background when you sign in" };
        case Item::FloatShelf: return { settings::Find(item).title, L"A small window that keeps files until you drag them somewhere" };
        case Item::Theme: return { settings::Find(item).title, L"Light, dark, or follow the desktop" };
        case Item::Style: return { settings::Find(item).title, L"Glass lets the desktop show through the wheel" };
        case Item::WindowsAccent: return { L"Use my desktop’s accent colour", {} };
        case Item::ShellMenu: return { settings::Find(item).title, L"" SD_NAME L" in your file manager\u2019s right-click menu, on any file or folder. In GNOME Files it is under Scripts, or Ctrl+Alt+Space once Files has been closed and opened again." };
        case Item::Privacy: return { settings::Find(item).title, L"Your files never leave this PC. " SD_NAME L" never goes online: updates come with your system’s." };
        default:
        {
            const auto& e = settings::Find(item);
            return { e.title, e.description ? e.description : L"" };
        }
        }
    }

    bool SettingsWindow::HasItem(Item item)
    {
        switch (item)
        {
        case Item::OcrLanguage: return ocr::Available(nullptr);   // with Tesseract installed
        // Not on Linux yet, or not for it: browser drops, and updates, which the package manager does.
        case Item::BrowserDrops:
        case Item::UpdateMode: case Item::CheckUpdates: return false;
        default: return true;
        }
    }

    struct SettingsWindow::Window
    {
        GtkApplication* app;
        FeaturesChange onFeatures;
        PreferencesChange onPreferences;
        Command command;
        GtkWindow* window = nullptr;
        GtkWidget* nav = nullptr;
        GtkWidget* stack = nullptr;
        GtkWidget* find = nullptr;
        GtkWidget* results = nullptr;
        SettingsTree tree;
        State state;
        bool filling = false;          // the controls are being set, not used
        Ring section = Ring::Convert;
        std::wstring findAction;
        // Filled again when something they show changes.
        GtkWidget* accents = nullptr;
        GtkWidget* desktopAccent = nullptr;
        GtkWidget* shelfSwitch = nullptr;
        GtkWidget* terminalCommand = nullptr;
        GtkWidget* example = nullptr;
        GtkWidget* wheel = nullptr;
        std::vector<settings::Found> found;

        void ChangePreferences(const std::function<void(Preferences&)>& change)
        {
            if (filling)
                return;
            change(state.preferences);
            onPreferences(state.preferences);
        }
        void SetFeatures(const Features& features)
        {
            state.features = features;
            onFeatures(features);
            FillWheel();
        }

        // A card: the item's title and description, with its control at the end.
        GtkWidget* Card(Item item, GtkWidget* control, GtkWidget* below = nullptr) { return Card(WordsOf(item), control, below); }
        GtkWidget* Card(const Words& words, GtkWidget* control, GtkWidget* below = nullptr)
        {
            GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
            gtk_widget_add_css_class(card, "sd-setting");
            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
            GtkWidget* text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
            gtk_widget_set_hexpand(text, TRUE);
            gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(text), Label(words.title, "sd-setting-title", true));
            if (!words.description.empty())
                gtk_box_append(GTK_BOX(text), Label(words.description, "dim-label", true));
            gtk_box_append(GTK_BOX(row), text);
            if (control)
            {
                gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
                Describe(control, words.title, words.description);
                gtk_box_append(GTK_BOX(row), control);
            }
            gtk_box_append(GTK_BOX(card), row);
            if (below)
                gtk_box_append(GTK_BOX(card), below);
            return card;
        }

        // One of `labels`, side by side.
        GtkWidget* Segments(Item item, std::span<const wchar_t* const> labels, int chosen, std::function<void(int)> pick)
        {
            GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(box, "linked");
            GtkToggleButton* first = nullptr;
            for (int i = 0; i < static_cast<int>(labels.size()); ++i)
            {
                GtkWidget* b = gtk_toggle_button_new_with_label(N(labels[static_cast<size_t>(i)]).c_str());
                Describe(b, std::format(L"{}: {}", WordsOf(item).title, labels[static_cast<size_t>(i)]));
                if (first)
                    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(b), first);
                else
                    first = GTK_TOGGLE_BUTTON(b);
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), i == chosen);
                On(b, "toggled", [this, b, i, pick] {
                    if (!filling && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)))
                        pick(i);
                });
                gtk_box_append(GTK_BOX(box), b);
            }
            return box;
        }

        // A slider from `low` to `high` percent in steps of `step`, marked at both ends as on Windows.
        GtkWidget* Percent(Item item, int value, int low, int high, int step, std::function<void(int)> set)
        {
            GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, low, high, step);
            gtk_scale_set_digits(GTK_SCALE(scale), 0);
            gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
            gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
            gtk_scale_set_format_value_func(GTK_SCALE(scale), +[](GtkScale*, double v, gpointer) { return g_strdup_printf("%d%%", static_cast<int>(v)); },
                                            nullptr, nullptr);
            gtk_scale_add_mark(GTK_SCALE(scale), low, GTK_POS_BOTTOM, std::format("{}%", low).c_str());
            gtk_scale_add_mark(GTK_SCALE(scale), high, GTK_POS_BOTTOM, std::format("{}%", high).c_str());
            gtk_range_set_value(GTK_RANGE(scale), value);
            gtk_widget_set_size_request(scale, 240, -1);
            Describe(scale, WordsOf(item).title, WordsOf(item).description);
            On(scale, "value-changed", [this, scale, step, set] {
                const int v = static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(scale)) / step)) * step;
                if (!filling)
                    set(v);
            });
            return scale;
        }

        GtkWidget* Switch(bool on, std::function<void(bool)> set)
        {
            GtkWidget* s = gtk_switch_new();
            gtk_switch_set_active(GTK_SWITCH(s), on);
            OnNotify(s, "notify::active", [this, s, set] {
                if (!filling)
                    set(gtk_switch_get_active(GTK_SWITCH(s)));
            });
            return s;
        }

        GtkWidget* DropDown(const std::vector<std::wstring>& names, int chosen, std::function<void(int)> pick)
        {
            GtkStringList* list = gtk_string_list_new(nullptr);
            for (const auto& name : names)
                gtk_string_list_append(list, N(name).c_str());
            GtkWidget* d = gtk_drop_down_new(G_LIST_MODEL(list), nullptr);
            gtk_drop_down_set_selected(GTK_DROP_DOWN(d), static_cast<guint>(chosen));
            OnNotify(d, "notify::selected", [this, d, pick] {
                if (!filling)
                    pick(static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(d))));
            });
            return d;
        }

        GtkWidget* CommandButton(Item item, UINT id)
        {
            GtkWidget* b = gtk_button_new_with_label(N(settings::Options(item)[0]).c_str());
            On(b, "clicked", [this, id] { command(id); });
            return b;
        }

        // ---- The pages --------------------------------------------------------------------------------

        void FillPage(Page page, GtkWidget* box)
        {
            const auto add = [&](GtkWidget* w) { gtk_box_append(GTK_BOX(box), w); };
            switch (page)
            {
            case Page::General:
                add(Card(Item::StartWithWindows, Switch(state.startAtSignIn, [this](bool on) {
                    if (on != state.startAtSignIn)
                    {
                        state.startAtSignIn = on;
                        command(IDM_START_WITH_WINDOWS);
                    }
                })));
                if (!state.ocrLanguages.empty())
                {
                    std::vector<std::wstring> languages{ L"Automatic" };
                    languages.insert(languages.end(), state.ocrLanguages.begin(), state.ocrLanguages.end());
                    add(Card(Item::OcrLanguage, DropDown(languages, state.ocrChoice, [this](int i) {
                        state.ocrChoice = i;
                        command(IDM_OCR_BASE + static_cast<UINT>(i));
                    })));
                }
                add(Card(Item::FloatShelf, shelfSwitch = Switch(state.shelf, [this](bool on) {
                    if (on != state.shelf)
                        command(IDM_SHOW_SHELF);   // ShowShelf says when it is
                })));
                add(Label(settings::Find(Item::Terminal).group, "sd-setting-title"));
                add(Card(Item::Terminal, Segments(Item::Terminal, kTerminals, state.preferences.terminal == TerminalChoice::Custom ? 1 : 0, [this](int i) {
                    ChangePreferences([i](Preferences& p) { p.terminal = i ? TerminalChoice::Custom : TerminalChoice::WindowsTerminal; });
                    gtk_widget_set_visible(terminalCommand, i == 1);
                })));
                add(terminalCommand = TerminalCommand());
                break;
            case Page::Appearance:
                add(Card(Item::Theme, Segments(Item::Theme, settings::Options(Item::Theme), static_cast<int>(state.preferences.theme),
                                               [this](int i) { ChangePreferences([i](Preferences& p) { p.theme = static_cast<ThemeChoice>(i); }); })));
                add(Card(Item::Style, Segments(Item::Style, settings::Options(Item::Style), static_cast<int>(state.appearance.style),
                                               [this](int i) { command(IDM_STYLE_BASE + static_cast<UINT>(i)); })));
                add(Card(Item::Size, Segments(Item::Size, settings::Options(Item::Size), static_cast<int>(state.appearance.size),
                                              [this](int i) { command(IDM_SIZE_BASE + static_cast<UINT>(i)); })));
                add(Card(Item::PanelSize, Percent(Item::PanelSize, state.preferences.panelSize, panel::kSizeMinPercent, panel::kSizeMaxPercent,
                                                  panel::kSizeStepPercent, [this](int v) {
                                                      ChangePreferences([v](Preferences& p) { p.panelSize = panel::SizePercent(v); });
                                                  })));
                accents = gtk_flow_box_new();
                gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(accents), GTK_SELECTION_NONE);
                gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(accents), 12);
                add(Card(Item::Accent, nullptr, accents));
                desktopAccent = Switch(state.preferences.accent.choice == accent::Choice::Windows, [this](bool on) {
                    SetAccent([&](accent::Setting& a) { a.choice = on ? accent::Choice::Windows : accent::Choice::Tide; });
                });
                add(Card(Item::WindowsAccent, desktopAccent));
                FillAccents();
                break;
            case Page::Wheel:
                wheel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
                add(wheel);
                FillWheel();
                break;
            case Page::Output:
                add(Naming());
                break;
            case Page::Advanced:
                add(Card(Item::ShellMenu, Switch(state.fileManagerMenu, [this](bool on) {
                    if (on != state.fileManagerMenu)
                    {
                        state.fileManagerMenu = on;
                        command(IDM_SHELL_MENU);
                    }
                })));
                if (FileManagerMenu::HoldInstalled())
                    add(Card({ L"Hold a click in Files", L"In GNOME Files, hold the mouse button on a file " SD_NAME L" works with to open the wheel on it" },
                             Switch(FileManagerMenu::HoldOn(), [](bool on) { FileManagerMenu::SetHold(on); })));
                add(Card(Item::RecipesFolder, CommandButton(Item::RecipesFolder, IDM_OPEN_RECIPES)));
                add(Card(Item::LogsFolder, CommandButton(Item::LogsFolder, IDM_OPEN_LOGS)));
                break;
            default:
            {
                add(Card(Item::Version, Label(version::Display(), "dim-label")));
                GtkWidget* link = gtk_link_button_new_with_label(kSourceUrl, N(settings::Options(Item::SourceCode)[0]).c_str());
                add(Card(Item::SourceCode, link));
                add(Card(Item::Privacy, nullptr));
                break;
            }
            }
        }

        void SetAccent(const std::function<void(accent::Setting&)>& change)
        {
            ChangePreferences([&](Preferences& p) { change(p.accent); });
            FillAccents();
        }

        // A round swatch for each preset and each colour of your own, then "Custom…".
        void FillAccents()
        {
            while (GtkWidget* child = gtk_widget_get_first_child(accents))
                gtk_flow_box_remove(GTK_FLOW_BOX(accents), child);
            const auto& a = state.preferences.accent;
            GtkToggleButton* group = nullptr;
            const auto swatch = [&](const std::wstring& name, uint32_t rgb, bool chosen, std::function<void(accent::Setting&)> pick) {
                GtkWidget* b = gtk_toggle_button_new();
                gtk_widget_add_css_class(b, "flat");
                gtk_widget_add_css_class(b, "sd-swatch");
                GtkWidget* dot = gtk_drawing_area_new();
                gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(dot), 28);
                gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(dot), 28);
                struct Look
                {
                    uint32_t rgb;
                    bool chosen;
                };
                gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(dot), [](GtkDrawingArea* area, cairo_t* cr, int w, int h, gpointer data) {
                    const auto& look = *static_cast<Look*>(data);
                    const double r = std::min(w, h) / 2.0;
                    cairo_set_source_rgb(cr, (look.rgb >> 16 & 0xFF) / 255.0, (look.rgb >> 8 & 0xFF) / 255.0, (look.rgb & 0xFF) / 255.0);
                    cairo_arc(cr, w / 2.0, h / 2.0, look.chosen ? r - 5 : r - 2, 0, 2 * G_PI);
                    cairo_fill(cr);
                    if (look.chosen)
                    {
                        GdkRGBA ring;
                        gtk_widget_get_color(GTK_WIDGET(area), &ring);
                        gdk_cairo_set_source_rgba(cr, &ring);
                        cairo_set_line_width(cr, 2);
                        cairo_arc(cr, w / 2.0, h / 2.0, r - 1.5, 0, 2 * G_PI);
                        cairo_stroke(cr);
                    }
                }, new Look{ rgb, chosen }, [](gpointer data) { delete static_cast<Look*>(data); });
                gtk_button_set_child(GTK_BUTTON(b), dot);
                gtk_widget_set_tooltip_text(b, N(name).c_str());
                Describe(b, name);
                if (group)
                    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(b), group);
                else
                    group = GTK_TOGGLE_BUTTON(b);
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), chosen);
                On(b, "clicked", [this, pick] { Later([this, pick] { SetAccent(pick); }); });
                gtk_flow_box_append(GTK_FLOW_BOX(accents), b);
            };
            for (int i = 0; i < accent::kPresetCount; ++i)
            {
                const auto choice = static_cast<accent::Choice>(i);
                swatch(accent::Name(choice), accent::Preset(choice).fill, a.choice == choice, [choice](accent::Setting& s) { s.choice = choice; });
            }
            for (size_t i = 0; i < a.customs.size(); ++i)
                swatch(L"Custom colour " + accent::ToHex(a.customs[i]), a.customs[i], a.choice == accent::Choice::Custom && a.custom == a.customs[i],
                       [i](accent::Setting& s) { s = accent::ChooseCustom(s, i); });
            GtkWidget* more = gtk_button_new_with_label(N(settings::Options(Item::Accent)[0]).c_str());
            gtk_widget_set_valign(more, GTK_ALIGN_CENTER);
            Describe(more, L"Add a colour of your own…", L"Opens the colour picker. Each colour you add gets its own swatch.");
            On(more, "clicked", [this] { PickColour(); });
            gtk_flow_box_append(GTK_FLOW_BOX(accents), more);
            if (a.choice == accent::Choice::Custom)
            {
                GtkWidget* remove = gtk_button_new_with_label(N(settings::Options(Item::Accent)[1]).c_str());
                gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
                On(remove, "clicked", [this] {
                    Later([this] {
                        SetAccent([](accent::Setting& s) {
                            if (const auto it = std::find(s.customs.begin(), s.customs.end(), s.custom); it != s.customs.end())
                                s = accent::DeleteCustom(s, static_cast<size_t>(it - s.customs.begin()), false);
                        });
                    });
                });
                gtk_flow_box_append(GTK_FLOW_BOX(accents), remove);
            }
            filling = true;
            gtk_switch_set_active(GTK_SWITCH(desktopAccent), a.choice == accent::Choice::Windows);
            filling = false;
        }

        void PickColour()
        {
            GtkColorDialog* dialog = gtk_color_dialog_new();
            gtk_color_dialog_set_with_alpha(dialog, FALSE);
            const uint32_t rgb = accent::Current().fill;
            const GdkRGBA from{ static_cast<float>(rgb >> 16 & 0xFF) / 255.f, static_cast<float>(rgb >> 8 & 0xFF) / 255.f, static_cast<float>(rgb & 0xFF) / 255.f, 1.f };
            g_object_ref(window);
            gtk_color_dialog_choose_rgba(dialog, window, &from, nullptr, [](GObject* source, GAsyncResult* result, gpointer data) {
                auto* self = static_cast<Window*>(data);
                GdkRGBA* picked = gtk_color_dialog_choose_rgba_finish(GTK_COLOR_DIALOG(source), result, nullptr);
                if (picked && self->window)
                {
                    const auto byte = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
                    const uint32_t rgb = byte(picked->red) << 16 | byte(picked->green) << 8 | byte(picked->blue);
                    self->SetAccent([rgb](accent::Setting& s) { s = accent::AddCustom(s, rgb); });
                }
                if (picked)
                    gdk_rgba_free(picked);
            }, this);
            g_object_unref(window);
            g_object_unref(dialog);
        }

        GtkWidget* TerminalCommand()
        {
            GtkWidget* entry = gtk_entry_new();
            gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "ptyxis --new-window -d {folder}");
            gtk_editable_set_text(GTK_EDITABLE(entry), N(state.preferences.terminalCommand).c_str());
            gtk_editable_set_width_chars(GTK_EDITABLE(entry), 32);
            // When it is done being typed, not at every letter.
            const auto save = [this, entry] {
                if (const auto text = Widen(gtk_editable_get_text(GTK_EDITABLE(entry))); text != state.preferences.terminalCommand)
                    ChangePreferences([&](Preferences& p) { p.terminalCommand = text; });
            };
            On(entry, "activate", save);
            GtkEventController* focus = gtk_event_controller_focus_new();
            On(focus, "leave", save);
            gtk_widget_add_controller(entry, focus);
            GtkWidget* card = Card(Item::TerminalCommand, entry);
            gtk_widget_set_visible(card, state.preferences.terminal == TerminalChoice::Custom);
            return card;
        }

        // ---- Output -------------------------------------------------------------------------------------

        static std::wstring NamingText(OutputNaming naming)
        {
            return naming == OutputNaming::Subfolder ? std::wstring(L"" SD_NAME L" folder") : OutputName(naming, L"photo", L"converted", 1, L".jpg");
        }

        void FillExample()
        {
            const auto naming = state.preferences.naming;
            const auto out = OutputName(naming, L"photo", L"converted", 1, L".jpg");
            gtk_label_set_text(GTK_LABEL(example), N(naming == OutputNaming::Subfolder ? std::format(L"photo.jpg  →  {}/{}", kOutputSubfolder, out)
                                                                                       : std::format(L"photo.jpg  →  {}", out)).c_str());
        }

        GtkWidget* Naming()
        {
            GtkWidget* choices = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            GtkCheckButton* first = nullptr;
            for (const auto naming : { OutputNaming::Parentheses, OutputNaming::Dash, OutputNaming::Underscore, OutputNaming::Subfolder })
            {
                std::wstring text = NamingText(naming);
                if (naming == OutputNaming::Parentheses)
                    text += L"  ·  Default";
                if (naming == OutputNaming::Subfolder)
                    text += L"  ·  Copies go in a " SD_NAME L" folder next to the original";
                GtkWidget* b = gtk_check_button_new_with_label(N(text).c_str());
                if (first)
                    gtk_check_button_set_group(GTK_CHECK_BUTTON(b), first);
                else
                    first = GTK_CHECK_BUTTON(b);
                gtk_check_button_set_active(GTK_CHECK_BUTTON(b), state.preferences.naming == naming);
                On(b, "toggled", [this, b, naming] {
                    if (filling || !gtk_check_button_get_active(GTK_CHECK_BUTTON(b)))
                        return;
                    ChangePreferences([naming](Preferences& p) { p.naming = naming; });
                    FillExample();
                });
                gtk_box_append(GTK_BOX(choices), b);
            }
            GtkWidget* live = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
            gtk_widget_add_css_class(live, "sd-example");
            example = Label(L"", "sd-setting-title", true);
            gtk_box_append(GTK_BOX(live), example);
            gtk_box_append(GTK_BOX(live), Label(L"Live example", "dim-label"));
            FillExample();
            GtkWidget* all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
            gtk_box_append(GTK_BOX(all), choices);
            gtk_box_append(GTK_BOX(all), live);
            return Card(Item::OutputNaming, nullptr, all);
        }

        // ---- Wheel: a tab per section, a card per kind of file, a chip per slice ----------------------------

        void FillWheel()
        {
            if (!wheel)
                return;
            Clear(wheel);
            filling = true;
            GtkWidget* tabs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(tabs, "linked");
            GtkToggleButton* first = nullptr;
            for (const auto& s : tree.sections)
            {
                GtkWidget* b = gtk_toggle_button_new_with_label(N(s.title).c_str());
                if (first)
                    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(b), first);
                else
                    first = GTK_TOGGLE_BUTTON(b);
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), s.ring == section);
                On(b, "toggled", [this, b, ring = s.ring] {
                    if (filling || !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)))
                        return;
                    section = ring;
                    Later([this] { FillWheel(); });
                });
                gtk_box_append(GTK_BOX(tabs), b);
            }
            gtk_box_append(GTK_BOX(wheel), tabs);

            if (const auto* s = tree.Find(section))
            {
                const bool on = state.features.SectionOn(section);
                GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
                GtkWidget* summary = Label(contents::Summary(state.features, *s), nullptr, true);
                gtk_widget_set_hexpand(summary, TRUE);
                gtk_box_append(GTK_BOX(line), summary);
                const auto options = settings::Options(Item::WheelContents);
                GtkWidget* toggle = gtk_button_new_with_label(N(options[on ? 1 : 2]).c_str());
                gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
                const bool last = on && !contents::CanTurnOff(state.features, section);
                gtk_widget_set_sensitive(toggle, !last);
                if (last)
                    gtk_widget_set_tooltip_text(toggle, "At least one section stays on, or the wheel would have nothing to show");
                On(toggle, "clicked", [this, on] { Later([this, on] { SetFeatures(contents::WithSection(state.features, section, !on)); }); });
                gtk_box_append(GTK_BOX(line), toggle);
                GtkWidget* reset = gtk_button_new_with_label(N(options[3]).c_str());
                gtk_widget_set_valign(reset, GTK_ALIGN_CENTER);
                Describe(reset, options[3], L"Turns the section and every action in it on");
                On(reset, "clicked", [this] {
                    Later([this] {
                        if (const auto* s = tree.Find(section))
                            SetFeatures(contents::Reset(state.features, *s));
                    });
                });
                gtk_box_append(GTK_BOX(line), reset);
                gtk_box_append(GTK_BOX(wheel), line);

                for (const auto& group : s->groups)
                {
                    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
                    gtk_widget_add_css_class(card, "sd-setting");
                    GtkWidget* head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
                    GtkWidget* title = Label(group.title, "sd-setting-title");
                    gtk_widget_set_hexpand(title, TRUE);
                    gtk_box_append(GTK_BOX(head), title);
                    gtk_box_append(GTK_BOX(head), Label(contents::CountText(contents::CountOn(state.features, group)), "dim-label"));
                    gtk_box_append(GTK_BOX(card), head);
                    GtkWidget* chips = gtk_flow_box_new();
                    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(chips), GTK_SELECTION_NONE);
                    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(chips), 12);
                    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(chips), 6);
                    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(chips), 6);
                    for (const auto& slice : group.slices)
                    {
                        GtkWidget* chip = gtk_toggle_button_new_with_label(N(slice.label).c_str());
                        gtk_widget_add_css_class(chip, "sd-chip");
                        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chip), contents::SliceOn(state.features, slice.id));
                        gtk_widget_set_sensitive(chip, on);
                        gtk_widget_set_tooltip_text(chip, N(slice.detail).c_str());
                        Describe(chip, slice.label, slice.detail);
                        On(chip, "toggled", [this, chip, id = slice.id] {
                            if (filling)
                                return;
                            const bool lit = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chip));
                            Later([this, id, lit] { SetFeatures(contents::WithSlice(state.features, id, lit)); });
                        });
                        gtk_flow_box_append(GTK_FLOW_BOX(chips), chip);
                    }
                    gtk_box_append(GTK_BOX(card), chips);
                    gtk_box_append(GTK_BOX(wheel), card);
                }
            }
            filling = false;
        }

        // ---- Find a setting -------------------------------------------------------------------------------

        void FindNow()
        {
            const auto query = Widen(gtk_editable_get_text(GTK_EDITABLE(find)));
            Clear(results);
            found.clear();
            if (query.empty())
            {
                GoTo(Selected());
                return;
            }
            for (auto& f : settings::SearchAll(query, tree))
                if (HasItem(f.item))
                    found.push_back(std::move(f));
            if (found.empty())
                gtk_box_append(GTK_BOX(results), Label(std::format(L"No setting matches “{}”.", query), "dim-label", true));
            for (size_t i = 0; i < found.size() && i < 30; ++i)
            {
                GtkWidget* b = gtk_button_new_with_label(N(found[i].where).c_str());
                gtk_widget_add_css_class(b, "flat");
                gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(b))), 0.f);
                On(b, "clicked", [this, to = found[i]] { Later([this, to] { Open(to); }); });
                gtk_box_append(GTK_BOX(results), b);
            }
            gtk_stack_set_visible_child_name(GTK_STACK(stack), "found");
        }

        void Open(const settings::Found& to)
        {
            if (to.page == Page::Wheel && to.section >= 0)
            {
                section = static_cast<Ring>(to.section);
                FillWheel();
            }
            gtk_editable_set_text(GTK_EDITABLE(find), "");
            GoTo(to.page);
        }

        // ---- The window ---------------------------------------------------------------------------------

        // After the click that asked for it is over: it may take its own button away.
        void Later(std::function<void()> run)
        {
            struct Call
            {
                Window* self;
                std::function<void()> run;
            };
            g_idle_add_full(G_PRIORITY_HIGH_IDLE, [](gpointer data) -> gboolean {
                auto& call = *static_cast<Call*>(data);
                if (call.self->window)
                    call.run();
                return G_SOURCE_REMOVE;
            }, new Call{ this, std::move(run) }, [](gpointer data) { delete static_cast<Call*>(data); });
        }

        Page Selected() const
        {
            GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(nav));
            const int i = row ? gtk_list_box_row_get_index(row) : 0;
            return kPages[static_cast<size_t>(std::clamp(i, 0, static_cast<int>(std::size(kPages)) - 1))];
        }

        void GoTo(Page page)
        {
            for (int i = 0; i < static_cast<int>(std::size(kPages)); ++i)
                if (kPages[i] == page)
                    gtk_list_box_select_row(GTK_LIST_BOX(nav), gtk_list_box_get_row_at_index(GTK_LIST_BOX(nav), i));
            gtk_stack_set_visible_child_name(GTK_STACK(stack), N(settings::PageTitle(page)).c_str());
        }

        void Create()
        {
            window = GTK_WINDOW(gtk_application_window_new(app));
            gtk_window_set_title(window, N(L"" SD_NAME L" Settings").c_str());
            gtk_window_set_default_size(window, 880, 640);
            GtkWidget* split = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

            GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
            gtk_widget_add_css_class(side, "sd-side");
            gtk_widget_set_size_request(side, 220, -1);
            find = gtk_search_entry_new();
            gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(find), "Find a setting");
            Describe(find, L"Find a setting");
            On(find, "search-changed", [this] { FindNow(); });
            On(find, "activate", [this] {
                if (!found.empty())
                    Later([this, to = found.front()] { Open(to); });
            });
            gtk_box_append(GTK_BOX(side), find);
            nav = gtk_list_box_new();
            gtk_widget_add_css_class(nav, "navigation-sidebar");
            for (const Page page : kPages)
            {
                GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
                gtk_box_append(GTK_BOX(row), gtk_image_new_from_icon_name(PageIconName(page)));
                gtk_box_append(GTK_BOX(row), Label(settings::PageTitle(page)));
                gtk_list_box_append(GTK_LIST_BOX(nav), row);
            }
            gtk_box_append(GTK_BOX(side), nav);
            gtk_box_append(GTK_BOX(split), side);
            gtk_box_append(GTK_BOX(split), gtk_separator_new(GTK_ORIENTATION_VERTICAL));

            stack = gtk_stack_new();
            gtk_widget_set_hexpand(stack, TRUE);
            const auto page = [this](const char* name, std::wstring_view title, const std::function<void(GtkWidget*)>& fill) {
                GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
                gtk_widget_add_css_class(box, "sd-page");
                gtk_box_append(GTK_BOX(box), Label(title, "title-2"));
                fill(box);
                GtkWidget* scroll = gtk_scrolled_window_new();
                gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
                gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
                gtk_stack_add_named(GTK_STACK(stack), scroll, name);
            };
            for (const Page p : kPages)
                page(N(settings::PageTitle(p)).c_str(), settings::PageTitle(p), [&](GtkWidget* box) { FillPage(p, box); });
            page("found", L"Find a setting", [this](GtkWidget* box) {
                results = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
                gtk_box_append(GTK_BOX(box), results);
            });
            gtk_box_append(GTK_BOX(split), stack);
            gtk_window_set_child(window, split);
            g_signal_connect(nav, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow*, Window* self) {
                                 gtk_editable_set_text(GTK_EDITABLE(self->find), "");
                                 self->GoTo(self->Selected());
                             }), this);
            g_signal_connect(window, "destroy", G_CALLBACK(+[](GtkWindow*, Window* self) { self->Forget(); }), this);
        }

        void Forget()
        {
            window = nullptr;
            nav = stack = find = results = accents = desktopAccent = terminalCommand = example = wheel = nullptr;
        }
    };

    SettingsWindow::SettingsWindow(GtkApplication* app, FeaturesChange onFeatures, PreferencesChange onPreferences, Command command) : m(std::make_unique<Window>())
    {
        m->app = app;
        m->onFeatures = std::move(onFeatures);
        m->onPreferences = std::move(onPreferences);
        m->command = std::move(command);
    }

    SettingsWindow::~SettingsWindow()
    {
        if (m->window)
            gtk_window_destroy(m->window);
    }

    void SettingsWindow::Show(SettingsTree tree, State state, Page page)
    {
        if (!m->window)
        {
            m->tree = std::move(tree);
            m->state = std::move(state);
            if (!m->tree.sections.empty() && !m->tree.Find(m->section))
                m->section = m->tree.sections.front().ring;
            m->Create();
            m->GoTo(page);
        }
        gtk_window_present(m->window);
    }

    void SettingsWindow::ShowShelf(bool on)
    {
        m->state.shelf = on;
        if (!m->window || !m->shelfSwitch)
            return;
        m->filling = true;
        gtk_switch_set_active(GTK_SWITCH(m->shelfSwitch), on);
        m->filling = false;
    }
}
