// The platform's own question windows on Windows (src/platform/win/QuestionUi.cpp): the TaskDialog with
// command links and the password box, which the app uses when it gives no window of its own. The rest
// of Ask is tested on every platform in tests/AskTests.cpp.
#include "Ask.h"
#include "Secret.h"
#include "TestUtil.h"
#include "Utf.h"

#include <windows.h>

#include <commctrl.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

using namespace sd;
using namespace sd::test;

namespace
{
    ask::Question Sample()
    {
        ask::Question q;
        q.title = L"Ask test";
        q.heading = L"Which one?";
        q.choices = { { 1, L"One", {} }, { 2, L"Two", L"the second" } };
        q.unattended = 2;
        return q;
    }

    // Plays the user from another thread: waits for the window titled `title` (a dialog) and hands
    // it to `act`. Gives up after 5 s.
    std::jthread User(const wchar_t* title, std::function<void(HWND)> act)
    {
        return std::jthread([title, act = std::move(act)](std::stop_token own) {
            for (int i = 0; i < 250 && !own.stop_requested(); ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                if (const HWND box = FindWindowW(nullptr, title))
                {
                    act(box);
                    return;
                }
            }
        });
    }
}

TEST(Ask, AnswersComeFromTheUiThread)
{
    ask::InstallUi();
    // On Windows the test runner has no Common Controls 6 (no manifest), so the TaskDialog can't
    // open and the question comes back as Cancel; Wine's has one, and the "user" picks Two. Either
    // way the question went from the worker to this thread and back.
    std::atomic<bool> done{ false };
    int answer = -1;
    DWORD askedOn = 0;
    auto user = User(L"Ask test", [](HWND box) { PostMessageW(box, TDM_CLICK_BUTTON, 2, 0); });
    std::jthread worker([&] {
        askedOn = GetCurrentThreadId();
        answer = ask::Choose(Sample(), {});
        done = true;
    });
    PumpUiUntil(done);
    worker.join();
    user.request_stop();
    EXPECT_TRUE(done);
    EXPECT_NE(askedOn, GetCurrentThreadId());
    EXPECT_TRUE(answer == ask::kCancel || answer == 2) << answer;

    // A stop lets the worker go at once, without waiting for the UI thread.
    std::stop_source stop;
    done = false;
    std::jthread stopped([&] {
        answer = ask::Choose(Sample(), stop.get_token());
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    stop.request_stop();
    stopped.join();
    EXPECT_EQ(answer, ask::kCancel);
    const std::atomic<bool> never{ false };
    PumpUiUntil(never, 200);   // the question still queued is skipped, not shown

    // After UninstallUi there is no one to ask again.
    ask::UninstallUi();
    EXPECT_EQ(ask::Choose(Sample(), {}), 2);
}

TEST(Ask, ChooseNowAsksOnTheCallingThread)
{
    // No one to ask, then the tests' answers: the same routes as Choose.
    EXPECT_EQ(ask::ChooseNow(nullptr, Sample()), 2);
    DWORD answeredOn = 0;
    ask::SetAnswers([&](const ask::Question& q) {
        answeredOn = GetCurrentThreadId();
        return q.choices.front().id;
    }, {});
    EXPECT_EQ(ask::ChooseNow(nullptr, Sample()), 1);
    EXPECT_EQ(answeredOn, GetCurrentThreadId());
    ask::SetAnswers({}, {});

    // With the UI: the TaskDialog opens on this thread at once (no worker, no queue). Without Common
    // Controls 6 (the Windows test runner) it can't open and the answer is Cancel; under Wine the
    // "user" picks Two.
    ask::InstallUi();
    auto user = User(L"Ask test", [](HWND box) { PostMessageW(box, TDM_CLICK_BUTTON, 2, 0); });
    const int answer = ask::ChooseNow(nullptr, Sample());
    user.request_stop();
    ask::UninstallUi();
    EXPECT_TRUE(answer == ask::kCancel || answer == 2) << answer;
}

TEST(Ask, ThePasswordBoxHandsOverWhatWasTyped)
{
    ask::InstallUi();
    std::atomic<bool> done{ false };
    bool ok = false;
    std::wstring got, shown;
    std::stop_source watchdog;   // never hang a test run: Cancel after 10 s
    std::jthread worker([&] {
        Secret password;
        ok = ask::Password({ L"Ask test password", L"locked.zip", true }, password, watchdog.get_token());
        got = password.View();
        done = true;
    });
    // The user reads what the box says, types and presses OK.
    auto user = User(L"Ask test password", [&](HWND box) {
        wchar_t text[256]{};
        GetWindowTextW(FindWindowExW(box, nullptr, L"Static", nullptr), text, 256);
        shown = text;
        SetWindowTextW(FindWindowExW(box, nullptr, L"Edit", nullptr), L"hunter2");
        PostMessageW(box, WM_COMMAND, IDOK, 0);
    });
    std::jthread timeout([&](std::stop_token own) {
        for (int i = 0; i < 1000 && !own.stop_requested() && !done; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!done)
            watchdog.request_stop();
    });
    PumpUiUntil(done);
    worker.join();
    user.request_stop();
    user.join();
    ask::UninstallUi();
    ASSERT_TRUE(ok) << "the box did not appear or did not answer";
    EXPECT_EQ(got, L"hunter2");
    EXPECT_NE(shown.find(L"locked.zip"), std::wstring::npos) << Narrow(shown);
    EXPECT_NE(shown.find(L"didn't work"), std::wstring::npos) << Narrow(shown);
}
