#include "shelf/ShelfWindow.h"
#include "Brand.h"
#include "DropDescription.h"
#include "DropTarget.h"
#include "ErrorText.h"
#include "FileActions.h"
#include "FileMove.h"
#include "Log.h"
#include "PathUtil.h"
#include "UiThread.h"
#include "Utf.h"
#include "VirtualDrop.h"
#include "shelf/Carry.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;
using namespace sd::theme;
using sd::shelf::Box;
using sd::shelf::Edge;
using sd::shelf::Hit;
using sd::shelf::Part;

namespace sd
{
    namespace
    {
        constexpr wchar_t kClassName[] = L"" SD_NAME L".Shelf";
        Shelf* g_shelf = nullptr;   // for OnForeground, which has no context of its own; one shelf per app

        // A window someone can see: shown, not minimised and not cloaked (a suspended Store app, a
        // window on another virtual desktop).
        bool Showing(HWND hwnd)
        {
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
                return false;
            DWORD cloaked = 0;
            return FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
        }

        // Windows' own passing UI the shelf stays under: menus, tooltips, Start, search, Alt+Tab, the
        // notification centre and the taskbar's pop-ups. Another app's always-on-top window is not one.
        bool PassingUi(HWND hwnd)
        {
            if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
                return true;
            wchar_t name[64]{};
            GetClassNameW(hwnd, name, ARRAYSIZE(name));
            for (const wchar_t* shell : { L"#32768", L"Windows.UI.Core.CoreWindow", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                          L"XamlExplorerHostIslandWindow", L"MultitaskingViewFrame", L"ForegroundStaging",
                                          L"TopLevelWindowForOverflowXamlIsland" })
                if (wcscmp(name, shell) == 0)
                    return true;
            return false;
        }

        constexpr UINT kMsgRun = WM_APP + 1;         // lParam: std::function<void()>*, owned by the receiver
        constexpr UINT kMsgClipboard = WM_APP + 3;   // lParam: ClipboardJob*
        constexpr UINT kMsgKeep = WM_APP + 4;        // lParam: KeepJob*
        constexpr UINT_PTR kTimerFrame = 1;
        constexpr UINT_PTR kTimerFold = 2;
        constexpr UINT_PTR kTimerCheck = 3;
        constexpr UINT_PTR kTimerTop = 4;
        constexpr UINT kTopMs = 500;   // how soon it comes back above an always-on-top window that opened

        constexpr float kPadDip = 26.f;       // shadow room around the panel
        constexpr UINT kCheckMs = 4000;       // files that disappeared are dropped this often

        // The header buttons, which have tooltips with their Part for an id, and the ids of a row's buttons'.
        constexpr Part kHeaderButtons[] = { Part::DropDown, Part::Pin, Part::Clear, Part::Close };
        constexpr UINT_PTR kRowTipBase = 100;

        // Only a definite "not there" drops an item; an unplugged network drive or a locked file keeps it.
        bool IsGoneError(DWORD error)
        {
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }
    }

    struct Shelf::ClipboardJob
    {
        std::vector<std::wstring> files;
        DWORD sequence = 0;   // the clipboard as we left it; anything newer wins
        shelf::ClipboardImage image;
        bool ok = false;
    };

    // Files dragged out of a browser or a mail app onto the shelf, saved in the drag's drop folder and
    // waiting to be kept somewhere lasting (the drop folder goes with `drop`).
    struct Shelf::KeepJob
    {
        std::shared_ptr<VirtualDrop> drop;
        std::vector<std::wstring> saved;
        std::wstring error;
    };

    Shelf::Shelf(HINSTANCE instance, std::wstring storePath) : ShelfCore(std::move(storePath)), m_instance(instance)
    {
    }

    Shelf::~Shelf()
    {
        if (m_foregroundHook)
            UnhookWinEvent(m_foregroundHook);
        if (g_shelf == this)
            g_shelf = nullptr;
        if (m_hwnd)
            Save();   // on exit, so it comes back where it was left
        SetInstantFileAction("file.float", nullptr);
        m_worker.reset();   // joins: nothing posts to the window after this
        if (m_registered && m_hwnd)
            RevokeDragDrop(m_hwnd.get());
        m_hwnd.reset();
    }

    bool Shelf::Create()
    {
        // Not WS_EX_NOACTIVATE: a click gives it the keyboard. WS_EX_TOOLWINDOW keeps it off the
        // taskbar and out of Alt+Tab.
        m_hwnd.reset(CreatePanel(m_instance, kClassName, WndProc, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"" SD_NAME L" Float shelf", this,
                                 IDC_ARROW, CS_DBLCLKS));
        if (!m_hwnd || !InitGraphics())
        {
            log::Error(L"shelf: could not create the window");
            return false;
        }
        m_painter = std::make_unique<D2DPainter>(m_d2d.Get(), m_dwrite.Get(), m_textFamily, m_iconFamily);
        m_worker = std::make_unique<JobQueue>(1, JobQueue::Apartment::Sta);   // shell thumbnails want an STA
        g_shelf = this;
        m_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground, 0, 0,
                                           WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        // The app's drop target, as the wheel has: CF_HDROP and a browser's or mail app's virtual files.
        m_dropTarget = Microsoft::WRL::Make<DropTarget>(m_hwnd.get(), static_cast<IDropSink*>(this), MakeDragImageHelper());
        if (const HRESULT hr = RegisterDragDrop(m_hwnd.get(), m_dropTarget.Get()); SUCCEEDED(hr))
            m_registered = true;
        else
            log::Warn(L"shelf: RegisterDragDrop failed ({}); files reach it only through the wheel", HexCode(hr));

        // The header buttons' names, as tooltips (the text is asked for when one shows: TTN_GETDISPINFO).
        m_tips = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT,
                                 CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd.get(), nullptr, m_instance, nullptr);
        if (m_tips)
        {
            std::vector<UINT_PTR> ids;
            for (const Part part : kHeaderButtons)
                ids.push_back(static_cast<UINT_PTR>(part));
            for (size_t k = 0; k < std::size(shelf::kRowButtons); ++k)
                ids.push_back(kRowTipBase + k);   // the hovered row's buttons
            for (const UINT_PTR id : ids)
            {
                TTTOOLINFOW tool{ sizeof(tool) };
                tool.uFlags = TTF_SUBCLASS;   // it watches the shelf's mouse messages itself
                tool.hwnd = m_hwnd.get();
                tool.uId = id;
                tool.lpszText = LPSTR_TEXTCALLBACKW;
                SendMessageW(m_tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
            }
        }

        SetInstantFileAction("file.float", [this](const std::vector<std::wstring>& files, HWND) { return Float(files); });
        Restore();
        return true;
    }

    void Shelf::SetAppearance(const Appearance& appearance)
    {
        m_appearance = appearance;
        if (m_visible)
        {
            Refresh();
            Animate();
        }
    }

    HMONITOR Shelf::SavedMonitor() const
    {
        struct Found
        {
            std::vector<HMONITOR> monitors;
            std::vector<shelf::Screen> screens;
        } found;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Found*>(data);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(monitor, &mi))
            {
                f.monitors.push_back(monitor);
                f.screens.push_back({ Box{ static_cast<float>(mi.rcWork.left), static_cast<float>(mi.rcWork.top), static_cast<float>(mi.rcWork.right),
                                           static_cast<float>(mi.rcWork.bottom) },
                                      mi.szDevice });
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&found));
        if (!m_place || found.monitors.empty())
            return MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        return found.monitors[shelf::PickScreen(found.screens, *m_place)];
    }

    // ---- Files: the worker's part, and Carry.h's ---------------------------------------------------

    void Shelf::Post(std::function<void()> run)
    {
        PostOwned(m_hwnd.get(), kMsgRun, std::make_unique<std::function<void()>>(std::move(run)));
    }

    Shelf::FileLook Shelf::LookAt(const std::wstring& path, unsigned px, std::stop_token stop) const
    {
        FileLook look;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        {
            look.folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            look.size = FileSizeOf(data);
            if (!stop.stop_requested())
                look.pixels = ShellThumbnail(path, px);
        }
        else
        {
            look.exists = !IsGoneError(GetLastError());
        }
        return look;
    }

    bool Shelf::IsGone(const std::wstring& path) const
    {
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && IsGoneError(GetLastError());
    }

    void Shelf::Open(const std::vector<std::wstring>& files)
    {
        shelf::OpenFiles(files);
    }

    void Shelf::ShowInFolder(const std::vector<std::wstring>& files)
    {
        shelf::ShowInFolder(files);
    }

    void Shelf::DragOut(const std::vector<std::wstring>& files)
    {
        shelf::DragOut(m_hwnd.get(), files);
    }

    bool Shelf::ToClipboard(const std::vector<std::wstring>& files)
    {
        return shelf::PutOnClipboard(m_hwnd.get(), files, nullptr);
    }

    void Shelf::PictureToClipboard(const std::wstring& file)
    {
        // Until the picture is there a paste gets the file, which is what most apps want anyway.
        auto job = std::make_unique<ClipboardJob>();
        job->files = { file };
        job->sequence = GetClipboardSequenceNumber();
        m_worker->Submit([hwnd = m_hwnd.get(), job = std::shared_ptr<ClipboardJob>(std::move(job))](std::stop_token) mutable {
            std::wstring error;
            job->ok = SUCCEEDED(shelf::MakeClipboardImage(job->files[0], job->image, error));
            if (!job->ok)
                log::Info(L"shelf: no picture for the clipboard: {}", error);
            PostOwned(hwnd, kMsgClipboard, std::make_unique<ClipboardJob>(std::move(*job)));
        });
    }

    // ---- Drop target -----------------------------------------------------------------------------

    bool Shelf::OnDragEnter(const std::vector<std::wstring>& files, POINT)
    {
        if (m_draggingOut || files.empty())
            return false;   // our own drag out is never taken back
        KillTimer(m_hwnd.get(), kTimerFold);
        FilesOver(true);
        return true;
    }

    DWORD Shelf::OnDragOver(POINT, DWORD allowed)
    {
        return SafeEffect(allowed);   // copy, like the wheel: MOVE would make the source delete the file
    }

    void Shelf::OnDragLeave()
    {
        FilesOver(false);
    }

    void Shelf::OnDrop(const std::vector<std::wstring>& files, POINT)
    {
        m_dropHover = false;
        // Dragged out of a browser or a mail app: saved now, while the source still holds them, and
        // kept a moment later, after the drop (a folder may have to be picked; the source is waiting).
        if (auto dragged = files.empty() ? nullptr : VirtualDrop::Find(files.front()))
        {
            auto job = std::make_unique<KeepJob>();
            job->saved = dragged->Save({}, job->error);
            job->drop = std::move(dragged);
            PostOwned(m_hwnd.get(), kMsgKeep, std::move(job));
            Animate();
            return;
        }
        // Adding only lists the paths and asks for thumbnails, so the source is not kept waiting.
        Add(files);
    }

    void Shelf::OnKeep(std::unique_ptr<KeepJob> job)
    {
        // Kept where files dragged out of apps go (Settings: the Desktop, Downloads, or asked each time).
        std::vector<std::wstring> kept;
        std::wstring error = job->error;
        if (!job->saved.empty())
        {
            std::wstring folder = job->drop->OutputFolder();
            if (job->drop->AsksFolder() && !PickDestinationFolder(m_hwnd.get(), job->saved.size(), folder, L"Save"))
            {
                log::Info(L"shelf: no folder picked for the dropped file(s); nothing kept");
                return;
            }
            kept = KeepVirtualFiles(job->saved, folder, error);
        }
        if (kept.empty())
        {
            ShowNote(L"The dropped file could not be saved");
            log::Warn(L"shelf: dropped file(s) not kept: {}", error);
            return;
        }
        Add(kept);
    }

    // ---- Showing, hiding, folding -------------------------------------------------------------

    void Shelf::UseMonitor(HMONITOR monitor)
    {
        m_monitor = monitor;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(monitor, &mi);
        m_device = mi.szDevice;
        m_work = Box{ static_cast<float>(mi.rcWork.left), static_cast<float>(mi.rcWork.top), static_cast<float>(mi.rcWork.right),
                      static_cast<float>(mi.rcWork.bottom) };
        m_screen = Box{ static_cast<float>(mi.rcMonitor.left), static_cast<float>(mi.rcMonitor.top), static_cast<float>(mi.rcMonitor.right),
                        static_cast<float>(mi.rcMonitor.bottom) };
        const float scale = ScaleFor(monitor, m_appearance.size);
        if (scale != m_scale || m_fontScale == 0.f)   // 0: the first time
        {
            // Keep the panel's height in step with the new scale so it doesn't animate from the old one.
            m_h = m_h > 0.f ? m_h * scale / m_scale : 0.f;
            m_scale = scale;
            m_metrics = shelf::Metrics(scale);
            m_fontScale = scale;
            m_painter->SetScale(scale);
        }
        // Thumbnails at the size they are drawn; asked for again only if they would be too small.
        const auto px = static_cast<unsigned>(std::ceil(m_metrics.thumb));
        if (px > m_thumbPx)
        {
            m_thumbPx = px;
            for (auto& item : m_items)
                item.requested = false;
            RequestThumbnails();
        }
    }

    void Shelf::Refresh()
    {
        const bool place = !m_placed;
        if (place)
        {
            // Where the user left it, on that monitor or the nearest one; the first time (nothing
            // saved) on the screen the mouse is on.
            POINT cursor{};
            GetCursorPos(&cursor);
            UseMonitor(m_place ? SavedMonitor() : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST));
        }
        else
        {
            const POINT anchor{ static_cast<LONG>(m_x + 10.f), static_cast<LONG>(m_y + 10.f) };
            UseMonitor(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST));
        }
        m_palette = Current(m_appearance.style);
        m_controls = theme::EditorColors();
        m_motion = AnimationsOn();
        if (m_h <= 0.f)
            m_h = shelf::PanelHeight(m_metrics, Shape(Entries()));
        if (place)
        {
            // With nothing saved, shelf::Place's default: pinned to the right edge, a fifth of the way down.
            const shelf::Place to = m_place.value_or(shelf::Place{});
            const Box b = shelf::PlaceIn(to, m_work, m_metrics.width, m_h);
            m_edge = to.edge;
            m_x = b.left;
            m_y = b.top;
            m_placed = true;
        }
        // Back inside the (possibly changed) work area. Clamping here never changes the saved place:
        // only the user's own moves do.
        const Box rest = Expanded();
        m_x = rest.left;
        m_y = rest.top;
        if (!m_place && !m_moving)
            RememberPlace();
    }

    void Shelf::Appear()
    {
        SetTimer(m_hwnd.get(), kTimerCheck, kCheckMs, nullptr);
        SetTimer(m_hwnd.get(), kTimerTop, kTopMs, nullptr);
        Render();
        ShowWindow(m_hwnd.get(), SW_SHOWNOACTIVATE);
    }

    void Shelf::Leave()
    {
        KillTimer(m_hwnd.get(), kTimerCheck);
        KillTimer(m_hwnd.get(), kTimerTop);
        KillTimer(m_hwnd.get(), kTimerFold);
    }

    void CALLBACK Shelf::OnForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
    {
        if (g_shelf)
            g_shelf->StayOnTop();
    }

    void Shelf::StayOnTop()
    {
        const HWND hwnd = m_hwnd.get();
        if (!hwnd || !m_visible || m_hiding)
            return;
        if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)
            return;   // a drag: ShiftDrop's own wheel and top panel go above the shelf
        // Is any other app's window above it, where it is? Our own (a menu, a tooltip, the wheel) may be.
        RECT mine{};
        GetWindowRect(hwnd, &mine);
        const DWORD self = GetCurrentProcessId();
        bool covered = false;
        for (HWND above = GetWindow(hwnd, GW_HWNDPREV); above && !covered; above = GetWindow(above, GW_HWNDPREV))
        {
            DWORD process = 0;
            GetWindowThreadProcessId(above, &process);
            RECT theirs{}, both{};
            covered = process != self && Showing(above) && !PassingUi(above) && GetWindowRect(above, &theirs) &&
                      IntersectRect(&both, &mine, &theirs);
        }
        if (covered)
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    void Shelf::Animate()
    {
        if (!m_hwnd || !m_visible)
            return;
        m_frames.Start(m_hwnd.get(), kTimerFrame);
        Render();
    }

    void Shelf::FoldLater(unsigned ms)
    {
        SetTimer(m_hwnd.get(), kTimerFold, ms, nullptr);
    }

    void Shelf::OnFrame()
    {
        const bool moving = Advance(m_frames.Tick(GetTickCount64()));
        if (!m_visible)
        {
            ShowWindow(m_hwnd.get(), SW_HIDE);
            m_frames.Stop(m_hwnd.get(), kTimerFrame);
            return;
        }
        Render();
        if (!moving)
            m_frames.Stop(m_hwnd.get(), kTimerFrame);
    }

    // ---- Mouse and keyboard ----------------------------------------------------------------------

    POINT Shelf::ToScreen(LPARAM lParam) const
    {
        return POINT{ GET_X_LPARAM(lParam) + m_origin.x, GET_Y_LPARAM(lParam) + m_origin.y };
    }

    Hit Shelf::HitAt(POINT pt)
    {
        return ShelfCore::HitAt(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }

    void Shelf::OnMouseMove(POINT pt)
    {
        if (!m_tracking)
        {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd.get(), 0 };
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        m_mouseInside = true;
        KillTimer(m_hwnd.get(), kTimerFold);
        if (!m_wantOpen)
            WantOpen(true);

        if (m_pressed)
        {
            const bool beyond = std::abs(pt.x - m_pressPt.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(pt.y - m_pressPt.y) > GetSystemMetrics(SM_CYDRAG);
            // The title is the drop-down's button, and part of the header: dragged, it moves the shelf.
            if ((m_press.part == Part::Header || m_press.part == Part::DropDown) && !m_moving && beyond)
            {
                // Picked up by the header: it follows the mouse freely and pins (or not) when let go.
                const Box b = Expanded();
                m_moving = true;
                m_slideX = m_slideY = 0.f;
                m_grabX = static_cast<float>(m_pressPt.x) - b.left;
                m_grabY = static_cast<float>(m_pressPt.y) - b.top;
                m_edge = Edge::None;
            }
            if (m_moving)
            {
                m_x = static_cast<float>(pt.x) - m_grabX;
                m_y = static_cast<float>(pt.y) - m_grabY;
                if (const HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST); monitor != m_monitor)
                {
                    const float before = m_metrics.width;
                    UseMonitor(monitor);   // a different DPI changes the size; keep the grab point inside
                    m_grabX *= m_metrics.width / before;
                    m_grabY *= m_metrics.width / before;
                    m_x = static_cast<float>(pt.x) - m_grabX;
                    m_y = static_cast<float>(pt.y) - m_grabY;
                }
                Animate();
                return;
            }
            if ((m_press.part == Part::Item || m_press.part == Part::Footer) && beyond)
            {
                StartDragOut(Dragged());
                return;
            }
        }
        const Hit hover = HitAt(pt);
        if (!(hover == m_hover))
        {
            m_hover = hover;
            Animate();
        }
    }

    void Shelf::OnButtonDown(POINT pt, WPARAM)
    {
        if (Folded())
        {
            WantOpen(true);   // a click on the tab opens it
            return;
        }
        m_pressed = true;
        m_press = HitAt(pt);
        m_pressPt = pt;
        SetCapture(m_hwnd.get());
    }

    void Shelf::OnButtonUp(POINT pt, WPARAM keys)
    {
        const bool pressed = m_pressed, moving = m_moving;
        m_pressed = false;
        if (moving)
            EndMove();   // before ReleaseCapture, whose WM_CAPTURECHANGED would end it too
        ReleaseCapture();
        if (!pressed || moving)
            return;
        const Hit hit = HitAt(pt);
        if (!(hit == m_press))
            return;
        Click(hit, (keys & MK_CONTROL) != 0, (keys & MK_SHIFT) != 0);
    }

    void Shelf::OnDoubleClick(POINT pt)
    {
        const Hit hit = HitAt(pt);
        if (hit.part == Part::Item)
            RunButton(Part::Open, hit.index);
    }

    void Shelf::StartDragOut(const std::vector<std::wstring>& files)
    {
        m_pressed = false;
        ReleaseCapture();
        if (files.empty())
            return;
        m_draggingOut = true;
        shelf::DragOut(m_hwnd.get(), files);   // modal until dropped or cancelled
        m_draggingOut = false;
        POINT cursor{};
        GetCursorPos(&cursor);
        m_hover = HitAt(cursor);
        if (!Shown().Contains(static_cast<float>(cursor.x), static_cast<float>(cursor.y)))
        {
            m_mouseInside = false;
            ScheduleFold(kFoldMs);
        }
        CheckFiles();
        Animate();
    }

    void Shelf::EndMove()
    {
        m_moving = false;
        const Box dropped{ m_x, m_y, m_x + m_metrics.width, m_y + m_h };
        const Edge edge = shelf::SnapEdge(dropped, m_work, m_metrics.snap);
        const Box rest = shelf::Dock(dropped, m_work, edge);
        m_edge = edge;
        m_x = rest.left;
        m_y = rest.top;
        if (m_motion)
        {
            m_slideX = dropped.left - rest.left;
            m_slideY = dropped.top - rest.top;
        }
        log::Info(L"shelf: moved, pinned to {}", Widen(shelf::EdgeName(edge)));
        RememberPlace();
        Save();
        Animate();
    }

    void Shelf::OnContextMenu(POINT pt, bool fromKeyboard)
    {
        if (Folded())
            return;
        const Hit hit = fromKeyboard ? KeyHit() : HitAt(pt);
        if (fromKeyboard)
        {
            const Box at = KeySpot(hit);
            pt = POINT{ static_cast<LONG>(at.left), static_cast<LONG>(at.top) };
        }
        wil::unique_hmenu menu(CreatePopupMenu());
        if (!menu)
            return;
        const auto what = MenuFor(hit);
        for (const auto& entry : what.entries)
            AppendMenuW(menu.get(), !entry.id ? MF_SEPARATOR : MF_STRING | (entry.enabled ? 0 : MF_GRAYED), entry.id, entry.id ? entry.text.c_str() : nullptr);

        m_menu = true;
        SetForegroundWindow(m_hwnd.get());   // so the menu closes when you click elsewhere
        const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, m_hwnd.get(), nullptr));
        m_menu = false;
        RunMenu(what, cmd);
        if (!IsOn())
            return;   // closed
        POINT cursor{};
        GetCursorPos(&cursor);
        if (!Shown().Contains(static_cast<float>(cursor.x), static_cast<float>(cursor.y)))
            ScheduleFold(kFoldMs);
    }

    LRESULT CALLBACK Shelf::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Shelf*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        // m_hwnd is still empty during CreateWindowExW; nothing here needs it before then.
        if (!self || !self->m_hwnd)
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        return self->Handle(msg, wParam, lParam);
    }

    LRESULT Shelf::Handle(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        const HWND hwnd = m_hwnd.get();
        switch (msg)
        {
        case WM_NCHITTEST:
            return HTCLIENT;   // alpha-0 pixels are already excluded by the layered-window hit test
        case WM_MOUSEACTIVATE:
            // Opening the folded tab shouldn't take the keyboard from the app you are in.
            return Folded() ? MA_NOACTIVATE : MA_ACTIVATE;
        case WM_ACTIVATE:
            m_active = LOWORD(wParam) != WA_INACTIVE;
            Animate();
            return 0;
        case WM_MOUSEMOVE:
            OnMouseMove(ToScreen(lParam));
            return 0;
        case WM_MOUSELEAVE:
            m_tracking = false;
            PointerLeft();
            return 0;
        case WM_LBUTTONDOWN:
            OnButtonDown(ToScreen(lParam), wParam);
            return 0;
        case WM_LBUTTONUP:
            OnButtonUp(ToScreen(lParam), wParam);
            return 0;
        case WM_LBUTTONDBLCLK:
            OnDoubleClick(ToScreen(lParam));
            return 0;
        case WM_CAPTURECHANGED:
            if (m_moving)
                EndMove();
            m_pressed = false;
            return 0;
        case WM_CONTEXTMENU:
            // lParam is -1 for Shift+F10 or the menu key.
            OnContextMenu(POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, lParam == -1);
            return 0;
        case WM_MOUSEWHEEL:
            Scroll(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA);
            return 0;
        case WM_KEYDOWN:
            OnKey(static_cast<UINT>(wParam), GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0);
            return 0;
        case WM_CLOSE:
            SwitchOn(false);   // Alt+F4 closes it like its × (DefWindowProc would destroy the window)
            return 0;
        case WM_ENDSESSION:
            if (wParam)
                Save();   // signing out or shutting down: the process may end without another message
            return 0;
        case WM_NOTIFY:
        {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->hwndFrom != m_tips || header->code != TTN_GETDISPINFOW)
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            auto* info = reinterpret_cast<NMTTDISPINFOW*>(lParam);
            const size_t k = header->idFrom >= kRowTipBase ? header->idFrom - kRowTipBase : std::size(shelf::kRowButtons);
            m_tip = Tip(k < std::size(shelf::kRowButtons) ? shelf::kRowButtons[k] : static_cast<Part>(header->idFrom));
            info->lpszText = m_tip.data();
            return 0;
        }
        case WM_SETCURSOR:
        {
            POINT cursor{};
            GetCursorPos(&cursor);
            const Hit hit = HitAt(cursor);
            const auto* id = hit.part == Part::Header ? IDC_SIZEALL
                             : hit.part == Part::Pin || hit.part == Part::Clear || hit.part == Part::Close || hit.part == Part::Reveal ||
                                       hit.part == Part::Remove || hit.part == Part::Open || hit.part == Part::PinItem || hit.part == Part::DropDown
                                   ? IDC_HAND
                                   : IDC_ARROW;
            SetCursor(LoadCursorW(nullptr, id));
            return TRUE;
        }
        case WM_TIMER:
            if (wParam == kTimerFrame)
                OnFrame();
            else if (wParam == kTimerCheck)
                CheckFiles();
            else if (wParam == kTimerTop)
                StayOnTop();   // an always-on-top window that opened without coming forward
            else if (wParam == kTimerFold)
            {
                KillTimer(hwnd, kTimerFold);
                POINT cursor{};
                GetCursorPos(&cursor);
                const bool over = Shown().Contains(static_cast<float>(cursor.x), static_cast<float>(cursor.y)) && m_mouseInside;
                if (!m_dropHover && !m_pressed && !m_menu && !over)
                    WantOpen(false);
            }
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            // Resolution, taskbar, DPI or light/dark theme changed. Placed again from where the user
            // left it, so a monitor that went away for a moment (sleep, a cable) gets it back.
            if ((msg == WM_DISPLAYCHANGE || wParam == SPI_SETWORKAREA) && m_place && !m_moving)
                m_placed = false;   // hidden, it is placed when shown
            if (m_visible)
            {
                Refresh();
                Animate();
            }
            return 0;
        case kMsgRun:
            (*std::unique_ptr<std::function<void()>>(reinterpret_cast<std::function<void()>*>(lParam)))();
            return 0;
        case kMsgKeep:
            OnKeep(std::unique_ptr<KeepJob>(reinterpret_cast<KeepJob*>(lParam)));
            return 0;
        case kMsgClipboard:
        {
            std::unique_ptr<ClipboardJob> job(reinterpret_cast<ClipboardJob*>(lParam));
            // Only if nothing else was copied meanwhile; then the files go back on with the picture.
            if (job->ok && GetClipboardSequenceNumber() == job->sequence)
            {
                const bool ok = shelf::PutOnClipboard(hwnd, job->files, &job->image);
                log::Info(L"shelf: picture {}x{} added to the clipboard: {}", job->image.width, job->image.height, ok);
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    // ---- Drawing ---------------------------------------------------------------------------------

    void Shelf::Measure()
    {
        Box area = Shown().Inflated(std::round(kPadDip * m_scale));
        if (!m_moving)
            area = shelf::Intersect(area, m_screen);   // never spill onto the next monitor
        m_origin = POINT{ static_cast<LONG>(std::floor(area.left)), static_cast<LONG>(std::floor(area.top)) };
        m_size = SIZE{ static_cast<LONG>(std::ceil(area.right)) - m_origin.x, static_cast<LONG>(std::ceil(area.bottom)) - m_origin.y };
    }

    void Shelf::DrawShelf()
    {
        m_painter->Begin(m_rt, m_canvas->DeviceGeneration());
        // Drawn in screen pixels; this moves them into the window.
        m_painter->Save();
        m_painter->Move(-static_cast<float>(m_origin.x), -static_cast<float>(m_origin.y));
        Draw();
        m_painter->Restore();
    }

    void Shelf::Render()
    {
        if (!m_hwnd || !m_canvas || !m_visible || !m_painter)
            return;
        Measure();
        m_rt = m_canvas->Begin(m_size);
        if (!m_rt)
            return;
        DrawShelf();
        const bool tips = shelf::ContentAlpha(m_open) > 0.f && !Folded() && !m_hiding;
        const auto layout = tips ? CurrentLayout() : shelf::Layout{};
        PlaceTips(tips ? &layout : nullptr);
        m_canvas->End(m_hwnd.get(), m_origin, EaseOutCubic(m_presence));
        m_rt = nullptr;
    }

    void Shelf::PlaceTips(const shelf::Layout* layout)
    {
        if (!m_tips)
            return;
        const auto place = [&](UINT_PTR id, const Box* b) {
            TTTOOLINFOW tool{ sizeof(tool) };
            tool.hwnd = m_hwnd.get();
            tool.uId = id;
            // Window (client) pixels: the layout is in screen pixels and the window starts at m_origin.
            if (b && b->Width() > 0.f)
                tool.rect = RECT{ static_cast<LONG>(b->left) - m_origin.x, static_cast<LONG>(b->top) - m_origin.y,
                                  static_cast<LONG>(std::ceil(b->right)) - m_origin.x, static_cast<LONG>(std::ceil(b->bottom)) - m_origin.y };
            SendMessageW(m_tips, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&tool));
        };
        for (const Part part : kHeaderButtons)
        {
            const Box* b = !layout ? nullptr
                           : part == Part::DropDown ? &layout->dropDown
                           : part == Part::Pin      ? &layout->pin
                           : part == Part::Clear    ? &layout->clear
                                                    : &layout->close;
            place(static_cast<UINT_PTR>(part), b);
        }
        // The hovered row's buttons.
        const shelf::RowBox* row = nullptr;
        if (layout)
            for (const auto& r : layout->rows)
                if (r.kind == shelf::RowKind::Item && r.index == m_hover.index &&
                    (m_hover.part == Part::Item || m_hover.part == Part::Reveal || m_hover.part == Part::Remove || m_hover.part == Part::Open ||
                     m_hover.part == Part::PinItem))
                    row = &r;
        for (size_t k = 0; k < std::size(shelf::kRowButtons); ++k)
            place(kRowTipBase + k, row ? &shelf::ButtonBox(*row, shelf::kRowButtons[k]) : nullptr);
    }
}
