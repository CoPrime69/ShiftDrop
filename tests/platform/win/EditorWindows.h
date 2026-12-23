#pragma once
// The windows on the editors' frame, driven by the tests: their messages as Windows would send them, what
// they show as recorded pictures (Pictures.h), and what they did as a recorded list (pictures/<set>/*.txt).
#include "EditorFrame.h"
#include "Pictures.h"
#include "TestUtil.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace sd
{
    // EditorFrame's friend: draws a window's content on a target of the test's.
    struct EditorPictures
    {
        static HRESULT Draw(HWND hwnd, bool dark, test::Picture& out)
        {
            auto& frame = *reinterpret_cast<EditorFrame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            frame.SetPalette(theme::MakeEditorColors(dark, accent::Preset(accent::Choice::Tide)));
            const auto size = frame.ClientDip();
            const SIZE px{ std::lround(size.width * frame.Scale()), std::lround(size.height * frame.Scale()) };
            return test::DrawPicture(frame.m_d2d.Get(), px, out, [&](ID2D1RenderTarget* target) {
                const float dpi = 96.f * frame.Scale();
                target->SetDpi(dpi, dpi);
                frame.SetTarget(target);
                ++frame.m_generation;   // its bitmaps are another target's
                target->Clear(frame.Theme().window);
                frame.Paint(target, size);
                frame.SetTarget(frame.m_rt.Get());
                ++frame.m_generation;
            });
        }
    };
}

namespace sd::test
{
    using Log = std::vector<std::string>;

    // One of those windows, driven as Windows would, and the folder of `set` its pictures are in.
    class EditorWindow
    {
    public:
        // The one `open` shows.
        EditorWindow(const wchar_t* set, const std::function<bool()>& open) : m_set(set)
        {
            if (open())
                Find();
        }
        // The one that shows now, such as one this thread's other windows opened.
        explicit EditorWindow(const wchar_t* set) : m_set(set) { Find(); }
        ~EditorWindow()
        {
            if (Open())
                SendMessageW(m_hwnd, WM_CLOSE, 0, 0);
            BYTE up[256]{};
            SetKeyboardState(up);
        }
        EditorWindow(const EditorWindow&) = delete;
        EditorWindow& operator=(const EditorWindow&) = delete;

        bool Open() const { return m_hwnd && IsWindow(m_hwnd); }

        // At `dpi`, `width` x `height` DIPs inside.
        void Size(float width, float height, UINT dpi = 96)
        {
            m_scale = static_cast<float>(dpi) / 96.f;
            RECT client{}, outer{};
            GetClientRect(m_hwnd, &client);
            GetWindowRect(m_hwnd, &outer);
            RECT r{ 0, 0, std::lround(width * m_scale) + (outer.right - outer.left) - client.right, std::lround(height * m_scale) + (outer.bottom - outer.top) - client.bottom };
            SendMessageW(m_hwnd, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&r));
            GetClientRect(m_hwnd, &client);
            ASSERT_EQ(client.right, std::lround(width * m_scale));
            ASSERT_EQ(client.bottom, std::lround(height * m_scale));
            // Painted once at least, as any window that is seen has been.
            RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }

        // Runs what is waiting for this thread, but not the PC's own mouse.
        void Run()
        {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
                if (!(m.message >= WM_MOUSEFIRST && m.message <= WM_MOUSELAST) && m.message != WM_MOUSELEAVE)
                    DispatchMessageW(&m);
        }
        void Until(const std::function<bool()>& done)
        {
            const auto end = GetTickCount64() + 20000;
            while (!done())
            {
                Run();
                if (done())
                    return;
                if (GetTickCount64() > end)
                {
                    ADD_FAILURE() << "it never came";
                    return;
                }
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
            }
        }

        Picture Shown(bool dark = false)
        {
            Picture p;
            EXPECT_TRUE(SUCCEEDED(EditorPictures::Draw(m_hwnd, dark, p)));
            return p;
        }
        // Until each of these parts (DIPs) looks other than it does now: what a worker made has come.
        void UntilDrawn(const std::vector<D2D1_RECT_F>& parts)
        {
            const Picture before = Shown();
            Until([&] {
                const Picture now = Shown();
                return std::all_of(parts.begin(), parts.end(), [&](const D2D1_RECT_F& r) {
                    for (UINT y = static_cast<UINT>(r.top * m_scale); y < static_cast<UINT>(r.bottom * m_scale); ++y)
                        for (UINT x = static_cast<UINT>(r.left * m_scale); x < static_cast<UINT>(r.right * m_scale); ++x)
                        {
                            const size_t i = (static_cast<size_t>(y) * now.w + x) * 4;
                            if (memcmp(&now.px[i], &before.px[i], 4) != 0)
                                return true;
                        }
                    return false;
                });
            });
        }
        void Check(const wchar_t* name, bool dark = false)
        {
            CheckPicture(m_set, name, [&](Picture& out) { return EditorPictures::Draw(m_hwnd, dark, out); });
        }

        // ---- The mouse and the keyboard (DIPs) ----
        LPARAM At(float x, float y) const { return MAKELPARAM(std::lround(x * m_scale), std::lround(y * m_scale)); }
        void Send(UINT message, WPARAM w = 0, LPARAM l = 0) { SendMessageW(m_hwnd, message, w, l); }
        void Move(float x, float y) { Send(WM_MOUSEMOVE, 0, At(x, y)); }
        void Down(float x, float y) { Send(WM_LBUTTONDOWN, MK_LBUTTON, At(x, y)); }
        void Up(float x, float y) { Send(WM_LBUTTONUP, 0, At(x, y)); }
        void Click(float x, float y)
        {
            Move(x, y);
            Down(x, y);
            if (Open())
                Up(x, y);
        }
        void Wheel(float x, float y, int notches)
        {
            POINT p{ std::lround(x * m_scale), std::lround(y * m_scale) };
            ClientToScreen(m_hwnd, &p);
            Send(WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(static_cast<short>(notches * WHEEL_DELTA))), MAKELPARAM(p.x, p.y));
        }
        void Key(UINT vk, bool ctrl = false, bool shift = false)
        {
            BYTE keys[256]{};
            keys[VK_CONTROL] = ctrl ? 0x80 : 0;
            keys[VK_SHIFT] = shift ? 0x80 : 0;
            SetKeyboardState(keys);
            Send(WM_KEYDOWN, vk);
            if (Open())
                Send(WM_KEYUP, vk);
            BYTE up[256]{};
            SetKeyboardState(up);
        }
        void AltKey(UINT vk)
        {
            BYTE keys[256]{};
            keys[VK_MENU] = 0x80;
            SetKeyboardState(keys);
            Send(WM_SYSKEYDOWN, vk, 1 << 29);
            BYTE up[256]{};
            SetKeyboardState(up);
        }
        void ClickWith(UINT modifier, float x, float y)
        {
            BYTE keys[256]{};
            keys[modifier] = 0x80;
            SetKeyboardState(keys);
            Click(x, y);
            BYTE up[256]{};
            SetKeyboardState(up);
        }
        void DoubleClick(float x, float y)
        {
            Click(x, y);
            Send(WM_LBUTTONDBLCLK, MK_LBUTTON, At(x, y));
            Up(x, y);
        }
        // What `open` shows a menu with: its items, a list for it and for each submenu that opens, and the
        // keys it gets once it is up ("" for none); a menu that stays up is closed.
        std::vector<std::string> Menu(const std::function<void()>& open, std::vector<std::vector<UINT>> keys)
        {
            s_menu = { {}, std::move(keys) };
            // Out of the way: a menu that opens under the PC's own mouse has that item picked, and the arrow keys go
            // on from there.
            SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1);
            const auto late = SetTimer(nullptr, 0, 10000, [](HWND, UINT, UINT_PTR, DWORD) {
                ADD_FAILURE() << "the menu stayed up";
                EndMenu();
            });
            open();
            KillTimer(nullptr, late);
            MSG left;   // keys it closed before it took: they are not the next one's
            while (PeekMessageW(&left, m_hwnd, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE))
                ;
            return std::move(s_menu.items);
        }
        void RightClick(float x, float y)
        {
            Send(WM_RBUTTONDOWN, MK_RBUTTON, At(x, y));
            POINT p{ std::lround(x * m_scale), std::lround(y * m_scale) };
            ClientToScreen(m_hwnd, &p);
            Send(WM_CONTEXTMENU, reinterpret_cast<WPARAM>(m_hwnd), MAKELPARAM(p.x, p.y));
        }
        HWND Handle() const { return m_hwnd; }
        void Type(std::wstring_view text)
        {
            for (const wchar_t ch : text)
                Send(WM_CHAR, ch);
        }

    private:
        void Find()
        {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM self) -> BOOL {
                wchar_t name[64]{};
                GetClassNameW(hwnd, name, 64);
                if (!std::wstring_view(name).ends_with(L".Editor") || !IsWindowVisible(hwnd) || GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&EditorWindow::Proc))
                    return TRUE;
                reinterpret_cast<EditorWindow*>(self)->m_hwnd = hwnd;
                return FALSE;
            }, reinterpret_cast<LPARAM>(this));
            if (m_hwnd)
                s_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&EditorWindow::Proc)));
        }
        static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
        {
            const LRESULT result = CallWindowProcW(s_proc, hwnd, message, w, l);
            if (message == WM_GETMINMAXINFO)
                reinterpret_cast<MINMAXINFO*>(l)->ptMaxTrackSize = { 4000, 4000 };   // larger than CI's screen too
            if (message == WM_INITMENUPOPUP)
                MenuShown(hwnd, reinterpret_cast<HMENU>(w));
            return result;
        }
        static void MenuShown(HWND hwnd, HMENU menu)
        {
            std::string items;
            for (int i = 0; i < GetMenuItemCount(menu); ++i)
            {
                wchar_t text[200]{};
                MENUITEMINFOW info{ sizeof(info) };
                info.fMask = MIIM_STRING | MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU;
                info.dwTypeData = text;
                info.cch = static_cast<UINT>(std::size(text));
                GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info);
                items += info.fType & MFT_SEPARATOR ? std::string("---") : Narrow(text) + (info.fState & MFS_GRAYED ? " (grey)" : "") + (info.hSubMenu ? " >" : "");
                items += "; ";
            }
            std::replace(items.begin(), items.end(), '\t', ' ');
            s_menu.items.push_back(items);
            const size_t n = s_menu.items.size() - 1;
            for (const UINT key : n < s_menu.keys.size() ? s_menu.keys[n] : std::vector<UINT>{ VK_ESCAPE })
                PostMessageW(hwnd, WM_KEYDOWN, key, 0);
        }
        struct MenuLog
        {
            std::vector<std::string> items;
            std::vector<std::vector<UINT>> keys;
        };
        static inline MenuLog s_menu;
        static inline WNDPROC s_proc = nullptr;
        const wchar_t* m_set;
        HWND m_hwnd = nullptr;
        float m_scale = 1.f;
    };

    // What the window did, compared with what it did when it was recorded.
    inline void CheckLog(const std::wstring& set, const std::wstring& name, const Log& log)
    {
        std::string text;
        for (const auto& line : log)
            text += line + "\n";
        const auto in = [&](const std::wstring& folder) {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(folder) / set, ec);
            return (std::filesystem::path(folder) / set / (name + L".txt")).wstring();
        };
        if (const auto record = Variable(L"SHIFTDROP_RECORD_PICTURES"); !record.empty())
        {
            WriteText(in(record), text);
            return;
        }
        std::string then = ReadAll((std::filesystem::path(SHIFTDROP_PICTURES) / set / (name + L".txt")).wstring());
        std::erase(then, '\r');
        EXPECT_EQ(text, then);
        if (const auto different = Variable(L"SHIFTDROP_DIFFERENT_PICTURES"); text != then && !different.empty())
            WriteText(in(different), text);
    }
}
