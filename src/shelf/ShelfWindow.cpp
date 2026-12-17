#include "shelf/ShelfWindow.h"
#include "Brand.h"
#include "DropDescription.h"
#include "DropTarget.h"
#include "ErrorText.h"
#include "FileActions.h"
#include "FileMove.h"
#include "FormatText.h"
#include "Log.h"
#include "PanelLayout.h"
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
#include <filesystem>
#include <format>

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

        constexpr UINT kMsgThumb = WM_APP + 1;       // lParam: ThumbResult*, owned by the receiver
        constexpr UINT kMsgCheck = WM_APP + 2;       // lParam: CheckResult*
        constexpr UINT kMsgClipboard = WM_APP + 3;   // lParam: ClipboardJob*
        constexpr UINT kMsgKeep = WM_APP + 4;        // lParam: KeepJob*
        constexpr UINT kMsgRecent = WM_APP + 5;      // lParam: RecentResult*
        constexpr UINT_PTR kTimerFrame = 1;
        constexpr UINT_PTR kTimerFold = 2;
        constexpr UINT_PTR kTimerCheck = 3;
        constexpr UINT_PTR kTimerTop = 4;
        constexpr UINT kTopMs = 500;   // how soon it comes back above an always-on-top window that opened

        constexpr float kPadDip = 26.f;       // shadow room around the panel
        constexpr float kShowMs = 240.f;
        constexpr float kHideMs = 180.f;
        constexpr float kOpenTauMs = 55.f;    // folding and unfolding
        constexpr float kSizeTauMs = 60.f;
        constexpr float kSlideTauMs = 70.f;
        constexpr float kScrollTauMs = 50.f;
        constexpr UINT kPeekMs = 1800;        // after files arrive, a pinned shelf stays open this long
        constexpr UINT kFoldMs = 450;         // after the mouse leaves
        constexpr UINT kCheckMs = 4000;       // files that disappeared are dropped this often
        constexpr ULONGLONG kNoteMs = 1800;

        enum MenuId : UINT { kMenuOpen = 1, kMenuReveal, kMenuCopy, kMenuRemove, kMenuPin, kMenuClear, kMenuClose, kMenuPinItem };

        // The header buttons Tab moves through, left to right (Clear all only while there are files).
        constexpr Part kHeaderButtons[] = { Part::DropDown, Part::Pin, Part::Clear, Part::Close };
        // Tooltip ids of a row's buttons (the header buttons' ids are their Part).
        constexpr UINT_PTR kRowTipBase = 100;

        // The paths of a list of the shelf's items.
        template <class ItemT>
        std::vector<std::wstring> PathsIn(const std::vector<ItemT>& items)
        {
            std::vector<std::wstring> paths;
            for (const auto& item : items)
                paths.push_back(item.path);
            return paths;
        }

        // Only a definite "not there" drops an item; an unplugged network drive or a locked file keeps it.
        bool IsGoneError(DWORD error)
        {
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }
    }

    struct Shelf::ThumbResult
    {
        std::wstring path;
        bool exists = true, folder = false;
        unsigned long long size = 0;
        Pixels pixels;
    };

    struct Shelf::CheckResult
    {
        std::vector<std::wstring> gone;
    };

    // History's latest outputs that still exist, newest first (before Recent's own filtering).
    struct Shelf::RecentResult
    {
        std::vector<std::wstring> outputs;
    };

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

    Shelf::Shelf(HINSTANCE instance, std::wstring storePath) : m_instance(instance), m_storePath(std::move(storePath))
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
        *m_alive = false;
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

        SetInstantFileAction("file.float", [this](const std::vector<std::wstring>& files, HWND) {
            Add(files);
            const auto what = files.size() == 1 ? FileName(files[0]) : std::format(L"{} items", files.size());
            return FileActionResult{ true, std::format(L"{} on the Float shelf", what) };
        });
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

    // ---- Items -----------------------------------------------------------------------------------

    void Shelf::Restore()
    {
        const auto saved = shelf::Load(m_storePath);
        m_edge = saved.edge;
        m_place = saved.place;
        if (m_place)
            m_edge = m_place->edge;   // placed on first show (Refresh), on whichever monitor fits
        else if (saved.x && saved.y)
        {
            // A file from before "place": its pixels, remembered as a place once shown.
            m_x = static_cast<float>(*saved.x);
            m_y = static_cast<float>(*saved.y);
            m_placed = true;
        }
        for (const auto& path : saved.items)
            m_items.push_back(Item{ path, FileName(path) });
        for (const auto& path : saved.pinned)
            m_pinned.push_back(Item{ path, FileName(path) });
        m_hidden = saved.hidden;
        m_selection.Resize(m_items.size());
        m_shown = shelf::Visibility(saved.shown);
        log::Info(L"shelf: {} item(s) and {} pinned restored, {}", m_items.size(), m_pinned.size(), m_shown.On() ? L"on" : L"switched off");
        if (!m_shown.On())
            return;
        // Back where it was, empty or not; a pinned shelf comes back folded so it doesn't cover
        // anything at login.
        m_open = m_edge == Edge::None ? 1.f : 0.f;
        m_wantOpen = m_edge == Edge::None;
        Show(false);
        CheckFiles();
    }

    void Shelf::Save() const
    {
        shelf::SavedShelf saved;
        saved.items = PathsIn(m_items);
        saved.pinned = PathsIn(m_pinned);
        saved.hidden = m_hidden;
        saved.edge = m_edge;
        saved.shown = m_shown.On();
        if (m_placed)
        {
            saved.x = static_cast<int>(std::lround(m_x));
            saved.y = static_cast<int>(std::lround(m_y));
        }
        saved.place = m_place;
        shelf::Save(m_storePath, saved);
    }

    void Shelf::RememberPlace()
    {
        m_place = shelf::PlaceOf(Expanded(), m_work, m_edge, m_device);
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

    void Shelf::Add(const std::vector<std::wstring>& files)
    {
        if (files.empty() || !m_hwnd)
            return;
        std::vector<std::wstring> paths;
        for (const auto& item : m_items)
            paths.push_back(item.path);
        const size_t fresh = m_shown.Put(paths, files);   // also switches a closed shelf back on
        // Rebuild in the new order, keeping the thumbnails of items that were already here.
        std::vector<Item> items;
        for (const auto& path : paths)
        {
            const auto it = std::find_if(m_items.begin(), m_items.end(), [&](const Item& i) { return shelf::SamePath(i.path, path); });
            items.push_back(it != m_items.end() ? std::move(*it) : Item{ path, FileName(path) });
        }
        m_items = std::move(items);
        m_selection = shelf::Selection();
        m_selection.Resize(m_items.size());
        m_focus = 0;
        m_rowButton = -1;
        m_scrollTarget = 0.f;
        m_dropDown = false;   // what just arrived is what to see
        log::Info(L"shelf: {} added ({} new), {} on the shelf", files.size(), fresh, m_items.size());
        Save();
        Show(true);
        RequestThumbnails();
    }

    void Shelf::SwitchOn(bool on)
    {
        if (!m_hwnd)
            return;
        const bool changed = m_shown.Switch(on);
        log::Info(L"shelf: switched {} ({} item(s))", on ? L"on" : L"off", m_items.size());
        if (changed)
            Save();
        if (!on)
        {
            m_keyPart = Part::None;
            Hide();
            return;
        }
        Show(false);
        WantOpen(true);
        if (m_edge != Edge::None)
            ScheduleFold(kPeekMs);   // a pinned shelf folds back as usual once the pointer is elsewhere
    }

    std::vector<std::wstring> Shelf::PathsOf(const std::vector<size_t>& indices) const
    {
        std::vector<std::wstring> paths;
        for (size_t i : indices)
            if (i < m_items.size())
                paths.push_back(m_items[i].path);
        return paths;
    }

    void Shelf::RemoveAt(std::vector<size_t> indices)
    {
        std::sort(indices.begin(), indices.end(), std::greater<>());
        indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
        for (size_t i : indices)
            if (i < m_items.size())
            {
                m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(i));
                m_selection.Erase(i);
            }
        const auto entries = Entries();
        m_focus = std::min(m_focus, entries.empty() ? 0 : entries.size() - 1);
        m_scrollTarget = std::min(m_scrollTarget, shelf::MaxScroll(m_metrics, Shape(entries)));
        m_hover = {};
        if (m_items.empty() && m_keyPart == Part::Clear)
            m_keyPart = Part::Pin;   // Clear goes with the last file
        Save();
        Animate();   // an empty shelf stays: it is where files can be dropped
    }

    void Shelf::Clear()
    {
        log::Info(L"shelf: cleared {} item(s)", m_items.size());
        m_items.clear();
        m_selection = shelf::Selection();
        m_hover = {};
        if (m_keyPart == Part::Clear)
            m_keyPart = Part::Pin;
        m_scrollTarget = 0.f;
        Save();
        Animate();   // stays on screen, empty, ready for a drop
    }

    void Shelf::RequestThumbnails()
    {
        if (!m_worker || m_thumbPx == 0)
            return;
        for (auto* list : { &m_items, &m_pinned, &m_recent })
        for (auto& item : *list)
        {
            if (item.requested)
                continue;
            item.requested = true;
            m_worker->Submit([hwnd = m_hwnd.get(), path = item.path, px = m_thumbPx](std::stop_token stop) {
                auto result = std::make_unique<ThumbResult>();
                result->path = path;
                WIN32_FILE_ATTRIBUTE_DATA data{};
                if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
                {
                    result->folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    result->size = FileSizeOf(data);
                    if (!stop.stop_requested())
                        result->pixels = ShellThumbnail(path, px);
                }
                else
                {
                    result->exists = !IsGoneError(GetLastError());
                }
                PostOwned(hwnd, kMsgThumb, std::move(result));
            });
        }
    }

    void Shelf::OnThumb(std::unique_ptr<ThumbResult> r)
    {
        const auto same = [&](const Item& i) { return shelf::SamePath(i.path, r->path); };
        if (!r->exists)
        {
            // Gone from every list: the shelf's, Pinned (saved) and Recent.
            log::Info(L"shelf: {} is gone; removed", r->path);
            const size_t pinned = std::erase_if(m_pinned, same);
            std::erase_if(m_recent, same);
            if (const auto it = std::find_if(m_items.begin(), m_items.end(), same); it != m_items.end())
                RemoveAt({ static_cast<size_t>(it - m_items.begin()) });   // saves
            else if (pinned)
                Save();
            m_focus = std::min(m_focus, Entries().empty() ? 0 : Entries().size() - 1);
            Animate();
            return;
        }
        // The same file can be on the shelf, pinned and recent: each gets the picture.
        std::shared_ptr<Painter::Picture> picture;
        for (auto* list : { &m_items, &m_pinned, &m_recent })
            for (auto& item : *list)
            {
                if (!same(item))
                    continue;
                item.folder = r->folder;
                const auto parent = std::filesystem::path(item.path).parent_path().filename().wstring();
                const auto what = r->folder ? std::wstring(L"Folder") : SizeText(r->size);
                item.detail = parent.empty() ? what : std::format(L"{} · {}", what, parent);
                if (!picture && !r->pixels.px.empty())
                    picture = m_painter->MakePicture(std::move(r->pixels));
                if (picture)
                    item.picture = picture;
            }
        Animate();
    }

    void Shelf::CheckFiles()
    {
        if (m_checking || (m_items.empty() && m_pinned.empty()) || !m_worker)
            return;
        m_checking = true;
        std::vector<std::wstring> paths = PathsIn(m_items);
        for (const auto& item : m_pinned)
            paths.push_back(item.path);
        m_worker->Submit([hwnd = m_hwnd.get(), paths = std::move(paths)](std::stop_token) {
            auto result = std::make_unique<CheckResult>();
            for (const auto& p : paths)
                if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES && IsGoneError(GetLastError()))
                    result->gone.push_back(p);
            PostOwned(hwnd, kMsgCheck, std::move(result));
        });
    }

    void Shelf::OnCheck(std::unique_ptr<CheckResult> r)
    {
        m_checking = false;
        size_t unpinned = 0;
        for (const auto& gone : r->gone)
            unpinned += std::erase_if(m_pinned, [&](const Item& i) { return shelf::SamePath(i.path, gone); });
        if (unpinned)
        {
            log::Info(L"shelf: {} pinned item(s) were moved or deleted; unpinned", unpinned);
            Save();
            Animate();
        }
        std::vector<size_t> indices;
        for (const auto& gone : r->gone)
            for (size_t i = 0; i < m_items.size(); ++i)
                if (shelf::SamePath(m_items[i].path, gone))
                    indices.push_back(i);
        if (indices.empty())
            return;
        log::Info(L"shelf: {} item(s) were moved or deleted; removed", indices.size());
        RemoveAt(std::move(indices));
    }

    // ---- Carry -----------------------------------------------------------------------------------

    Island::ResultActions Shelf::CarryActions(std::vector<std::wstring> outputs)
    {
        Island::ResultActions actions{};
        if (outputs.empty())
            return actions;
        const std::weak_ptr<bool> alive = m_alive;
        actions.files = outputs.size();
        // Open and Show in folder need no shelf: the shell does them.
        actions.open = [outputs] { shelf::OpenFiles(outputs); };
        actions.reveal = [outputs] { shelf::ShowInFolder(outputs); };
        RefreshRecent();   // a conversion just finished: it is the newest of Recent conversions
        actions.drag = [alive, this, outputs] {
            if (!alive.expired())
                shelf::DragOut(m_hwnd.get(), outputs);
        };
        actions.toShelf = [alive, this, outputs] {
            if (alive.expired())
                return std::wstring();
            Add(outputs);
            return std::wstring(L"On the Float shelf, drag it from there any time");
        };
        actions.copy = [alive, this, outputs] {
            return alive.expired() ? std::wstring() : Copy(outputs);
        };
        return actions;
    }

    std::wstring Shelf::Copy(const std::vector<std::wstring>& files)
    {
        if (files.empty())
            return {};
        if (!shelf::PutOnClipboard(m_hwnd.get(), files, nullptr))
            return L"Could not open the clipboard";
        log::Info(L"shelf: {} file(s) on the clipboard", files.size());
        if (files.size() != 1 || !shelf::IsClipboardImage(files[0]) || !m_worker)
            return files.size() == 1 ? std::wstring(L"Copied, paste it into a folder or an app")
                                     : std::format(L"Copied {} files, paste them into a folder or an app", files.size());
        // The picture follows a moment later (decoding can take a while for a big photo); until then
        // a paste gets the file, which is what most apps want anyway.
        auto job = std::make_unique<ClipboardJob>();
        job->files = files;
        job->sequence = GetClipboardSequenceNumber();
        m_worker->Submit([hwnd = m_hwnd.get(), job = std::shared_ptr<ClipboardJob>(std::move(job))](std::stop_token) mutable {
            std::wstring error;
            job->ok = SUCCEEDED(shelf::MakeClipboardImage(job->files[0], job->image, error));
            if (!job->ok)
                log::Info(L"shelf: no picture for the clipboard: {}", error);
            PostOwned(hwnd, kMsgClipboard, std::make_unique<ClipboardJob>(std::move(*job)));
        });
        return L"Copied, paste the picture into a chat or the file into a folder";
    }

    // ---- Pinned and Recent conversions (the header's drop-down) -----------------------------------

    std::vector<Shelf::Entry> Shelf::Entries() const
    {
        std::vector<Entry> entries;
        if (!m_dropDown)
        {
            for (size_t i = 0; i < m_items.size(); ++i)
                entries.push_back({ List::Shelf, i });
            return entries;
        }
        for (const List list : { List::Pinned, List::Recent })
        {
            entries.push_back({ list, 0, true });
            for (size_t i = 0; i < ItemsOf(list).size(); ++i)
                entries.push_back({ list, i });
        }
        return entries;
    }

    shelf::ListShape Shelf::Shape(const std::vector<Entry>& entries) const
    {
        if (!m_dropDown)
        {
            auto shape = shelf::ShelfShape(m_items.size());
            shape.dropDown = shelf::DropDownWidth(*m_painter, m_dropDown, m_scale);
            return shape;
        }
        shelf::ListShape shape;
        for (const auto& e : entries)
            shape.rows.push_back(e.label ? shelf::RowKind::Label : shelf::RowKind::Item);
        shape.dropDown = shelf::DropDownWidth(*m_painter, m_dropDown, m_scale);
        return shape;
    }

    shelf::Layout Shelf::CurrentLayout() const
    {
        return shelf::LayOut(Content(), m_metrics, Shape(Entries()), m_scroll);
    }

    std::vector<Shelf::Item>& Shelf::ItemsOf(List list)
    {
        return list == List::Pinned ? m_pinned : list == List::Recent ? m_recent : m_items;
    }

    const std::vector<Shelf::Item>& Shelf::ItemsOf(List list) const
    {
        return list == List::Pinned ? m_pinned : list == List::Recent ? m_recent : m_items;
    }

    const Shelf::Item* Shelf::ItemAt(const std::vector<Entry>& entries, size_t entry) const
    {
        if (entry >= entries.size() || entries[entry].label)
            return nullptr;
        const auto& items = ItemsOf(entries[entry].list);
        return entries[entry].index < items.size() ? &items[entries[entry].index] : nullptr;
    }

    bool Shelf::IsPinned(const std::wstring& path) const
    {
        return std::any_of(m_pinned.begin(), m_pinned.end(), [&](const Item& i) { return shelf::SamePath(i.path, path); });
    }

    void Shelf::SetPinned(const std::wstring& path, bool pin)
    {
        auto paths = PathsIn(m_pinned);
        shelf::SetPinned(paths, path, pin);
        // In the new order, keeping the pictures of items that were pinned already (or are on the
        // shelf or recent: the same file).
        std::vector<Item> pinned;
        for (const auto& p : paths)
        {
            const Item* known = nullptr;
            for (const auto* list : { &m_pinned, &m_items, &m_recent })
                for (const auto& item : *list)
                    if (!known && shelf::SamePath(item.path, p))
                        known = &item;
            pinned.push_back(known ? *known : Item{ p, FileName(p) });
        }
        m_pinned = std::move(pinned);
        log::Info(L"shelf: {} {}, {} pinned", FileName(path), pin ? L"pinned" : L"unpinned", m_pinned.size());
        Save();
        RequestThumbnails();
        Animate();
    }

    void Shelf::RunButton(Part part, size_t entry)
    {
        const auto entries = Entries();
        const Item* item = ItemAt(entries, entry);
        if (!item)
            return;
        const Entry e = entries[entry];
        const std::wstring path = item->path;   // the lists change below
        // On the shelf, Open and Show in folder take the selection when the row is part of it.
        const auto files = e.list == List::Shelf ? PathsOf(m_selection.DragSet(e.index)) : std::vector<std::wstring>{ path };
        switch (part)
        {
        case Part::Open: Open(files); break;
        case Part::Reveal: shelf::ShowInFolder(files); break;
        case Part::PinItem: SetPinned(path, !IsPinned(path)); break;
        case Part::Remove:
            // × takes it off this list only: the shelf's, Pinned, or Recent (remembered, so History's
            // entry and the file stay but the list no longer shows it).
            if (e.list == List::Shelf)
                RemoveAt({ e.index });
            else if (e.list == List::Pinned)
                SetPinned(path, false);
            else
            {
                shelf::HideRecent(m_hidden, path);
                m_recent.erase(m_recent.begin() + static_cast<std::ptrdiff_t>(e.index));
                log::Info(L"shelf: {} taken off Recent conversions", FileName(path));
                Save();
            }
            m_hover = {};
            m_focus = std::min(m_focus, std::max<size_t>(Entries().size(), 1) - 1);
            m_rowButton = -1;
            Animate();
            break;
        default: break;
        }
    }

    void Shelf::ToggleDropDown()
    {
        m_dropDown = !m_dropDown;
        m_focus = m_dropDown ? 1 : 0;   // the first item under the Pinned heading, or the shelf's first
        m_rowButton = -1;
        m_hover = {};
        m_scrollTarget = m_scroll = 0.f;
        if (m_keyPart == Part::Clear)
            m_keyPart = Part::DropDown;
        if (m_dropDown)
            RefreshRecent();
        log::Info(L"shelf: {}", m_dropDown ? L"Pinned and recent shown" : L"back to the shelf");
        Animate();
    }

    void Shelf::RefreshRecent()
    {
        if (!m_worker || !m_recentSource || !m_hwnd)
            return;
        if (m_recentBusy)
        {
            m_recentAgain = true;
            return;
        }
        m_recentBusy = true;
        // Enough to fill the list after the hidden ones and files that are gone are left out.
        const size_t want = shelf::kRecentCount + std::min<size_t>(m_hidden.size(), 200) + 20;
        m_worker->Submit([hwnd = m_hwnd.get(), source = m_recentSource, want](std::stop_token) {
            auto result = std::make_unique<RecentResult>();
            for (auto& path : source(want))
                if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                    result->outputs.push_back(std::move(path));
            PostOwned(hwnd, kMsgRecent, std::move(result));
        });
    }

    void Shelf::OnRecent(std::unique_ptr<RecentResult> r)
    {
        m_recentBusy = false;
        std::vector<Item> recent;
        for (const auto& path : shelf::RecentList(r->outputs, m_hidden, shelf::kRecentCount))
        {
            const auto it = std::find_if(m_recent.begin(), m_recent.end(), [&](const Item& i) { return shelf::SamePath(i.path, path); });
            recent.push_back(it != m_recent.end() ? std::move(*it) : Item{ path, FileName(path) });
        }
        m_recent = std::move(recent);
        if (m_dropDown)
            m_focus = std::min(m_focus, Entries().size() - 1);
        RequestThumbnails();
        Animate();
        if (std::exchange(m_recentAgain, false))
            RefreshRecent();
    }

    // ---- Drop target -----------------------------------------------------------------------------

    bool Shelf::OnDragEnter(const std::vector<std::wstring>& files, POINT)
    {
        if (m_draggingOut || files.empty())
            return false;   // our own drag out is never taken back
        m_dropHover = true;
        KillTimer(m_hwnd.get(), kTimerFold);
        WantOpen(true);
        Animate();
        return true;
    }

    DWORD Shelf::OnDragOver(POINT, DWORD allowed)
    {
        return SafeEffect(allowed);   // copy, like the wheel: MOVE would make the source delete the file
    }

    void Shelf::OnDragLeave()
    {
        m_dropHover = false;
        ScheduleFold(kFoldMs);
        Animate();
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

    void Shelf::ShowNote(std::wstring note)
    {
        m_note = std::move(note);
        m_noteUntil = GetTickCount64() + kNoteMs;
        Animate();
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

    Box Shelf::Expanded() const
    {
        const Box b{ m_x, m_y, m_x + m_metrics.width, m_y + m_h };
        return m_moving ? b : shelf::Dock(b, m_work, m_edge);
    }

    void Shelf::Appearing(float& dx, float& dy) const
    {
        // A pinned shelf slides out of its edge, a floating one rises a little.
        const float away = (1.f - EaseOutCubic(m_presence)) * 18.f * m_scale;
        shelf::Outward(m_edge, dx, dy);
        if (m_edge == Edge::None)
            dy = 0.5f;
        dx *= away;
        dy *= away;
    }

    Box Shelf::Content() const
    {
        float dx = 0.f, dy = 0.f;
        Appearing(dx, dy);
        return Expanded().Offset(m_slideX + dx, m_slideY + dy);
    }

    Box Shelf::Shown() const
    {
        const Box open = Expanded().Offset(m_slideX, m_slideY);
        Box b = open;
        if (m_edge != Edge::None)
            b = shelf::Lerp(shelf::Tab(open, m_work, m_edge, m_metrics.tabThickness, m_metrics.tabLength), open, m_open);
        float dx = 0.f, dy = 0.f;
        Appearing(dx, dy);
        return b.Offset(dx, dy);
    }

    void Shelf::Show(bool peek)
    {
        if (!m_hwnd)
            return;
        if (!m_visible || m_hiding)
        {
            const bool fresh = !m_visible;
            Refresh();
            m_visible = true;
            m_hiding = false;
            if (fresh)
            {
                m_presence = m_motion ? 0.f : 1.f;
                m_h = shelf::PanelHeight(m_metrics, Shape(Entries()));
                m_slideX = m_slideY = 0.f;
                m_scroll = m_scrollTarget;
            }
            SetTimer(m_hwnd.get(), kTimerCheck, kCheckMs, nullptr);
            SetTimer(m_hwnd.get(), kTimerTop, kTopMs, nullptr);
            Render();
            ShowWindow(m_hwnd.get(), SW_SHOWNOACTIVATE);
        }
        StayOnTop();
        if (peek)
        {
            WantOpen(true);
            ScheduleFold(kPeekMs);
        }
        Animate();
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

    void Shelf::Hide()
    {
        if (!m_visible)
            return;
        KillTimer(m_hwnd.get(), kTimerCheck);
        KillTimer(m_hwnd.get(), kTimerTop);
        KillTimer(m_hwnd.get(), kTimerFold);
        m_hiding = true;
        if (!m_motion)
            m_presence = 0.f;
        Animate();
    }

    void Shelf::WantOpen(bool open)
    {
        if (m_edge == Edge::None)
            open = true;
        if (open == m_wantOpen)
            return;
        m_wantOpen = open;
        if (!open)
            m_hover = {};
        Animate();
    }

    void Shelf::ScheduleFold(UINT delayMs)
    {
        if (m_edge != Edge::None && m_hwnd)
            SetTimer(m_hwnd.get(), kTimerFold, delayMs, nullptr);
    }

    void Shelf::Animate()
    {
        if (!m_hwnd || !m_visible)
            return;
        m_frames.Start(m_hwnd.get(), kTimerFrame);
        Render();
    }

    void Shelf::OnFrame()
    {
        const ULONGLONG now = GetTickCount64();
        const float dt = m_frames.Tick(now);
        // Without motion everything is where it is going at once.
        const auto approach = [dt, this](float& value, float target, float tau, float close) {
            if (m_motion)
                panel::Approach(value, target, dt, tau, close);
            else
                value = target;
        };
        const float height = shelf::PanelHeight(m_metrics, Shape(Entries()));
        approach(m_open, m_wantOpen ? 1.f : 0.f, kOpenTauMs, 0.002f);
        approach(m_h, height, kSizeTauMs, 0.3f);
        approach(m_slideX, 0.f, kSlideTauMs, 0.3f);
        approach(m_slideY, 0.f, kSlideTauMs, 0.3f);
        approach(m_scroll, m_scrollTarget, kScrollTauMs, 0.3f);
        if (!m_note.empty() && now >= m_noteUntil)
            m_note.clear();

        if (m_hiding)
        {
            m_presence = m_motion ? std::max(0.f, m_presence - dt / kHideMs) : 0.f;
            if (m_presence <= 0.f)
            {
                m_hiding = false;
                m_visible = false;
                ShowWindow(m_hwnd.get(), SW_HIDE);
                m_frames.Stop(m_hwnd.get(), kTimerFrame);
                return;
            }
        }
        else
        {
            m_presence = m_motion ? std::min(1.f, m_presence + dt / kShowMs) : 1.f;
        }
        Render();

        const bool settled = !m_hiding && m_presence >= 1.f && m_open == (m_wantOpen ? 1.f : 0.f) && m_h == height && m_slideX == 0.f &&
                             m_slideY == 0.f && m_scroll == m_scrollTarget && m_note.empty();
        if (settled)
            m_frames.Stop(m_hwnd.get(), kTimerFrame);
    }

    // ---- Mouse and keyboard ----------------------------------------------------------------------

    POINT Shelf::ToScreen(LPARAM lParam) const
    {
        return POINT{ GET_X_LPARAM(lParam) + m_origin.x, GET_Y_LPARAM(lParam) + m_origin.y };
    }

    Hit Shelf::HitAt(POINT pt) const
    {
        if (Folded() || m_hiding || !m_visible)
            return {};
        return shelf::HitTest(CurrentLayout(), static_cast<float>(pt.x), static_cast<float>(pt.y));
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
                if (m_dropDown)
                {
                    // A Pinned or recent item goes out alone, like any file.
                    const auto entries = Entries();
                    if (const Item* item = ItemAt(entries, m_press.index))
                        StartDragOut({ item->path });
                    return;
                }
                StartDragOut(PathsOf(m_press.part == Part::Item ? m_selection.DragSet(m_press.index) : m_selection.HandleSet()));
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
        switch (hit.part)
        {
        case Part::DropDown:
        case Part::Pin:
        case Part::Clear:
        case Part::Close:
            Press(hit.part);
            break;
        case Part::Remove:
        case Part::Reveal:
        case Part::Open:
        case Part::PinItem:
            RunButton(hit.part, hit.index);
            break;
        case Part::Item:
            if (!m_dropDown)
                m_selection.Click(hit.index, (keys & MK_CONTROL) != 0, (keys & MK_SHIFT) != 0);
            m_focus = hit.index;
            m_rowButton = -1;
            m_keyPart = Part::None;
            Animate();
            break;
        case Part::None:
            m_selection.Clear();
            Animate();
            break;
        default:
            break;
        }
    }

    void Shelf::OnDoubleClick(POINT pt)
    {
        const Hit hit = HitAt(pt);
        if (hit.part == Part::Item)
            RunButton(Part::Open, hit.index);
    }

    void Shelf::Open(const std::vector<std::wstring>& files)
    {
        // As the top panel's Open: the file, the first of a few, or the folder of many.
        shelf::OpenFiles(files);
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

    void Shelf::Press(Part part)
    {
        switch (part)
        {
        case Part::DropDown: ToggleDropDown(); break;
        case Part::Pin: TogglePin(); break;
        case Part::Clear: Clear(); break;
        case Part::Close: SwitchOn(false); break;   // as unticking "Show Float shelf" in the tray
        default: break;
        }
    }

    void Shelf::MoveButtonFocus(bool back)
    {
        // The stops in Tab order: the list (when there is one), then the header buttons.
        std::vector<Part> stops;
        const auto entries = Entries();
        if (std::any_of(entries.begin(), entries.end(), [](const Entry& e) { return !e.label; }))
            stops.push_back(Part::None);
        for (const Part part : kHeaderButtons)
            if (part != Part::Clear || (!m_items.empty() && !m_dropDown))
                stops.push_back(part);
        const auto at = std::find(stops.begin(), stops.end(), m_keyPart);
        const size_t i = at == stops.end() ? 0 : static_cast<size_t>(at - stops.begin());
        const size_t n = stops.size();
        m_keyPart = at == stops.end() ? stops.front() : stops[(i + (back ? n - 1 : 1)) % n];
        Animate();
    }

    void Shelf::TogglePin()
    {
        const Box before = Expanded();
        if (m_edge == Edge::None)
        {
            // To the nearest edge (a side one when it is a tie).
            m_edge = shelf::SnapEdge(before, m_work, 1e9f);
            const Box rest = shelf::Dock(before, m_work, m_edge);
            m_x = rest.left;
            m_y = rest.top;
        }
        else
        {
            // Off the edge and a little inward, floating where it is.
            float dx = 0.f, dy = 0.f;
            shelf::Outward(m_edge, dx, dy);
            m_edge = Edge::None;
            const Box rest = shelf::ClampInto(before.Offset(-dx * 24.f * m_scale, -dy * 24.f * m_scale), m_work);
            m_x = rest.left;
            m_y = rest.top;
        }
        const Box after = Expanded();
        if (m_motion)
        {
            m_slideX = before.left - after.left;
            m_slideY = before.top - after.top;
        }
        m_wantOpen = true;
        RememberPlace();
        Save();
        Animate();
    }

    void Shelf::OnContextMenu(POINT pt, bool fromKeyboard)
    {
        if (Folded())
            return;
        const auto entries = Entries();
        Hit hit = !fromKeyboard ? HitAt(pt) : ItemAt(entries, m_focus) && m_keyPart == Part::None ? Hit{ Part::Item, m_focus } : Hit{};
        if (fromKeyboard)
        {
            const auto layout = CurrentLayout();
            pt = POINT{ static_cast<LONG>(layout.title.left), static_cast<LONG>(layout.header.bottom) };
            for (const auto& r : layout.rows)
                if (hit.part == Part::Item && r.index == m_focus)
                    pt = POINT{ static_cast<LONG>(r.name.left), static_cast<LONG>(r.row.bottom) };
        }
        const bool row = hit.part == Part::Item || hit.part == Part::Reveal || hit.part == Part::Remove || hit.part == Part::Open || hit.part == Part::PinItem;
        const Item* item = row ? ItemAt(entries, hit.index) : nullptr;
        std::vector<size_t> targets;   // the shelf's items the menu is for
        if (item)
        {
            m_focus = hit.index;
            if (!m_dropDown)
            {
                if (!m_selection.IsSelected(hit.index))
                    m_selection.Click(hit.index, false, false);
                targets = m_selection.Indices();
            }
            Animate();
        }
        const auto files = !item ? std::vector<std::wstring>{} : m_dropDown ? std::vector<std::wstring>{ item->path } : PathsOf(targets);
        const List list = item ? entries[hit.index].list : List::Shelf;

        wil::unique_hmenu menu(CreatePopupMenu());
        if (!menu)
            return;
        if (item)
        {
            const bool one = files.size() == 1;
            const bool pinned = IsPinned(item->path);
            AppendMenuW(menu.get(), MF_STRING, kMenuOpen, one ? L"&Open" : std::format(L"&Open {} items", files.size()).c_str());
            AppendMenuW(menu.get(), MF_STRING, kMenuReveal, L"Show in &folder");
            AppendMenuW(menu.get(), MF_STRING, kMenuCopy, L"&Copy\tCtrl+C");
            AppendMenuW(menu.get(), MF_STRING, kMenuPinItem, pinned ? L"U&npin\tP" : L"Pi&n\tP");
            const wchar_t* remove = list == List::Shelf ? L"&Remove from the shelf\tDel" : list == List::Pinned ? L"&Remove from Pinned\tDel" : L"&Remove from Recent\tDel";
            AppendMenuW(menu.get(), MF_STRING, kMenuRemove, remove);
            AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu.get(), MF_STRING, kMenuPin, m_edge == Edge::None ? L"&Pin to the nearest edge" : L"Un&pin from the edge");
        AppendMenuW(menu.get(), MF_STRING | (m_items.empty() ? MF_GRAYED : 0), kMenuClear, L"C&lear all");
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.get(), MF_STRING, kMenuClose, L"Cl&ose the shelf");

        m_menu = true;
        SetForegroundWindow(m_hwnd.get());   // so the menu closes when you click elsewhere
        const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, m_hwnd.get(), nullptr));
        m_menu = false;
        switch (cmd)
        {
        case kMenuOpen: Open(files); break;
        case kMenuReveal: shelf::ShowInFolder(files); break;
        case kMenuCopy: ShowNote(Copy(files)); break;
        case kMenuPinItem: RunButton(Part::PinItem, hit.index); break;
        case kMenuRemove:
            if (m_dropDown)
                RunButton(Part::Remove, hit.index);
            else
                RemoveAt(targets);
            break;
        case kMenuPin: TogglePin(); break;
        case kMenuClear: Clear(); break;
        case kMenuClose: SwitchOn(false); return;
        default: break;
        }
        POINT cursor{};
        GetCursorPos(&cursor);
        if (!Shown().Contains(static_cast<float>(cursor.x), static_cast<float>(cursor.y)))
            ScheduleFold(kFoldMs);
    }

    void Shelf::ScrollIntoView(size_t index)
    {
        const auto shape = Shape(Entries());
        const float top = shelf::RowTop(m_metrics, shape, index), h = shelf::RowHeight(m_metrics, shape, index);
        // A heading comes into view with the item under it.
        const float above = index > 0 && shape.rows[index - 1] == shelf::RowKind::Label ? m_metrics.label : 0.f;
        const float view = static_cast<float>(m_metrics.maxRows) * m_metrics.row;
        if (top - above < m_scrollTarget)
            m_scrollTarget = top - above;
        else if (top + h > m_scrollTarget + view)
            m_scrollTarget = top + h - view;
        m_scrollTarget = std::clamp(m_scrollTarget, 0.f, shelf::MaxScroll(m_metrics, shape));
    }

    void Shelf::MoveFocus(int delta, bool extend)
    {
        // Through the items, over the headings.
        const auto entries = Entries();
        std::vector<size_t> items;
        for (size_t i = 0; i < entries.size(); ++i)
            if (!entries[i].label)
                items.push_back(i);
        if (items.empty())
            return;
        auto at = std::lower_bound(items.begin(), items.end(), m_focus);
        long long k = at == items.end() ? static_cast<long long>(items.size()) - 1 : at - items.begin();
        if (at != items.end() && *at != m_focus && delta > 0)
            --k;   // the focus was on a heading: the first step lands on the item under it
        k = std::clamp(k + delta, 0ll, static_cast<long long>(items.size()) - 1);
        m_focus = items[static_cast<size_t>(k)];
        m_rowButton = -1;
        if (!m_dropDown)
            m_selection.Click(m_focus, false, extend);
        ScrollIntoView(m_focus);
        Animate();
    }

    void Shelf::OnKey(UINT vk)
    {
        WantOpen(true);
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (vk == VK_TAB)
        {
            m_rowButton = -1;
            MoveButtonFocus(shift);
            return;
        }
        if (m_keyPart != Part::None && (vk == VK_RETURN || vk == VK_SPACE))
        {
            Press(m_keyPart);
            return;
        }
        const auto entries = Entries();
        const Item* focused = ItemAt(entries, m_focus);
        if (!focused)
        {
            if (std::any_of(entries.begin(), entries.end(), [](const Entry& e) { return !e.label; }) && (vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END))
            {
                m_keyPart = Part::None;
                MoveFocus(vk == VK_UP || vk == VK_HOME ? -1 : 1, false);
                return;
            }
            if (vk == VK_ESCAPE && m_edge != Edge::None)
                WantOpen(false);
            return;
        }
        if (vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END || vk == VK_LEFT || vk == VK_RIGHT)
            m_keyPart = Part::None;   // back in the list
        const auto chosen = [&] { return m_dropDown ? std::vector<size_t>{} : m_selection.Count() ? m_selection.Indices() : std::vector<size_t>{ m_focus }; };
        const auto chosenFiles = [&] { return m_dropDown ? std::vector<std::wstring>{ focused->path } : PathsOf(chosen()); };
        const int buttons = static_cast<int>(std::size(shelf::kRowButtons));
        switch (vk)
        {
        case VK_UP: MoveFocus(-1, shift); break;
        case VK_DOWN: MoveFocus(1, shift); break;
        case VK_HOME: MoveFocus(-static_cast<int>(entries.size()), shift); break;
        case VK_END: MoveFocus(static_cast<int>(entries.size()), shift); break;
        case VK_LEFT:
        case VK_RIGHT:
            // Through the focused row's buttons (pin, Open, Show in folder, ×) and back to the row.
            m_rowButton = vk == VK_RIGHT ? std::min(m_rowButton + 1, buttons - 1) : std::max(m_rowButton - 1, -1);
            Animate();
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (m_rowButton >= 0)
                RunButton(shelf::kRowButtons[m_rowButton], m_focus);
            else if (vk == VK_RETURN)
                Open(chosenFiles());
            break;
        case VK_DELETE:
            if (m_dropDown)
                RunButton(Part::Remove, m_focus);
            else
                RemoveAt(chosen());
            break;
        case 'P':
            if (!ctrl)
                RunButton(Part::PinItem, m_focus);
            break;
        case VK_ESCAPE:
            m_selection.Clear();
            m_rowButton = -1;
            if (m_edge != Edge::None)
                WantOpen(false);
            Animate();
            break;
        case 'A':
            if (ctrl && !m_dropDown)
            {
                m_selection.SelectAll();
                Animate();
            }
            break;
        case 'C':
            if (ctrl)
                ShowNote(Copy(m_dropDown ? chosenFiles() : PathsOf(m_selection.HandleSet())));
            break;
        default:
            break;
        }
    }

    void Shelf::OnWheel(int delta)
    {
        const float max = shelf::MaxScroll(m_metrics, Shape(Entries()));
        if (max <= 0.f)
            return;
        m_scrollTarget = std::clamp(m_scrollTarget - static_cast<float>(delta) / WHEEL_DELTA * m_metrics.row, 0.f, max);
        m_hover = {};
        Animate();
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
            m_mouseInside = false;
            m_hover = {};
            if (!m_pressed && !m_menu && !m_dropHover)
                ScheduleFold(kFoldMs);
            Animate();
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
            OnWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_KEYDOWN:
            OnKey(static_cast<UINT>(wParam));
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
            if (header->idFrom >= kRowTipBase)
            {
                // The hovered row's buttons.
                const auto entries = Entries();
                const Item* item = ItemAt(entries, m_hover.index);
                const size_t k = header->idFrom - kRowTipBase;
                const List list = item ? entries[m_hover.index].list : List::Shelf;
                const wchar_t* tips[] = { item && IsPinned(item->path) ? L"Unpin (P)" : L"Pin, to keep it in Pinned (P)", L"Open (Enter)", L"Show in folder",
                                          list == List::Shelf    ? L"Remove from the shelf (the file stays where it is)"
                                          : list == List::Pinned ? L"Remove from Pinned (the file stays where it is)"
                                                                 : L"Remove from Recent (the file and its History entry stay)" };
                info->lpszText = const_cast<wchar_t*>(k < std::size(tips) ? tips[k] : L"");
                return 0;
            }
            switch (static_cast<Part>(header->idFrom))
            {
            case Part::DropDown:
                info->lpszText = const_cast<wchar_t*>(m_dropDown ? L"Back to the shelf" : L"Pinned items and recent conversions");
                break;
            case Part::Pin: info->lpszText = const_cast<wchar_t*>(m_edge == Edge::None ? L"Pin to the nearest edge" : L"Unpin"); break;
            case Part::Clear: info->lpszText = const_cast<wchar_t*>(L"Take everything off the shelf (the files stay where they are)"); break;
            case Part::Close: info->lpszText = const_cast<wchar_t*>(L"Close the shelf (the tray icon brings it back)"); break;
            default: break;
            }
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
        case kMsgThumb:
            OnThumb(std::unique_ptr<ThumbResult>(reinterpret_cast<ThumbResult*>(lParam)));
            return 0;
        case kMsgCheck:
            OnCheck(std::unique_ptr<CheckResult>(reinterpret_cast<CheckResult*>(lParam)));
            return 0;
        case kMsgKeep:
            OnKeep(std::unique_ptr<KeepJob>(reinterpret_cast<KeepJob*>(lParam)));
            return 0;
        case kMsgRecent:
            OnRecent(std::unique_ptr<RecentResult>(reinterpret_cast<RecentResult*>(lParam)));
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
        const auto entries = Entries();
        const auto shape = Shape(entries);
        const auto layout = shelf::LayOut(Content(), m_metrics, shape, m_scroll);
        shelf::ShelfState state{ .palette = m_palette, .controls = m_controls, .style = m_appearance.style, .metrics = m_metrics,
                                 .items = m_items, .pinned = m_pinned, .recent = m_recent, .dropDown = m_dropDown,
                                 .entries = entries, .shape = shape, .selection = m_selection, .note = m_note,
                                 .shown = Shown(), .work = m_work, .layout = layout, .edge = m_edge, .moving = m_moving, .open = m_open, .scroll = m_scroll,
                                 .hover = m_hover, .press = m_press, .pressed = m_pressed, .dropHover = m_dropHover,
                                 .active = m_active, .keyPart = m_keyPart, .focus = m_focus, .rowButton = m_rowButton };
        // Drawn in screen pixels; this moves them into the window.
        m_painter->Save();
        m_painter->Move(-static_cast<float>(m_origin.x), -static_cast<float>(m_origin.y));
        shelf::DrawShelf(*m_painter, state);
        m_painter->Restore();
        PlaceTips(shelf::ContentAlpha(m_open) > 0.f && !Folded() && !m_hiding ? &layout : nullptr);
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
