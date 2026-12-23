// The video and audio editor's window in GTK (ViewWindow.h), with the shared view (mediaeditor/MediaView.h) in it.
// Here are the timers and the dialogs.
#include "mediaeditor/MediaView.h"
#include "platform/linux/app/ViewWindow.h"

#include <map>

namespace sd::linuxapp
{
    namespace
    {
        using namespace sd::mediatools;

        class MediaWindow final : public ViewWindow<MediaHost>
        {
        public:
            MediaWindow(EditorRequest request, EditorDone done)
            {
                const auto size = MediaViewSize(request.tool);
                auto view = std::make_unique<MediaView>(std::move(request), std::move(done), *this);
                m_media = view.get();
                m_view = std::move(view);
                SizeTo(static_cast<int>(size.width), static_cast<int>(size.height), kMediaMinWidth, kMediaMinHeight);
            }

        private:
            ~MediaWindow() override = default;

            struct Timer
            {
                MediaWindow* window;
                int id;
            };
            void StartTimer(int timer, unsigned ms) override
            {
                StopTimer(timer);
                if (m_closed)
                    return;
                m_timers[timer] = g_timeout_add_full(G_PRIORITY_DEFAULT, ms, [](gpointer data) -> gboolean {
                    const auto& t = *static_cast<Timer*>(data);
                    t.window->m_media->Tick(t.id);   // may stop it, or start it again
                    return G_SOURCE_CONTINUE;
                }, new Timer{ this, timer }, [](gpointer data) { delete static_cast<Timer*>(data); });
            }
            void StopTimer(int timer) override
            {
                if (const auto it = m_timers.find(timer); it != m_timers.end())
                {
                    const guint source = it->second;
                    m_timers.erase(it);
                    g_source_remove(source);
                }
            }
            void Gone() override
            {
                while (!m_timers.empty())
                    StopTimer(m_timers.begin()->first);
            }

            void ShowCursor(canvas::CursorShape) override {}   // the window asks for it after every move
            bool HasFocus() const override { return gtk_window_is_active(m_window) && gtk_widget_has_focus(m_area); }
            void Tell(const std::wstring& title, const std::wstring& text) override
            {
                GtkAlertDialog* dialog = gtk_alert_dialog_new("%s", Narrow(title).c_str());
                gtk_alert_dialog_set_detail(dialog, Narrow(text).c_str());
                Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gtk_alert_dialog_choose(dialog, m_window, stop, done, data); },
                    [&](GAsyncResult* result) { gtk_alert_dialog_choose_finish(dialog, result, nullptr); });
                g_object_unref(dialog);
            }

            MediaView* m_media = nullptr;   // m_view
            std::map<int, guint> m_timers;
        };
    }
}

namespace sd::mediatools
{
    void InstallEditorWindow()
    {
        SetEditorOpener(+[](HWND, EditorRequest request, EditorDone done) {
            (new linuxapp::MediaWindow(std::move(request), std::move(done)))->Open(nullptr);   // owns itself
        });
    }
}
