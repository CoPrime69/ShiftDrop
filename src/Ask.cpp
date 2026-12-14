#include "Ask.h"
#include "Log.h"
#include "platform/QuestionUi.h"

#include <condition_variable>
#include <deque>
#include <format>
#include <memory>
#include <mutex>

namespace sd::ask
{
    namespace
    {
        // One question on its way to the UI thread and back. Both sides hold it (shared_ptr); `done`
        // is the answer arriving, `abandoned` the worker giving up (stop requested).
        struct Request
        {
            bool password = false;
            Question question;
            PasswordRequest passwordRequest;

            std::mutex mutex;
            std::condition_variable_any answered;
            bool done = false;
            bool abandoned = false;
            HWND dialog = nullptr;   // while it is on screen
            bool own = false;        // in the presenter's window, not a TaskDialog
            std::function<void(HWND)> close;   // the presenter's way of closing it, if it has one
            int answer = kCancel;
            Secret secret;           // what was typed, until the worker takes it
        };
        using RequestPtr = std::shared_ptr<Request>;

        std::mutex g_mutex;
        bool g_installed = false;  // calls reach the UI thread (platform::StartUiCalls)
        Presenter g_presenter;     // set with g_installed
        ChooseFn g_choose;
        PasswordFn g_password;

        // UI thread only.
        std::deque<RequestPtr> g_queue;
        RequestPtr g_current;   // on screen
        bool g_showing = false;

        // Closes the dialog showing `r` as Cancel, from any thread (posted: never waits for the UI).
        // Called with r's mutex held.
        void CloseDialog(const RequestPtr& r)
        {
            if (!r->dialog)
                return;
            if (r->own && r->close)
                // The presenter's window: closed on the UI thread, if `r` is still on screen in it by
                // then (another question's window may have the same handle once this one is gone).
                platform::PostToUi([r, close = r->close, dialog = r->dialog] {
                    {
                        std::scoped_lock lock(r->mutex);
                        if (r->dialog != dialog)
                            return;
                    }
                    close(dialog);
                });
            else
                platform::CloseQuestionWindow(r->dialog, !(r->password || r->own));
        }

        // Called by the dialog once it exists: remember it, or close it at once if the worker has
        // already gone; then the platform puts it in front, where the user is looking.
        void Shown(const RequestPtr& r, HWND dialog)
        {
            {
                std::scoped_lock lock(r->mutex);
                r->dialog = dialog;
                if (r->abandoned)
                    CloseDialog(r);
            }
            platform::PresentQuestionWindow(dialog);
        }

        void Finish(Request& r, int answer)
        {
            std::scoped_lock lock(r.mutex);
            r.dialog = nullptr;
            r.answer = answer;
            if (r.abandoned)
                r.secret.Clear();
            r.done = true;
            r.answered.notify_all();
        }

        // An answer that is one of the question's choices, else Cancel.
        int OneOfTheChoices(const Question& q, int answer)
        {
            for (const auto& c : q.choices)
                if (c.id == answer)
                    return answer;
            return kCancel;
        }

        Presenter CurrentPresenter()
        {
            std::scoped_lock lock(g_mutex);
            return g_presenter;
        }

        // ---- The UI thread's side ------------------------------------------------------------------

        void ShowQueued()
        {
            // A question that arrives while another is open waits for it (the open dialog's own
            // message loop delivers it here): never two at once.
            if (g_showing)
                return;
            g_showing = true;
            while (!g_queue.empty())
            {
                RequestPtr r = std::move(g_queue.front());
                g_queue.pop_front();
                {
                    std::scoped_lock lock(r->mutex);
                    if (r->abandoned)
                        continue;
                }
                g_current = r;
                const auto presenter = CurrentPresenter();
                const std::function<void(HWND)> shown = [r](HWND window) { Shown(r, window); };
                int answer = kCancel;
                if ((r->password && presenter.password) || (!r->password && presenter.choose))
                {
                    std::scoped_lock lock(r->mutex);
                    r->own = true;
                    r->close = presenter.close;
                }
                if (r->password && presenter.password)
                    answer = presenter.password(r->passwordRequest, r->secret, shown) == IDOK ? IDOK : kCancel;
                else if (r->password)
                    answer = platform::ShowPasswordBox(r->passwordRequest, r->secret, shown);
                else if (presenter.choose)
                    answer = OneOfTheChoices(r->question, presenter.choose(nullptr, r->question, shown));
                else
                    answer = platform::ShowQuestionChoices(r->question, nullptr, shown);
                g_current.reset();
                Finish(*r, answer);
            }
            g_showing = false;
        }

        // ---- The worker's side -------------------------------------------------------------------

        // Hands `r` to the UI thread and waits for the answer or a stop. False: no answer (cancelled).
        bool Ask(const RequestPtr& r, std::stop_token stop)
        {
            if (!platform::PostToUi([r]() mutable {
                    g_queue.push_back(std::move(r));
                    ShowQueued();
                }))
                return false;
            std::unique_lock lock(r->mutex);
            if (r->answered.wait(lock, stop, [&] { return r->done; }))
                return true;
            r->abandoned = true;   // the UI thread skips it, or closes it if it is on screen
            CloseDialog(r);
            return false;
        }

        enum class Route
        {
            Ui,
            Answers,
            Unattended,
        };

        Route RouteNow(ChooseFn* choose, PasswordFn* password)
        {
            std::scoped_lock lock(g_mutex);
            if (choose)
                *choose = g_choose;
            if (password)
                *password = g_password;
            if ((choose && *choose) || (password && *password))
                return Route::Answers;
            return g_installed ? Route::Ui : Route::Unattended;
        }
    }

    int Choose(const Question& question, std::stop_token stop)
    {
        if (stop.stop_requested())
            return kCancel;
        ChooseFn answer;
        switch (RouteNow(&answer, nullptr))
        {
        case Route::Unattended: return question.unattended;
        case Route::Answers: return answer(question);
        case Route::Ui: break;
        }
        auto r = std::make_shared<Request>();
        r->question = question;
        log::Info(L"ask: {}", question.heading);
        if (!Ask(r, stop))
            return kCancel;
        std::scoped_lock lock(r->mutex);
        log::Info(L"ask: answer {}", r->answer);
        return r->answer;
    }

    int ChooseNow(HWND owner, const Question& question)
    {
        ChooseFn answer;
        switch (RouteNow(&answer, nullptr))
        {
        case Route::Unattended: return question.unattended;
        case Route::Answers: return answer(question);
        case Route::Ui: break;
        }
        if (const auto presenter = CurrentPresenter(); presenter.choose)
            return OneOfTheChoices(question, presenter.choose(owner, question, {}));
        return platform::ShowQuestionChoices(question, owner, {});
    }

    bool Password(const PasswordRequest& request, Secret& password, std::stop_token stop)
    {
        password.Clear();
        if (stop.stop_requested())
            return false;
        PasswordFn answer;
        switch (RouteNow(nullptr, &answer))
        {
        case Route::Unattended: return false;
        case Route::Answers: return answer(request, password) && !password.empty();
        case Route::Ui: break;
        }
        auto r = std::make_shared<Request>();
        r->password = true;
        r->passwordRequest = request;
        log::Info(L"ask: password for {}{}", request.file, request.wrong ? L" (the last one was wrong)" : L"");
        if (!Ask(r, stop))
            return false;
        std::scoped_lock lock(r->mutex);
        if (r->answer != IDOK || r->secret.empty())
            return false;
        password = std::move(r->secret);   // moves the buffer: the text itself is not copied
        return true;
    }

    std::vector<Button> ButtonsOf(const Question& question)
    {
        std::vector<Button> buttons;
        if (question.pickOne)
            buttons.push_back({ kConfirm, question.confirm.empty() ? std::wstring(L"OK") : question.confirm, true });
        else
            for (const auto& c : question.choices)
                buttons.push_back({ c.id, c.label, buttons.empty() });
        buttons.push_back({ kCancel, question.cancel.empty() ? std::wstring(L"Cancel") : question.cancel, buttons.empty() });
        return buttons;
    }

    void InstallUi(Presenter presenter)
    {
        const bool started = platform::StartUiCalls();
        std::scoped_lock lock(g_mutex);
        g_installed = started;
        g_presenter = std::move(presenter);
    }

    void UninstallUi()
    {
        {
            std::scoped_lock lock(g_mutex);
            g_installed = false;
            g_presenter = {};
        }
        // No more calls reach this thread: a worker asking from now on is answered Cancel at once.
        platform::StopUiCalls();
        // Questions not shown yet are answered Cancel, and one on screen is closed as Cancel.
        for (auto& r : g_queue)
            Finish(*r, kCancel);
        g_queue.clear();
        if (g_current)
        {
            // This is the UI thread, and posted calls no longer arrive: the presenter closes its window
            // now. Outside the lock, as closing may answer the question.
            std::function<void(HWND)> close;
            HWND dialog = nullptr;
            {
                std::scoped_lock lock(g_current->mutex);
                if (g_current->own && g_current->close)
                {
                    close = g_current->close;
                    dialog = g_current->dialog;
                }
                else
                    CloseDialog(g_current);
            }
            if (close && dialog)
                close(dialog);
        }
    }

    void SetAnswers(ChooseFn choose, PasswordFn password)
    {
        std::scoped_lock lock(g_mutex);
        g_choose = std::move(choose);
        g_password = std::move(password);
    }

    std::wstring PasswordText(const PasswordRequest& request)
    {
        return std::format(L"{} is protected. Enter its password to open it.", request.file);
    }

    std::wstring Ordinal(uint64_t n)
    {
        const uint64_t tens = n % 100, ones = n % 10;
        const wchar_t* suffix = tens >= 11 && tens <= 13 ? L"th" : ones == 1 ? L"st" : ones == 2 ? L"nd" : ones == 3 ? L"rd" : L"th";
        return std::to_wstring(n) + suffix;
    }
}
