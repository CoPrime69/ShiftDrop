// Windows' side of QuestionUi.h: the Win32 calls that were in Ask.cpp, moved unchanged. Calls reach
// the UI thread through a message-only window; the platform's own question windows are a TaskDialog
// with command links and a small password box from an in-memory dialog template. Only what they are
// handed changed: a posted call is a function, and the dialogs get the password and who wants their
// window through PasswordBox and `shown` instead of Ask's request.
#include "platform/QuestionUi.h"
#include "Log.h"
#include "resource.h"

#include <windows.h>
#include <commctrl.h>

#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sd::platform
{
    namespace
    {
        using ask::kCancel;

        constexpr UINT kAskMessage = WM_APP + 1;
        constexpr wchar_t kWindowClass[] = L"ShiftDropAsk";

        std::mutex g_mutex;
        HWND g_window = nullptr;   // the message-only window on the UI thread

        LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            if (message == kAskMessage)
            {
                std::unique_ptr<std::function<void()>> call(reinterpret_cast<std::function<void()>*>(lParam));
                (*call)();
                return 0;
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }

        // ---- The choice: a TaskDialog with command links ----------------------------------------

        HRESULT CALLBACK ChoiceCallback(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR data)
        {
            if (notification == TDN_CREATED)
                (*reinterpret_cast<const std::function<void(HWND)>*>(data))(dialog);
            return S_OK;
        }

        // TaskDialogIndirect is only in Common Controls 6, which the app's manifest selects: looked up
        // once at run time, as a static import would stop the test runner (no manifest) from loading.
        using TaskDialogFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
        TaskDialogFn TaskDialog()
        {
            static const auto fn = [] {
                const HMODULE comctl = LoadLibraryW(L"comctl32.dll");
                return comctl ? reinterpret_cast<TaskDialogFn>(reinterpret_cast<void*>(GetProcAddress(comctl, "TaskDialogIndirect"))) : nullptr;
            }();
            return fn;
        }

        // Shows `q` as command links and Cancel; returns the id picked, or kCancel. With an `owner` it
        // opens over that window; without one it has its own taskbar button (a job's question may come
        // while the user is elsewhere) and `callback` places it.
        int ShowChoice(const ask::Question& q, HWND owner, PFTASKDIALOGCALLBACK callback, LONG_PTR data)
        {
            std::vector<std::wstring> texts;
            for (const auto& c : q.choices)
                texts.push_back(c.note.empty() ? c.label : c.label + L"\n" + c.note);
            std::vector<TASKDIALOG_BUTTON> buttons;
            for (size_t i = 0; i < q.choices.size(); ++i)
                buttons.push_back({ q.choices[i].id, texts[i].c_str() });

            TASKDIALOGCONFIG config{ sizeof(config) };
            config.hwndParent = owner;
            config.hInstance = GetModuleHandleW(nullptr);
            config.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | (owner ? TDF_POSITION_RELATIVE_TO_WINDOW : 0);
            config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
            config.pszWindowTitle = q.title.c_str();
            config.pszMainInstruction = q.heading.c_str();
            config.pszContent = q.text.empty() ? nullptr : q.text.c_str();
            config.cButtons = static_cast<UINT>(buttons.size());
            config.pButtons = buttons.data();
            config.nDefaultButton = q.choices.empty() ? IDCANCEL : q.choices.front().id;
            config.pfCallback = callback;
            config.lpCallbackData = data;
            const auto taskDialog = TaskDialog();
            int picked = kCancel;
            if (!taskDialog || FAILED(taskDialog(&config, &picked, nullptr, nullptr)))
            {
                log::Warn(L"ask: cannot show \"{}\"", q.heading);
                return kCancel;
            }
            for (const auto& c : q.choices)
                if (c.id == picked)
                    return picked;
            return kCancel;
        }

        // ---- The password box: a tiny dialog from an in-memory template ---------------------------

        constexpr int kTextId = 100, kLabelId = 101, kEditId = 102, kNoteId = 103;

        // DLGTEMPLATE and DLGITEMTEMPLATE records, laid out as Windows reads them (WORD units,
        // each item DWORD aligned).
        class DialogTemplate
        {
        public:
            void Begin(DWORD style, DWORD exStyle, WORD items, short cx, short cy, const wchar_t* font, WORD points)
            {
                Dword(style);
                Dword(exStyle);
                m_words.push_back(items);
                Shorts({ 0, 0, cx, cy });
                m_words.push_back(0);   // no menu
                m_words.push_back(0);   // the standard dialog class
                Text(L"");              // the title is set in WM_INITDIALOG
                m_words.push_back(points);
                Text(font);
            }
            void Item(DWORD style, short x, short y, short cx, short cy, WORD id, WORD atom, const wchar_t* text)
            {
                if (m_words.size() % 2)
                    m_words.push_back(0);
                Dword(style | WS_CHILD | WS_VISIBLE);
                Dword(0);
                Shorts({ x, y, cx, cy });
                m_words.push_back(id);
                m_words.push_back(0xFFFF);
                m_words.push_back(atom);
                Text(text);
                m_words.push_back(0);   // no creation data
            }
            const DLGTEMPLATE* Get() const { return reinterpret_cast<const DLGTEMPLATE*>(m_words.data()); }

        private:
            void Dword(DWORD v)
            {
                m_words.push_back(LOWORD(v));
                m_words.push_back(HIWORD(v));
            }
            void Shorts(std::initializer_list<short> values)
            {
                for (short v : values)
                    m_words.push_back(static_cast<WORD>(v));
            }
            void Text(const wchar_t* s)
            {
                for (; *s; ++s)
                    m_words.push_back(static_cast<WORD>(*s));
                m_words.push_back(0);
            }
            std::vector<WORD> m_words;
        };

        // What the password box works on: the request, where the password goes, and who wants the
        // window once it exists.
        struct PasswordBox
        {
            const ask::PasswordRequest* request;
            Secret* secret;
            const std::function<void(HWND)>* shown;
        };

        // Overwrites what the edit control holds before it goes, as far as its API allows: the
        // control's own buffer is freed with the dialog.
        void WipeEdit(HWND dialog)
        {
            const HWND edit = GetDlgItem(dialog, kEditId);
            const int length = GetWindowTextLengthW(edit);
            if (length > 0)
                SetWindowTextW(edit, std::wstring(static_cast<size_t>(length), L' ').c_str());
            SetWindowTextW(edit, L"");
        }

        INT_PTR CALLBACK PasswordProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* r = reinterpret_cast<PasswordBox*>(GetWindowLongPtrW(dialog, DWLP_USER));
            switch (message)
            {
            case WM_INITDIALOG:
            {
                r = reinterpret_cast<PasswordBox*>(lParam);
                SetWindowLongPtrW(dialog, DWLP_USER, lParam);
                const auto& p = *r->request;
                SetWindowTextW(dialog, p.title.c_str());
                const auto text = p.wrong ? std::format(L"That password didn't work for {}. Try again.", p.file)
                                          : std::format(L"{} is protected with a password.", p.file);
                SetDlgItemTextW(dialog, kTextId, text.c_str());
                SendDlgItemMessageW(dialog, kEditId, EM_LIMITTEXT, Secret::kCapacity, 0);
                EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
                if (*r->shown)
                    (*r->shown)(dialog);
                SetFocus(GetDlgItem(dialog, kEditId));
                return FALSE;   // the focus is set
            }
            case WM_COMMAND:
                switch (LOWORD(wParam))
                {
                case kEditId:
                    if (HIWORD(wParam) == EN_CHANGE)
                        EnableWindow(GetDlgItem(dialog, IDOK), GetWindowTextLengthW(GetDlgItem(dialog, kEditId)) > 0);
                    return TRUE;
                case IDOK:
                {
                    // Straight from the control into the secret: no other copy is made.
                    const int n = GetDlgItemTextW(dialog, kEditId, r->secret->Buffer(), static_cast<int>(Secret::kCapacity + 1));
                    r->secret->SetSize(n > 0 ? static_cast<size_t>(n) : 0);
                    WipeEdit(dialog);
                    EndDialog(dialog, r->secret->empty() ? IDCANCEL : IDOK);
                    return TRUE;
                }
                case IDCANCEL:
                    WipeEdit(dialog);
                    EndDialog(dialog, IDCANCEL);
                    return TRUE;
                }
                break;
            }
            return FALSE;
        }
    }

    bool StartUiCalls()
    {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = &WindowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kWindowClass;
        RegisterClassExW(&wc);
        const HWND window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        if (!window)
            log::Warn(L"ask: cannot create the question window ({}); jobs will not ask", GetLastError());
        std::scoped_lock lock(g_mutex);
        g_window = window;
        return window != nullptr;
    }

    void StopUiCalls()
    {
        HWND window = nullptr;
        {
            std::scoped_lock lock(g_mutex);
            window = g_window;
            g_window = nullptr;
        }
        if (window)
            DestroyWindow(window);
    }

    bool PostToUi(std::function<void()> call)
    {
        HWND window = nullptr;
        {
            std::scoped_lock lock(g_mutex);
            window = g_window;
        }
        auto message = std::make_unique<std::function<void()>>(std::move(call));
        if (!window || !PostMessageW(window, kAskMessage, 0, reinterpret_cast<LPARAM>(message.get())))
            return false;
        message.release();   // the window owns it now
        return true;
    }

    void CloseQuestionWindow(HWND window, bool taskDialog)
    {
        if (!taskDialog)
            PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
        else
            PostMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
    }

    // Puts it in the middle of the monitor the mouse is on (the user just dropped there) and in front,
    // with the app's icon on its title bar.
    void PresentQuestionWindow(HWND dialog)
    {
        POINT cursor{};
        GetCursorPos(&cursor);
        MONITORINFO mi{ sizeof(mi) };
        RECT box{};
        if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi) && GetWindowRect(dialog, &box))
        {
            const RECT& work = mi.rcWork;
            const int w = box.right - box.left, h = box.bottom - box.top;
            SetWindowPos(dialog, nullptr, work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 3, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        if (const auto icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                            GetSystemMetrics(SM_CYSMICON), LR_SHARED)))
            SendMessageW(dialog, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        // A job's question comes from a background app; when Windows won't bring it forward, its
        // taskbar button flashes instead.
        SetForegroundWindow(dialog);
    }

    int ShowQuestionChoices(const ask::Question& question, HWND owner, const std::function<void(HWND)>& shown)
    {
        if (!shown)
            return ShowChoice(question, owner, nullptr, 0);
        return ShowChoice(question, owner, &ChoiceCallback, reinterpret_cast<LONG_PTR>(&shown));
    }

    int ShowPasswordBox(const ask::PasswordRequest& request, Secret& password, const std::function<void(HWND)>& shown)
    {
        PasswordBox box{ &request, &password, &shown };
        // Dialog units; Windows scales the dialog for the monitor's DPI (per-monitor v2).
        DialogTemplate t;
        // No owner and WS_EX_APPWINDOW: a taskbar button of its own, like the choices.
        t.Begin(DS_SETFONT | DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_APPWINDOW, 6, 232, 92, L"Segoe UI", 9);
        t.Item(SS_LEFT | SS_NOPREFIX, 10, 9, 212, 18, kTextId, 0x0082, L"");
        t.Item(SS_LEFT, 10, 32, 50, 9, kLabelId, 0x0082, L"&Password:");
        t.Item(ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 10, 43, 212, 13, kEditId, 0x0081, L"");
        t.Item(SS_LEFT, 10, 59, 212, 9, kNoteId, 0x0082, L"It is used for this file only and never saved.");
        t.Item(BS_DEFPUSHBUTTON | WS_TABSTOP, 118, 72, 50, 14, IDOK, 0x0080, L"OK");
        t.Item(BS_PUSHBUTTON | WS_TABSTOP, 172, 72, 50, 14, IDCANCEL, 0x0080, L"Cancel");
        const INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), t.Get(), nullptr, &PasswordProc, reinterpret_cast<LPARAM>(&box));
        if (result == -1)
            log::Warn(L"ask: cannot show the password box ({})", GetLastError());
        return result == IDOK ? IDOK : kCancel;
    }
}
