#include "Ask.h"
#include "Secret.h"
#include "TestUtil.h"
#include "Utf.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

using namespace sd;
using namespace sd::test;

// Questions a running job asks the user (src/Ask.h): a worker asks, the UI thread answers. The same on
// every platform, through the app's own question window (ask::Presenter); the platform's own dialogs
// are tested in tests/platform/win/WinAskTests.cpp.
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
}

TEST(Ask, SecretsWipeAndMove)
{
    Secret s;
    EXPECT_TRUE(s.empty());
    EXPECT_STREQ(s.c_str(), L"");
    ASSERT_TRUE(s.Assign(L"hunter2"));
    EXPECT_EQ(s.View(), L"hunter2");
    const wchar_t* buffer = s.c_str();
    Secret moved = std::move(s);
    EXPECT_EQ(moved.c_str(), buffer) << "moving hands the buffer over: the text is not copied";
    EXPECT_TRUE(s.empty());
    moved.Clear();
    EXPECT_EQ(buffer[0], L'\0');
    EXPECT_EQ(buffer[6], L'\0') << "cleared means zeroed, not just shortened";
    EXPECT_FALSE(moved.Assign(std::wstring(Secret::kCapacity + 1, L'x'))) << "too long for the box";
    EXPECT_TRUE(moved.empty());
}

TEST(Ask, NumbersInQuestions)
{
    EXPECT_EQ(ask::Ordinal(1), L"1st");
    EXPECT_EQ(ask::Ordinal(2), L"2nd");
    EXPECT_EQ(ask::Ordinal(3), L"3rd");
    EXPECT_EQ(ask::Ordinal(4), L"4th");
    EXPECT_EQ(ask::Ordinal(11), L"11th");
    EXPECT_EQ(ask::Ordinal(12), L"12th");
    EXPECT_EQ(ask::Ordinal(13), L"13th");
    EXPECT_EQ(ask::Ordinal(22), L"22nd");
    EXPECT_EQ(ask::Ordinal(101), L"101st");
    EXPECT_EQ(ask::Ordinal(111), L"111th");
}

TEST(Ask, WithNoOneToAskTheJobDoesWhatItDidBefore)
{
    EXPECT_EQ(ask::Choose(Sample(), {}), 2);
    Secret password;
    EXPECT_FALSE(ask::Password({ L"Ask test", L"a.zip", false }, password, {}));
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(ask::Choose(Sample(), stop.get_token()), ask::kCancel) << "a stopped job asks nothing";
}

// The question window's buttons: the choices, the first of them primary, and Cancel; one confirm
// button for a list to pick from.
TEST(Ask, TheQuestionWindowsButtons)
{
    auto q = Sample();
    auto buttons = ask::ButtonsOf(q);
    ASSERT_EQ(buttons.size(), 3u);
    EXPECT_EQ(buttons[0].id, 1);
    EXPECT_TRUE(buttons[0].primary);
    EXPECT_EQ(buttons[1].label, L"Two");
    EXPECT_FALSE(buttons[1].primary);
    EXPECT_EQ(buttons[2].id, ask::kCancel);
    EXPECT_EQ(buttons[2].label, L"Cancel");

    q.pickOne = true;
    q.confirm = L"Normalize";
    buttons = ask::ButtonsOf(q);
    ASSERT_EQ(buttons.size(), 2u);
    EXPECT_EQ(buttons[0].id, ask::kConfirm);
    EXPECT_EQ(buttons[0].label, L"Normalize");
    EXPECT_TRUE(buttons[0].primary);
    q.confirm.clear();
    EXPECT_EQ(ask::ButtonsOf(q)[0].label, L"OK");

    q.choices.clear();
    q.pickOne = false;
    buttons = ask::ButtonsOf(q);
    ASSERT_EQ(buttons.size(), 1u);
    EXPECT_TRUE(buttons[0].primary) << "Cancel alone is the one Enter presses";

    // The update window's "Later" is its Cancel.
    q.cancel = L"Later";
    EXPECT_EQ(ask::ButtonsOf(q).back().label, L"Later");
    EXPECT_EQ(ask::ButtonsOf(q).back().id, ask::kCancel);
}

// With the app's question window: a worker's question and password, and a question asked on the UI
// thread, go to it; what it answers comes back, and an answer that isn't a choice is Cancel.
TEST(Ask, TheAppsQuestionWindowAnswers)
{
    std::atomic<int> asked{ 0 };
    ask::Presenter presenter;
    presenter.choose = [&](HWND, const ask::Question& q, const std::function<void(HWND)>&) {
        ++asked;
        return q.heading == L"Wrong" ? 99 : 2;
    };
    presenter.password = [&](const ask::PasswordRequest& r, Secret& password, const std::function<void(HWND)>&) {
        ++asked;
        return r.wrong && password.Assign(L"hunter2") ? IDOK : ask::kCancel;
    };
    ask::InstallUi(presenter);
    std::atomic<bool> done{ false };
    int choice = -5;
    bool ok = false;
    std::wstring got;
    std::jthread worker([&] {
        choice = ask::Choose(Sample(), {});
        Secret password;
        ok = ask::Password({ L"Ask test password", L"locked.zip", true }, password, {});
        got = password.View();
        done = true;
    });
    PumpUiUntil(done);
    worker.join();
    auto wrong = Sample();
    wrong.heading = L"Wrong";
    EXPECT_EQ(ask::ChooseNow(nullptr, Sample()), 2);
    EXPECT_EQ(ask::ChooseNow(nullptr, wrong), ask::kCancel);
    ask::UninstallUi();
    EXPECT_EQ(choice, 2);
    EXPECT_TRUE(ok);
    EXPECT_EQ(got, L"hunter2");
    EXPECT_EQ(asked, 4);
}

// A job that stops while its question is on screen closes the app's window as Cancel, through the
// presenter (Presenter::close), on the UI thread, and the worker goes at once.
TEST(Ask, AStopClosesTheAppsQuestionWindow)
{
    std::atomic<bool> closed{ false }, onScreen{ false };
    HWND closedWindow = nullptr;
    const HWND window = TestQuestionWindow();
    ask::Presenter presenter;
    presenter.choose = [&](HWND, const ask::Question&, const std::function<void(HWND)>& shown) {
        shown(window);
        onScreen = true;
        PumpUiUntil(closed, 5000);   // the window's own loop, until it is closed
        return closed ? ask::kCancel : 1;
    };
    presenter.close = [&](HWND w) {
        closedWindow = w;
        closed = true;
    };
    ask::InstallUi(presenter);
    std::stop_source stop;
    std::atomic<bool> done{ false };
    int answer = -5;
    std::jthread worker([&] {
        answer = ask::Choose(Sample(), stop.get_token());
        done = true;
    });
    // Once the question is on screen, the job stops.
    std::jthread stopper([&] {
        for (int i = 0; i < 500 && !onScreen; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stop.request_stop();
    });
    PumpUiUntil(done);
    worker.join();
    std::atomic<bool> settled{ false };
    PumpUiUntil(settled, 100);
    ask::UninstallUi();
    EXPECT_TRUE(done);
    EXPECT_EQ(answer, ask::kCancel);
    EXPECT_TRUE(closed);
    EXPECT_EQ(closedWindow, window);
}

// A question the UI thread gets to only after its job has stopped: the window is closed as soon as it
// is shown, from the UI thread, and the worker had already gone.
TEST(Ask, AQuestionShownAfterItsJobStoppedClosesAtOnce)
{
    std::atomic<bool> closed{ false }, workerDone{ false };
    std::thread::id closedOn;
    const HWND window = TestQuestionWindow();
    std::stop_source stop;
    ask::Presenter presenter;
    presenter.choose = [&](HWND, const ask::Question&, const std::function<void(HWND)>& shown) {
        stop.request_stop();   // the job stops just before its window appears
        for (int i = 0; i < 500 && !workerDone; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        shown(window);
        PumpUiUntil(closed, 5000);
        return closed ? ask::kCancel : 1;
    };
    presenter.close = [&](HWND w) {
        closedOn = std::this_thread::get_id();
        if (w == window)
            closed = true;
    };
    ask::InstallUi(presenter);
    int answer = -5;
    std::jthread worker([&] {
        answer = ask::Choose(Sample(), stop.get_token());
        workerDone = true;
    });
    PumpUiUntil(closed);
    worker.join();
    ask::UninstallUi();
    EXPECT_EQ(answer, ask::kCancel);
    EXPECT_TRUE(closed);
    EXPECT_EQ(closedOn, std::this_thread::get_id()) << "closed on the UI thread";
}

// Quitting (UninstallUi, on the UI thread) while a question is open closes its window as Cancel, and
// the worker gets Cancel.
TEST(Ask, QuittingClosesAnOpenQuestion)
{
    std::atomic<bool> closed{ false }, done{ false };
    const HWND window = TestQuestionWindow();
    ask::Presenter presenter;
    presenter.choose = [&](HWND, const ask::Question&, const std::function<void(HWND)>& shown) {
        shown(window);
        ask::UninstallUi();   // Quit, chosen while the question is on screen
        PumpUiUntil(closed, 5000);
        return closed ? ask::kCancel : 1;
    };
    presenter.close = [&](HWND w) { closed = closed || w == window; };
    ask::InstallUi(presenter);
    int answer = -5;
    std::jthread worker([&] {
        answer = ask::Choose(Sample(), {});
        done = true;
    });
    PumpUiUntil(done);
    worker.join();
    EXPECT_TRUE(closed);
    EXPECT_EQ(answer, ask::kCancel);
    EXPECT_EQ(ask::Choose(Sample(), {}), 2) << "no one to ask any more";
}

// What the question window says for a password, the same in every platform's window.
TEST(Ask, ThePasswordWindowsWords)
{
    EXPECT_EQ(ask::PasswordText({ L"Archive", L"holiday photos.zip", false }), L"holiday photos.zip is protected. Enter its password to open it.");
    EXPECT_EQ(std::wstring(ask::kPasswordHeading), L"Password needed");
    EXPECT_EQ(std::wstring(ask::kPasswordWrong), L"That password didn’t work. Try again.");
    EXPECT_EQ(std::wstring(ask::kPasswordOpen), L"Open");
}
