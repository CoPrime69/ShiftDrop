#pragma once
#include "Ask.h"
#include "Secret.h"
#include "platform/WinTypes.h"

#include <functional>

// What Ask.cpp needs from the platform to show a job's question on the UI thread: a way to hand a call
// to that thread, and the platform's own windows for a question when the app gives none of its own
// (ask::Presenter). Windows' bodies are the Win32 calls that were in Ask.cpp (platform/win); Linux has
// no windows of its own here, as its app always gives a presenter (platform/linux).
namespace sd::platform
{
    // Starts delivering PostToUi's calls to the thread that calls this (the UI thread). False when it
    // can't: jobs then ask no one.
    bool StartUiCalls();
    // Stops it; calls not delivered yet are dropped.
    void StopUiCalls();
    // Runs `call` on the UI thread later, never at once; false (and `call` dropped) when calls are not
    // being delivered. Any thread.
    bool PostToUi(std::function<void()> call);

    // Closes a question's window as Cancel, from any thread, without waiting: one the app's presenter
    // or the password box made (`taskDialog` false), or the TaskDialog (true).
    void CloseQuestionWindow(HWND window, bool taskDialog);
    // A question's window has opened: put it where the user is looking, in front, with the app's icon.
    void PresentQuestionWindow(HWND window);

    // The platform's own question windows, for when the app has none: the choices as command links
    // with Cancel, over `owner` (or with a taskbar button of their own); a choice's id or kCancel.
    // `shown`, when set, gets the window once it exists.
    int ShowQuestionChoices(const ask::Question& question, HWND owner, const std::function<void(HWND)>& shown);
    // A small box with a masked field, OK and Cancel: IDOK with what was typed put straight into
    // `password` (no other copy), or kCancel.
    int ShowPasswordBox(const ask::PasswordRequest& request, Secret& password, const std::function<void(HWND)>& shown);
}
