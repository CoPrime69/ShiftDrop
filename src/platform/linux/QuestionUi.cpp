// Linux's side of QuestionUi.h. Calls reach the UI thread through its GLib main context, the one GTK
// runs. Linux has no question windows of its own: the app always gives a presenter (ask::Presenter),
// which also closes its own windows (Presenter::close), so these only say that nothing was shown.
#include "platform/QuestionUi.h"
#include "Log.h"

#include <glib.h>

#include <memory>
#include <mutex>
#include <set>
#include <utility>

namespace sd::platform
{
    namespace
    {
        std::mutex g_mutex;
        GMainContext* g_context = nullptr;   // the UI thread's, while calls are delivered
        std::set<GSource*> g_pending;        // posted, not run yet: dropped by StopUiCalls (a reference each)

        struct Call
        {
            std::function<void()> call;
            GSource* source;
        };
    }

    bool StartUiCalls()
    {
        std::scoped_lock lock(g_mutex);
        if (g_context)
            g_main_context_unref(g_context);
        g_context = g_main_context_ref_thread_default();
        return true;
    }

    void StopUiCalls()
    {
        std::set<GSource*> pending;
        GMainContext* context = nullptr;
        {
            std::scoped_lock lock(g_mutex);
            pending.swap(g_pending);
            context = std::exchange(g_context, nullptr);
        }
        // As Windows' window going takes its posted messages with it. Outside the lock: dropping a
        // call drops what it holds, which may post again (and finds calls stopped).
        for (GSource* source : pending)
        {
            g_source_destroy(source);
            g_source_unref(source);
        }
        if (context)
            g_main_context_unref(context);
    }

    bool PostToUi(std::function<void()> call)
    {
        std::scoped_lock lock(g_mutex);
        if (!g_context)
            return false;
        // An idle source rather than g_main_context_invoke, which would run the call at once when the
        // poster is the UI thread itself: a call always comes later, as Windows' posted message does.
        GSource* source = g_idle_source_new();
        g_source_set_priority(source, G_PRIORITY_DEFAULT);
        g_source_set_callback(
            source,
            [](gpointer data) {
                auto* c = static_cast<Call*>(data);
                {
                    std::scoped_lock lock(g_mutex);
                    if (g_pending.erase(c->source))
                        g_source_unref(c->source);
                }
                c->call();
                return G_SOURCE_REMOVE;
            },
            new Call{ std::move(call), source }, [](gpointer data) { delete static_cast<Call*>(data); });
        g_source_attach(source, g_context);
        g_pending.insert(source);   // keeps the creation reference
        return true;
    }

    void CloseQuestionWindow(HWND, bool) {}

    void PresentQuestionWindow(HWND) {}

    int ShowQuestionChoices(const ask::Question& question, HWND, const std::function<void(HWND)>&)
    {
        log::Warn(L"ask: no window to ask \"{}\" in", question.heading);
        return ask::kCancel;
    }

    int ShowPasswordBox(const ask::PasswordRequest& request, Secret&, const std::function<void(HWND)>&)
    {
        log::Warn(L"ask: no window to ask for the password of {} in", request.file);
        return ask::kCancel;
    }
}
