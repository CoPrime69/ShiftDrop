// The Linux app (App.h): the app's logic (AppCore.h), with the wheel, the tray, the windows, the
// desktop's portals and notifications around it, in a GtkApplication.
#include "platform/linux/app/App.h"
#include "Accent.h"
#include "AppCore.h"
#include "Ask.h"
#include "AppVersion.h"
#include "Brand.h"
#include "HistoryStore.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "Log.h"
#include "Settings.h"
#include "TrayMenu.h"
#include "Utf.h"
#include "platform/Ini.h"
#include "platform/linux/app/Background.h"
#include "platform/linux/app/Carry.h"
#include "platform/linux/app/CommandLine.h"
#include "platform/linux/app/FileManager.h"
#include "platform/linux/app/FileManagerMenu.h"
#include "platform/linux/app/HistoryWindow.h"
#include "platform/linux/app/JobPanel.h"
#include "platform/linux/app/PictureEditorWindow.h"
#include "platform/linux/app/Notifications.h"
#include "platform/linux/app/QuestionWindow.h"
#include "platform/linux/app/RenameWindow.h"
#include "platform/linux/app/SettingsWindow.h"
#include "platform/linux/app/ShelfWindow.h"
#include "platform/linux/app/StatusNotifier.h"
#include "platform/linux/app/Style.h"
#include "platform/linux/app/Terminal.h"
#include "platform/linux/app/WheelWindow.h"
#include "platform/linux/DesktopSettings.h"
#include "ocr/Ocr.h"
#include "platform/linux/ClipboardWriter.h"
#include "platform/linux/Pdfium.h"
#include "platform/linux/Tesseract.h"
#include "platform/linux/app/InspectorWindow.h"
#include "inspect/InspectModule.h"
#include "resource.h"

#include <gtk/gtk.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace sd::linuxapp
{
    namespace
    {
        // How long a tray host has to take the icon before the app shows its own window instead.
        constexpr guint kTrayWaitMs = 3000;
        // A job that takes longer than this says so while it runs, unless its panel is in sight.
        constexpr guint kProgressWaitMs = 1500;
        // The job's notification: its progress, then what came of it in the same place.
        constexpr char kJobNotice[] = "job";
        // Text that is read and waits for a click, and that click's action.
        constexpr char kTextNotice[] = "text", kCopyTextAction[] = "copy-text";
        // How long the desktop has to say that it doesn't take what was put on the clipboard.
        constexpr guint kClipboardAnswerMs = 250;

        // The tray menu's platform words (TrayWords): Linux has no Shift-drag, and starts at sign-in.
        TrayWords LinuxWords()
        {
            TrayWords words;
            words.hint = L"" SD_NAME L": open files with it from your file manager";
            words.startup = L"Start at sign-in";
            return words;
        }

        // [Startup] StartWithWindows, as on Windows (startup::Choice): on until it is turned off.
        bool StartChoice()
        {
            return platform::ReadIniNumber(SettingsPath(), L"Startup", L"StartWithWindows", 1) != 0;
        }

        void SaveStartChoice(bool on)
        {
            platform::WriteIniValue(SettingsPath(), L"Startup", L"StartWithWindows", on ? L"1" : L"0");
        }

        // Where recipes are, as main.cpp's RecipesFolder() says on Windows.
        std::wstring RecipesFolder()
        {
            return log::AppDataFolder() + L"/recipes";
        }

        // This program, for the autostart entry: as on Windows, the copy that is running.
        std::string ThisProgram()
        {
            gchar* self = g_file_read_link("/proc/self/exe", nullptr);
            std::string out = self ? self : "shiftdrop";
            g_free(self);
            return out;
        }

        // Opens a file or folder in its default app, as ShellExecute's "open" does.
        void OpenInDefaultApp(const std::wstring& path)
        {
            gchar* uri = g_filename_to_uri(Narrow(path).c_str(), nullptr, nullptr);
            if (!uri)
                return;
            g_app_info_launch_default_for_uri_async(
                uri, nullptr, nullptr,
                [](GObject*, GAsyncResult* result, gpointer data) {
                    const std::unique_ptr<gchar, decltype(&g_free)> uri(static_cast<gchar*>(data), &g_free);
                    GError* error = nullptr;
                    if (!g_app_info_launch_default_for_uri_finish(result, &error))
                    {
                        log::Warn(L"open {}: {}", Widen(uri.get()), Widen(error ? error->message : "failed"));
                        g_clear_error(&error);
                    }
                },
                uri);
        }
    }

    class App : private AppCore, private TopPanel
    {
    public:
        App() : m_app(gtk_application_new(kAppId, GApplicationFlags(G_APPLICATION_HANDLES_COMMAND_LINE | G_APPLICATION_SEND_ENVIRONMENT))) {}
        ~App() { g_object_unref(m_app); }

        int Run(int argc, char** argv)
        {
            g_signal_connect_swapped(m_app, "startup", G_CALLBACK(+[](App* self) { self->Startup(); }), this);
            g_signal_connect_swapped(m_app, "shutdown", G_CALLBACK(+[](App* self) { self->Shutdown(); }), this);
            g_signal_connect(m_app, "command-line", G_CALLBACK(+[](GApplication*, GApplicationCommandLine* line, App* self) {
                                 return self->OnCommandLine(line);
                             }),
                             this);
            return g_application_run(G_APPLICATION(m_app), argc, argv);
        }

    private:
        // The first copy only, before its command line.
        void Startup()
        {
            log::Init();
            AddActions();
        }

        // The first copy, at its first command line that isn't --quit: everything it keeps while it runs.
        void Begin(bool autostart)
        {
            log::Info(L"" SD_NAME L" {} starting (pid {}{}, Linux)", version::Display(), getpid(), autostart ? L", at sign-in" : L"");
            // Running with no window open: the tray, or the desktop's background apps, reach it.
            g_application_hold(G_APPLICATION(m_app));
            m_held = m_begun = true;
            m_appearance = LoadAppearance();
            m_settings = LoadSettings();
            m_preferences = LoadPreferences();
            SetOutputNaming(m_preferences.naming);
            m_recipes.Load(m_registry, RecipesFolder());
            m_codecs = std::make_shared<const ImageCodecs>();
            log::Info(L"codecs: {}", m_codecs->Summary());
            if (!pdf::InstallPdfium())
                log::Info(L"pdf: no PDFium in this build; pages aren't drawn");
            ocr::InstallTesseract();
            ocr::LoadLanguageChoice();
            InstallClipboard([this](const std::string& text) { return CopyFromWorker(text); });
            // The Inspect slice's window (inspect/InspectModule.h).
            inspect::SetWindowOpener(+[](HWND, const std::vector<std::wstring>& files, std::shared_ptr<const FfmpegEngine> ffmpeg) {
                OpenInspector(files, std::move(ffmpeg));
            });
            InstallEditors(m_app, [this] { return m_dark; });

            std::wstring dbError;
            m_history = HistoryStore::Open(log::AppDataFolder() + L"/history.db", dbError);
            if (!m_history)
                log::Error(L"history: {} (conversions still work, but without history or undo)", dbError);
            m_media = std::make_shared<const FfmpegEngine>(FfmpegEngine::Locate());
            if (m_media->Available())
                log::Info(L"media: ffmpeg at {}", m_media->Path());
            else
                log::Warn(L"media: no ffmpeg in engines/ next to the program; video and audio slices are disabled");
            m_runner = std::make_unique<PipelineRunner>(m_codecs, m_history.get(), m_media);
            m_runner->RecoverInterrupted();
            StartWorkers();
            m_features = LoadFeatures();
            MakeWheel();
            m_jobPanel = std::make_unique<JobPanel>(m_app, [this] { Say(m_result, kJobNotice); });
            m_settingsWindow = std::make_unique<SettingsWindow>(
                m_app, [this](const Features& f) { ChangeFeatures(f); }, [this](const Preferences& p) { ChangePreferences(p); },
                [this](UINT id) { OnCommand(id); });   // what the tray menu also offers: done in one place
            m_renameWindow = std::make_unique<RenameWindow>(m_app);
            m_historyWindow = std::make_unique<HistoryWindow>(m_app, m_history.get(), [this](const auto& paths) { Reveal(paths); });
            // Jobs' questions (an archive's password...) are shown on this thread, in GTK.
            ask::InstallUi(QuestionWindows(m_app));

            GDBusConnection* bus = g_application_get_dbus_connection(G_APPLICATION(m_app));
            // The portals learn which app this is before anything uses them: the first use ties the
            // connection to an app (DesktopSettings.h), and reading the accent below is one.
            if (bus)
                platform::RegisterWithPortal(bus, kAppId);
            // The accent every window draws with (Settings > Accent colour, or the desktop's), and the
            // desktop's light or dark preference.
            accent::Set(accent::Load(SettingsPath()));
            RefreshStyle();
            m_shelf = std::make_unique<Shelf>(m_app, log::AppDataFolder() + L"/shelf.json",
                                              Shelf::Needs{ [](const std::wstring& path) { OpenInDefaultApp(path); }, [this](const auto& files) { Reveal(files); },
                                                            [this] {
                                                                RefreshTray();
                                                                m_settingsWindow->ShowShelf(m_shelf && m_shelf->IsOn());
                                                            } });
            // Its Recent conversions are History's latest outputs (read on the shelf's worker).
            if (m_history)
                m_shelf->SetRecentSource([history = m_history.get()](size_t limit) { return history->RecentOutputs(static_cast<int>(limit)); });
            m_shelf->Start(m_appearance, m_dark);
            if (!bus)
            {
                log::Warn(L"no session bus: no tray, no notifications, no start at sign-in");
                return;
            }
            m_tray = std::make_unique<StatusNotifier>(bus, TrayIconSpec{ Widen(kAppId), SD_NAME, Widen(kAppId), SD_NAME },
                                                      [this](UINT id) { OnCommand(id); }, [this] { OnCommand(IDM_HISTORY); });
            RefreshTray();
            if (auto menu = FileManagerMenu::OfThisUser(); menu.On())
                menu.Add(ThisProgram());   // the program may have moved since
            m_background = std::make_unique<Background>(bus, kAppId);
            ApplyStartChoice();
        }

        void Shutdown()
        {
            if (m_progressWait)
                g_source_remove(std::exchange(m_progressWait, 0));
            if (m_begun)
                ask::UninstallUi();   // a question still open closes as Cancel
            // Stops and joins every lane, as Windows' app does: a running ffmpeg is killed, and what was
            // being written is deleted.
            m_lanes.reset();
            if (m_begun)
                log::Info(L"exit");
            m_tray.reset();
            m_background.reset();
            m_wheel.reset();
            m_jobPanel.reset();
            m_shelf.reset();   // its worker reads the history
            m_settingsWindow.reset();
            m_renameWindow.reset();
            g_clear_object(&m_lastFolder);
            m_historyWindow.reset();
            if (m_home)
            {
                gtk_window_destroy(m_home);
                g_object_unref(m_home);
                m_home = nullptr;
            }
            m_runner.reset();
            m_history.reset();
        }

        // The job queues, and how they reach this thread: through the app's own loop.
        void StartWorkers()
        {
            m_lanes = std::make_unique<JobLanes>(JobQueue::PoolThreads());
            m_posts.progress = [this](uint64_t token, int64_t permille) {
                struct Progress
                {
                    App* app;
                    uint64_t token;
                    int64_t permille;
                };
                // At the results' priority: a batch's last progress never comes after its result.
                g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                    const auto& p = *static_cast<Progress*>(data);
                    if (p.token == p.app->m_islandBatch && p.app->m_jobPanel)
                        p.app->SetProgress(static_cast<double>(p.permille) / 1000.0);
                    return G_SOURCE_REMOVE;
                }, new Progress{ this, token, permille }, [](gpointer data) { delete static_cast<Progress*>(data); });
            };
            m_posts.done = [this](std::unique_ptr<BatchResult> done) {
                struct Done
                {
                    App* app;
                    std::unique_ptr<BatchResult> batch;
                };
                g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                    auto& done = *static_cast<Done*>(data);
                    done.app->m_shownHere = false;
                    if (done.app->m_lanes)   // not shutting down
                        done.app->OnBatchDone(std::move(done.batch));
                    return G_SOURCE_REMOVE;
                }, new Done{ this, std::move(done) }, [](gpointer data) { delete static_cast<Done*>(data); });
            };
            // The H.264 encoder test runs now, on the media thread, not at the first video.
            if (m_media->Available())
                m_lanes->For(JobLane::Media).Submit([media = m_media](std::stop_token) { media->H264(); });
        }

        bool PrefersDark() const
        {
            if (m_preferences.theme != ThemeChoice::System)
                return m_preferences.theme == ThemeChoice::Dark;
            GDBusConnection* bus = g_application_get_dbus_connection(G_APPLICATION(m_app));
            return bus && platform::PortalPrefersDark(bus).value_or(false);
        }
        void RefreshStyle()
        {
            m_dark = PrefersDark();
            ApplyStyle(gdk_display_get_default(), accent::Current(), m_dark);
            RefreshEditors();
            if (m_shelf)
                m_shelf->SetAppearance(m_appearance, m_dark);
        }

        void MakeWheel()
        {
            m_wheel = std::make_unique<WheelWindow>(
                m_app, BuildRings(), [this](const std::vector<std::wstring>& files, int ring) { return ContentFor(files, SectionAt(ring)); },
                [this](std::vector<std::wstring> files, std::wstring action) {
                    m_fromWheel = true;   // what comes of it shows where the wheel was
                    HandleDrop(std::move(files), std::move(action));
                });
        }

        // ---- Settings: each choice applies at once ------------------------------------------------------

        void ShowSettings()
        {
            m_ocrLanguages = ocr::ListLanguages(IDM_OCR_LAST - IDM_OCR_BASE);
            m_settingsWindow->Show(BuildSettingsTree(), { m_features, m_preferences, m_appearance, StartChoice(), FileManagerMenu::OfThisUser().On(), m_shelf->IsOn(), m_ocrLanguages.names, m_ocrLanguages.chosen });
        }
        void ChangeFeatures(const Features& features)
        {
            const bool sectionsChanged = features.sections != m_features.sections;
            m_features = features;
            SaveFeatures(m_features);
            if (sectionsChanged)
                MakeWheel();
        }
        void ChangePreferences(const Preferences& preferences)
        {
            m_preferences = preferences;
            SavePreferences(m_preferences);
            SetOutputNaming(m_preferences.naming);
            accent::Set(m_preferences.accent);
            RefreshStyle();
        }

        // Leaves out what isn't there. False, and says so, when nothing is.
        bool AnyThere(std::vector<std::wstring>& files)
        {
            std::erase_if(files, [](const std::wstring& f) {
                const bool gone = !PathExists(f);
                if (gone)
                    log::Warn(L"opened with {}, which is not there", f);
                return gone;
            });
            if (files.empty())
                Say({ SD_NAME, L"The file could not be found." });
            return !files.empty();
        }

        // The wheel on these files, if any is there.
        void OpenWheel(std::vector<std::wstring> files, bool held = false)
        {
            if (!AnyThere(files))
                return;
            RefreshStyle();   // the theme or the accent may have changed since the last one
            m_wheel->Open(std::move(files), m_appearance, m_dark, held);
        }

        void OpenForDrag()
        {
            if (!m_begun)
                return;
            RefreshStyle();
            m_wheel->OpenForDrag(m_appearance, m_dark);
        }

        // ---- What AppCore asks of this app -----------------------------------------------------------

        TopPanel& Panel() override { return *this; }
        HWND Window() const override { return nullptr; }
        void PostRunDrop() override
        {
            g_idle_add_once([](gpointer data) { static_cast<App*>(data)->RunPendingDrop(); }, this);
        }
        void SetTip(const std::wstring& tip) override
        {
            if (m_tray)
                m_tray->SetTooltip(tip);
        }
        std::wstring IdleTip() const override { return SD_NAME; }
        void Notify(const toast::Content& content, const std::wstring&, const std::wstring&, bool) override
        {
            // In place of the shorter one ShowResult just sent for the same job, or beside a later job's.
            Say(content, m_shownHere ? kJobNotice : nullptr);
        }
        void HistoryChanged() override { m_historyWindow->Refresh(); }
        TopPanel::ResultActions CarryActions(const std::vector<std::wstring>& outputs) override
        {
            m_carried = outputs;   // JobPanel.cpp drags them: GTK has no drag that a function can do
            return m_shelf->CarryActions(outputs);
        }
        // The desktop's own folder picker, through its portal. It answers later; what asked waits here, as it
        // does for Windows' modal one, with the app's loop running.
        bool PickFolder(size_t itemCount, std::wstring& folder, std::wstring_view verb) override
        {
            if (m_picking)
                return false;   // one at a time
            struct Picking
            {
                GMainLoop* loop = g_main_loop_new(nullptr, FALSE);
                GFile* picked = nullptr;
            } picking;
            GtkFileDialog* dialog = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dialog, Narrow(itemCount == 1 ? std::format(L"{} 1 item to", verb) : std::format(L"{} {} items to", verb, itemCount)).c_str());
            gtk_file_dialog_set_accept_label(dialog, Narrow(std::format(L"{} here", verb)).c_str());
            if (m_lastFolder)
                gtk_file_dialog_set_initial_folder(dialog, m_lastFolder);
            m_picking = g_cancellable_new();
            gtk_file_dialog_select_folder(dialog, nullptr, m_picking, [](GObject* source, GAsyncResult* result, gpointer data) {
                auto& p = *static_cast<Picking*>(data);
                GError* error = nullptr;
                p.picked = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, &error);
                if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                    log::Warn(L"folder picker: {}", Widen(error->message));
                g_clear_error(&error);
                g_main_loop_quit(p.loop);
            }, &picking);
            g_main_loop_run(picking.loop);
            g_main_loop_unref(picking.loop);
            g_object_unref(dialog);
            g_clear_object(&m_picking);
            if (!picking.picked)
                return false;
            gchar* path = g_file_get_path(picking.picked);
            folder = path ? Widen(path) : std::wstring();   // none: a place that isn't in the file system
            g_free(path);
            g_set_object(&m_lastFolder, picking.picked);
            g_object_unref(picking.picked);
            return !folder.empty();
        }
        // As Windows' RunInstantFileAction, in Linux's words.
        FileActionResult RunInstant(std::string_view action, const std::vector<std::wstring>& files) override
        {
            FileActionResult r;
            if (files.empty())
                return r;
            const auto count = files.size() == 1 ? FileName(files[0]) : std::format(L"{} files", files.size());
            if (action == "file.copy")
            {
                r.ok = CopyFiles(gdk_display_get_default(), files);
                r.message = r.ok ? std::format(L"Copied {}. Paste in your file manager.", count) : L"Could not open the clipboard.";
            }
            else if (action == "file.copy_path")
            {
                std::wstring text;
                for (const auto& f : files)
                    text += (text.empty() ? L"" : L"\n") + f;
                gdk_clipboard_set_text(gdk_display_get_clipboard(gdk_display_get_default()), Narrow(text).c_str());
                r.ok = true;
                r.message = std::format(L"Copied the path of {}.", count);
            }
            else if (action == "file.float")
                r = m_shelf->Float(files);
            else if (action == "file.terminal")
            {
                const auto folder = IsFolder(files[0]) ? files[0] : std::filesystem::path(files[0]).parent_path().wstring();
                r.ok = OpenTerminal(m_preferences.terminal, m_preferences.terminalCommand, folder);
                r.message = r.ok ? std::format(L"Opened a terminal in {}.", folder) : L"Could not start a terminal.";
            }
            else
                r.message = L"Unknown file action.";
            log::Info(L"file action {}: {}", Widen(action), r.message);
            return r;
        }
        void AskNewNames(std::vector<std::wstring> files, std::function<void(std::vector<Rename>)> done) override
        {
            m_renameWindow->Show(std::move(files), [this, done = std::move(done)](std::vector<Rename> renames) {
                m_fromWheel = true;   // what comes of it shows in the panel
                done(std::move(renames));
            });
        }

        // ---- The top panel: in the wheel's place (JobPanel.h), or as a notification once that is out of sight -----

        void HideSwitcher() override {}
        void ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel) override
        {
            m_progressTitle = title;
            m_cancelJob = std::move(onCancel);
            if (m_progressWait)
                g_source_remove(m_progressWait);
            if (std::exchange(m_fromWheel, false) || m_jobPanel->InSight())
                m_jobPanel->ShowProgress(title, total, m_cancelJob ? std::function<void()>([this] { CancelJob(); }) : nullptr, m_appearance, m_preferences.panelSize, m_dark);
            m_progressWait = g_timeout_add(kProgressWaitMs, [](gpointer data) -> gboolean {
                auto* self = static_cast<App*>(data);
                if (self->m_jobPanel->InSight())
                    return G_SOURCE_CONTINUE;   // until it isn't
                self->m_progressWait = 0;
                GNotification* n = g_notification_new(Narrow(self->m_progressTitle + L"\u2026").c_str());
                if (self->m_cancelJob)
                    g_notification_add_button(n, "Cancel", "app.cancel");
                g_application_send_notification(G_APPLICATION(self->m_app), kJobNotice, n);
                g_object_unref(n);
                return G_SOURCE_REMOVE;
            }, this);
        }
        void SetProgress(double done) override { m_jobPanel->SetProgress(done); }
        void ShowResult(Outcome outcome, const std::wstring& title, const std::wstring& subtitle, ResultActions actions) override
        {
            if (m_progressWait)
                g_source_remove(std::exchange(m_progressWait, 0));
            m_cancelJob = {};
            const auto outputs = actions.files ? m_carried : std::vector<std::wstring>();
            m_result = { title, subtitle, outputs };
            if (std::exchange(m_textRefused, false))
            {
                // Read, but not on the clipboard yet: a click on this notification lets the app come to the front.
                m_fromWheel = false;
                m_shownHere = true;
                m_jobPanel->Close();
                g_application_withdraw_notification(G_APPLICATION(m_app), kJobNotice);
                const std::string copy = std::string("app.") + kCopyTextAction;
                GNotification* n = MakeNotification({ "Text ready to copy", "Another window was in front when it was read. Press Copy to put it on the clipboard.", copy, {}, { { "Copy", copy, {} } } });
                g_application_send_notification(G_APPLICATION(m_app), kTextNotice, n);
                g_object_unref(n);
                return;
            }
            m_result.failed = outcome == Outcome::Failure;
            m_shownHere = !(std::exchange(m_fromWheel, false) || m_jobPanel->InSight());
            if (m_shownHere)
            {
                m_jobPanel->Close();
                Say(m_result, kJobNotice);
                return;
            }
            g_application_withdraw_notification(G_APPLICATION(m_app), kJobNotice);   // its progress, from before
            m_jobPanel->ShowResult(outcome, title, subtitle, std::move(actions), outputs, m_appearance, m_preferences.panelSize, m_dark);
        }

        // ---- Copy text ----------------------------------------------------------------------------------

        // Its result, on its worker: the clipboard is the app's thread's, so it is asked and waited for. Not for
        // long: an app that is quitting waits for its workers and answers nobody.
        bool CopyFromWorker(const std::string& text)
        {
            struct Copy
            {
                App* app;
                std::string text;
                std::promise<bool> done;
            };
            using Shared = std::shared_ptr<Copy>;
            const auto copy = std::make_shared<Copy>(Copy{ this, text, {} });
            auto done = copy->done.get_future();
            const auto drop = +[](gpointer data) { delete static_cast<Shared*>(data); };
            g_main_context_invoke_full(nullptr, G_PRIORITY_DEFAULT, +[](gpointer data) {
                const Shared& c = *static_cast<Shared*>(data);
                gdk_clipboard_set_text(c->app->Clipboard(), c->text.c_str());
                // The desktop has the last word: GNOME takes it only from the app in front, and says so by taking it
                // away again.
                g_timeout_add_full(G_PRIORITY_DEFAULT, kClipboardAnswerMs, +[](gpointer later) {
                    const Shared& c = *static_cast<Shared*>(later);
                    if (!gdk_clipboard_is_local(c->app->Clipboard()))
                    {
                        log::Info(L"clipboard: the desktop didn't take the text; asking for a click");
                        c->app->m_text = c->text;
                        c->app->m_textRefused = true;   // ShowResult says so in place of "Copied"
                    }
                    c->done.set_value(true);
                    return G_SOURCE_REMOVE;
                }, new Shared(c), +[](gpointer later) { delete static_cast<Shared*>(later); });
                return G_SOURCE_REMOVE;
            }, new Shared(copy), drop);
            return done.wait_for(std::chrono::seconds(3)) == std::future_status::ready && done.get();
        }
        GdkClipboard* Clipboard() const { return gdk_display_get_clipboard(gdk_display_get_default()); }

        // The notification's Copy: a small window comes to the front with the click's permission, copies, and goes.
        // Where the desktop doesn't let it, it stays with a button that does the same.
        void CopyWaitingText()
        {
            if (m_text.empty())
                return;
            GtkWindow* window = GTK_WINDOW(gtk_application_window_new(m_app));
            gtk_window_set_title(window, Narrow(SD_NAME).c_str());
            gtk_window_set_resizable(window, FALSE);
            GtkWidget* button = gtk_button_new_with_label("Copy the text");
            for (const auto margin : { &gtk_widget_set_margin_start, &gtk_widget_set_margin_end, &gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom })
                margin(button, 24);
            gtk_window_set_child(window, button);
            g_signal_connect_swapped(button, "clicked", G_CALLBACK(+[](App* self) { self->CopyNow(); }), this);
            g_signal_connect(window, "notify::is-active", G_CALLBACK(+[](GtkWindow* w, GParamSpec*, App* self) {
                if (gtk_window_is_active(w))
                    self->CopyNow();
            }), this);
            if (m_copyWindow)
                gtk_window_destroy(m_copyWindow);
            m_copyWindow = window;
            g_object_add_weak_pointer(G_OBJECT(window), reinterpret_cast<gpointer*>(&m_copyWindow));
            gtk_window_present(window);
        }
        void CopyNow()
        {
            gdk_clipboard_set_text(Clipboard(), m_text.c_str());
            if (m_copyWait)
                g_source_remove(m_copyWait);
            m_copyWait = g_timeout_add_once(kClipboardAnswerMs, +[](gpointer data) {
                auto* self = static_cast<App*>(data);
                self->m_copyWait = 0;
                if (!gdk_clipboard_is_local(self->Clipboard()))
                    return;   // the button is there still
                log::Info(L"clipboard: text copied after a click");
                self->m_text.clear();
                if (self->m_copyWindow)
                    gtk_window_destroy(self->m_copyWindow);
            }, this);
        }

        void CancelJob()
        {
            if (m_cancelJob)
                std::exchange(m_cancelJob, {})();
        }

        void AddActions()
        {
            const auto add = [this](const char* name, const GVariantType* parameter, void (*run)(App*, GVariant*)) {
                GSimpleAction* action = g_simple_action_new(name, parameter);
                struct Call
                {
                    App* app;
                    void (*run)(App*, GVariant*);
                };
                g_signal_connect_data(action, "activate", G_CALLBACK(+[](GSimpleAction*, GVariant* value, Call* call) { call->run(call->app, value); }),
                                      new Call{ this, run }, [](gpointer data, GClosure*) { delete static_cast<Call*>(data); }, GConnectFlags(0));
                g_action_map_add_action(G_ACTION_MAP(m_app), G_ACTION(action));
                g_object_unref(action);
            };
            // A notification's click and buttons (Notifications.h).
            add(kRevealAction, G_VARIANT_TYPE_STRING_ARRAY, [](App* self, GVariant* value) {
                gsize n = 0;
                const gchar** paths = g_variant_get_strv(value, &n);
                std::vector<std::wstring> wide;
                for (gsize i = 0; i < n; ++i)
                    wide.push_back(Widen(paths[i]));
                g_free(paths);
                self->Reveal(wide);
            });
            add(kOpenAction, G_VARIANT_TYPE_STRING, [](App*, GVariant* value) { OpenInDefaultApp(Widen(g_variant_get_string(value, nullptr))); });
            add(kCopyTextAction, G_VARIANT_TYPE_STRING_ARRAY, [](App* self, GVariant*) { self->CopyWaitingText(); });
            add("cancel", nullptr, [](App* self, GVariant*) { self->CancelJob(); });
            add("history", nullptr, [](App* self, GVariant*) { self->OnCommand(IDM_HISTORY); });
            add("settings", nullptr, [](App* self, GVariant*) { self->OnCommand(IDM_SETTINGS); });
            // The GNOME Shell extension's: Shift during a drag, and Shift again.
            add("drag", nullptr, [](App* self, GVariant*) { self->OpenForDrag(); });
            add("next-section", nullptr, [](App* self, GVariant*) {
                if (self->m_wheel)
                    self->m_wheel->NextSection();
            });
            add("shelf", nullptr, [](App* self, GVariant*) { self->OnCommand(IDM_SHOW_SHELF); });
            add("quit", nullptr, [](App* self, GVariant*) { self->OnCommand(IDM_QUIT); });
        }

        int OnCommandLine(GApplicationCommandLine* line)
        {
            gint argc = 0;
            gchar** argv = g_application_command_line_get_arguments(line, &argc);
            std::vector<std::string> args(argv + (argc > 0 ? 1 : 0), argv + argc);
            g_strfreev(argv);
            const gchar* cwd = g_application_command_line_get_cwd(line);
            const auto parsed = ParseCommandLine(args, cwd ? cwd : "/");
            if (!parsed.error.empty())
            {
                g_application_command_line_printerr(line, "shiftdrop: %s\n", parsed.error.c_str());
                return 2;
            }
            if (parsed.quit)
            {
                log::Info(L"quit requested by another process");
                OnCommand(IDM_QUIT);
                return 0;
            }
            const bool first = !m_begun;
            if (first)
                Begin(parsed.autostart);
            std::vector<std::wstring> files;
            for (const auto& f : parsed.files)
                files.push_back(Widen(f));
            if (parsed.drag)
            {
                OpenForDrag();
                return 0;
            }
            if (parsed.shelf)
            {
                if (files.empty())
                    m_shelf->Present();
                else if (AnyThere(files))
                    m_shelf->Add(files);
                return 0;
            }
            if (!files.empty())
            {
                // The held click in Files (files/HoldToOpen.cpp) says so in the environment.
                OpenWheel(std::move(files), g_application_command_line_getenv(line, "SHIFTDROP_HELD") != nullptr);
                return 0;
            }
            if (parsed.autostart)
                return 0;   // at sign-in: nothing on screen
            if (first)
            {
                // Started by hand: if no tray host takes the icon soon, the app's own window is the way in.
                m_trayWait = g_timeout_add_once(kTrayWaitMs, +[](gpointer data) {
                    auto* self = static_cast<App*>(data);
                    self->m_trayWait = 0;
                    if (!self->m_tray || !self->m_tray->HostSeen())
                        self->ShowHome();
                }, this);
                return 0;
            }
            // Started again while running, as Windows' balloon says.
            if (m_tray && m_tray->HostSeen())
                Say({ SD_NAME, L"" SD_NAME L" is already running." });
            else
                ShowHome();
            return 0;
        }

        void OnCommand(UINT id)
        {
            switch (id)
            {
            case IDM_QUIT:
                if (m_picking)
                    g_cancellable_cancel(m_picking);   // what waits for it goes on, so the app can end
                if (m_trayWait)
                    g_source_remove(std::exchange(m_trayWait, 0));
                if (m_copyWait)
                    g_source_remove(std::exchange(m_copyWait, 0));
                if (std::exchange(m_held, false))
                    g_application_release(G_APPLICATION(m_app));
                CloseEditors();
                g_application_quit(G_APPLICATION(m_app));
                break;
            case IDM_OPEN_LOGS:
                OpenInDefaultApp(log::Folder());
                break;
            case IDM_OPEN_RECIPES:
                OpenInDefaultApp(RecipesFolder());
                break;
            case IDM_START_WITH_WINDOWS:
                SaveStartChoice(!StartChoice());
                ApplyStartChoice();
                RefreshTray();
                break;
            case IDM_SIZE_BASE + 0: case IDM_SIZE_BASE + 1: case IDM_SIZE_BASE + 2: case IDM_SIZE_BASE + 3:
                m_appearance.size = static_cast<WheelSize>(id - IDM_SIZE_BASE);
                SaveAppearance(m_appearance);
                m_shelf->SetAppearance(m_appearance, m_dark);
                RefreshTray();
                break;
            case IDM_STYLE_BASE + 0: case IDM_STYLE_BASE + 1:
                m_appearance.style = static_cast<Style>(id - IDM_STYLE_BASE);
                SaveAppearance(m_appearance);
                m_shelf->SetAppearance(m_appearance, m_dark);
                RefreshTray();
                break;
            case IDM_SHELL_MENU:
                if (auto menu = FileManagerMenu::OfThisUser(); menu.On())
                    menu.Remove();
                else if (!menu.Add(ThisProgram()))
                    Say({ L"The right-click menu entry couldn\u2019t be added", L"No file manager it works with was found, or it has a script called ShiftDrop already." });
                break;
            case IDM_SETTINGS:
                ShowSettings();
                break;
            case IDM_HISTORY:
                if (!m_history)
                    Say({ SD_NAME, L"History is unavailable: the history database could not be opened. See the log." });
                else
                    m_historyWindow->Show();
                break;
            case IDM_SHOW_SHELF:
                m_shelf->SwitchOn(!m_shelf->IsOn());   // ticked: on screen
                break;
            default:
                if (id >= IDM_OCR_BASE && id <= IDM_OCR_LAST)
                {
                    ocr::ChooseLanguage(m_ocrLanguages, id - IDM_OCR_BASE);   // from the list the menu or Settings showed
                    RefreshTray();
                    break;
                }
                log::Info(L"tray: command {} is not on Linux yet", id);
                break;
            }
        }

        void RefreshTray()
        {
            if (!m_tray)
                return;
            TrayExtras extras;
            extras.shelf = m_shelf != nullptr;
            extras.shelfOn = m_shelf && m_shelf->IsOn();
            // A text-recognition language choice, only when there is more than one to pick from.
            m_ocrLanguages = ocr::ListLanguages(IDM_OCR_LAST - IDM_OCR_BASE);
            if (m_ocrLanguages.names.size() > 1)
            {
                TrayChoice choice{ L"Text recognition language", IDM_OCR_BASE, { L"Automatic" }, m_ocrLanguages.chosen };
                choice.items.insert(choice.items.end(), m_ocrLanguages.names.begin(), m_ocrLanguages.names.end());
                extras.choices.push_back(std::move(choice));
            }
            m_tray->SetMenu(BuildTrayMenu(StartChoice(), m_appearance, extras, LinuxWords()));
        }

        // Keeps the desktop's autostart entry as the saved choice says, as Windows' startup::ApplyAtLaunch
        // keeps its Run value, and asks to keep running with no window open.
        void ApplyStartChoice()
        {
            if (!m_background)
                return;
            const bool on = StartChoice();
            m_background->Request(L"" SD_NAME L" waits in the background for files to convert", on, { ThisProgram(), "--autostart" },
                                  [on](std::optional<BackgroundAnswer> answer) {
                                      if (!answer)
                                          log::Warn(L"startup: the desktop's Background portal said no or is missing");
                                      else
                                          log::Info(L"startup: start at sign-in is {} (asked {})", answer->autostart ? L"on" : L"off", on ? L"on" : L"off");
                                  });
        }

        void Reveal(const std::vector<std::wstring>& paths)
        {
            GDBusConnection* bus = g_application_get_dbus_connection(G_APPLICATION(m_app));
            if (!bus || paths.empty())
                return;
            // Without a file manager that takes the call, the first file's folder opens instead.
            const std::wstring folder = std::filesystem::path(paths.front()).parent_path().wstring();
            ShowInFileManager(bus, paths, [folder](bool shown) {
                if (!shown)
                    OpenInDefaultApp(folder);
            });
        }

        // `id`: replaces the notification last sent with it.
        void Say(const toast::Content& content, const char* id = nullptr)
        {
            GNotification* n = MakeNotification(NotificationFor(content));
            g_application_send_notification(G_APPLICATION(m_app), id, n);
            g_object_unref(n);
        }

        // The way in when no tray host shows the icon (GNOME without the AppIndicator extension).
        void ShowHome()
        {
            if (!m_home)
            {
                m_home = GTK_WINDOW(gtk_application_window_new(m_app));
                g_object_ref(m_home);
                gtk_window_set_title(m_home, Narrow(SD_NAME).c_str());
                gtk_window_set_hide_on_close(m_home, TRUE);
                gtk_window_set_resizable(m_home, FALSE);
                GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
                for (const auto margin : { &gtk_widget_set_margin_start, &gtk_widget_set_margin_end, &gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom })
                    margin(box, 24);
                GtkWidget* title = gtk_label_new(Narrow(L"" SD_NAME L" is running").c_str());
                gtk_widget_add_css_class(title, "title-2");
                gtk_box_append(GTK_BOX(box), title);
                GtkWidget* text = gtk_label_new(Narrow(L"Drop files here, or open them with " SD_NAME L" from your file manager. Closing this window keeps it running.").c_str());
                gtk_label_set_wrap(GTK_LABEL(text), TRUE);
                gtk_label_set_max_width_chars(GTK_LABEL(text), 40);
                gtk_widget_add_css_class(text, "dim-label");
                gtk_box_append(GTK_BOX(box), text);
                GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
                gtk_widget_set_halign(buttons, GTK_ALIGN_END);
                GtkWidget* history = gtk_button_new_with_label("History…");
                gtk_actionable_set_action_name(GTK_ACTIONABLE(history), "app.history");
                GtkWidget* settings = gtk_button_new_with_label("Settings…");
                gtk_actionable_set_action_name(GTK_ACTIONABLE(settings), "app.settings");
                gtk_box_append(GTK_BOX(buttons), settings);
                GtkWidget* quit = gtk_button_new_with_label("Quit");
                gtk_actionable_set_action_name(GTK_ACTIONABLE(quit), "app.quit");
                gtk_box_append(GTK_BOX(buttons), history);
                gtk_box_append(GTK_BOX(buttons), quit);
                gtk_box_append(GTK_BOX(box), buttons);
                gtk_window_set_child(m_home, box);
                GtkDropTarget* drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
                g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double, double, App* self) -> gboolean {
                                     auto files = FilesIn(value);
                                     if (files.empty())
                                         return FALSE;
                                     self->OpenWheel(std::move(files));
                                     return TRUE;
                                 }), this);
                gtk_widget_add_controller(GTK_WIDGET(m_home), GTK_EVENT_CONTROLLER(drop));
            }
            gtk_window_present(m_home);
        }

        GtkApplication* m_app;
        bool m_begun = false;     // Begin() ran
        bool m_held = false;      // ... and the app runs until Quit releases it
        guint m_trayWait = 0;
        std::string m_text;                 // Copy text's, while it waits for a click
        bool m_textRefused = false;         // the job that is ending couldn't put its text on the clipboard
        GtkWindow* m_copyWindow = nullptr;
        guint m_copyWait = 0;
        ocr::LanguageList m_ocrLanguages;   // as the tray menu or Settings last listed them
        Appearance m_appearance;
        bool m_dark = false;
        std::unique_ptr<WheelWindow> m_wheel;
        std::unique_ptr<SettingsWindow> m_settingsWindow;
        std::unique_ptr<RenameWindow> m_renameWindow;
        GCancellable* m_picking = nullptr;   // the folder picker, while it is open
        GFile* m_lastFolder = nullptr;       // it opens where the last one was picked
        std::unique_ptr<HistoryWindow> m_historyWindow;
        std::unique_ptr<JobPanel> m_jobPanel;
        std::unique_ptr<Shelf> m_shelf;
        bool m_fromWheel = false;   // the wheel just started something: the next to show has its place
        // The job the panel shows.
        std::wstring m_progressTitle;
        std::function<void()> m_cancelJob;
        guint m_progressWait = 0;
        std::vector<std::wstring> m_carried;   // its outputs
        toast::Content m_result;               // what came of it
        bool m_shownHere = false;              // ShowResult just sent its notification
        std::unique_ptr<StatusNotifier> m_tray;
        std::unique_ptr<Background> m_background;
        GtkWindow* m_home = nullptr;
    };

    int RunApp(int argc, char** argv)
    {
        App app;
        return app.Run(argc, argv);
    }
}
