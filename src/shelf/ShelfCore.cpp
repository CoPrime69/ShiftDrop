#include "shelf/ShelfCore.h"
#include "FormatText.h"
#include "Log.h"
#include "PanelLayout.h"
#include "PathUtil.h"
#include "platform/Clock.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <utility>

using sd::shelf::Box;
using sd::shelf::Edge;
using sd::shelf::Hit;
using sd::shelf::Part;
using sd::theme::EaseOutCubic;

namespace sd
{
    namespace
    {
        constexpr float kShowMs = 240.f;
        constexpr float kHideMs = 180.f;
        constexpr float kOpenTauMs = 55.f;    // folding and unfolding
        constexpr float kSizeTauMs = 60.f;
        constexpr float kSlideTauMs = 70.f;
        constexpr float kScrollTauMs = 50.f;
        constexpr unsigned kPeekMs = 1800;    // after files arrive, a pinned shelf stays open this long
        constexpr uint64_t kNoteMs = 1800;

        enum MenuId : UINT { kMenuOpen = 1, kMenuReveal, kMenuCopy, kMenuRemove, kMenuPin, kMenuClear, kMenuClose, kMenuPinItem };

        // The header buttons Tab moves through, left to right (Clear all only while there are files).
        constexpr Part kHeaderButtons[] = { Part::DropDown, Part::Pin, Part::Clear, Part::Close };

        // The paths of a list of the shelf's items.
        std::vector<std::wstring> PathsIn(const std::vector<shelf::Item>& items)
        {
            std::vector<std::wstring> paths;
            for (const auto& item : items)
                paths.push_back(item.path);
            return paths;
        }
    }

    // ---- Items -----------------------------------------------------------------------------------

    void ShelfCore::Restore()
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
        if (!m_pins)
            m_edge = Edge::None;
        for (const auto& path : saved.items)
            m_items.push_back(Item{ path, FileName(path) });
        for (const auto& path : saved.pinned)
            m_pinned.push_back(Item{ path, FileName(path) });
        m_hidden = saved.hidden;
        m_selection.Resize(m_items.size());
        // One that can't fold away at the screen's edge would only be in the way with nothing on it.
        m_shown = shelf::Visibility(saved.shown && (m_pins || !m_items.empty()));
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

    void ShelfCore::Save() const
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

    void ShelfCore::RememberPlace()
    {
        m_place = shelf::PlaceOf(Expanded(), m_work, m_edge, m_device);
    }

    void ShelfCore::Add(const std::vector<std::wstring>& files)
    {
        if (files.empty() || !Ready())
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

    FileActionResult ShelfCore::Float(const std::vector<std::wstring>& files)
    {
        Add(files);
        const auto what = files.size() == 1 ? FileName(files[0]) : std::format(L"{} items", files.size());
        return FileActionResult{ true, std::format(L"{} on the Float shelf", what) };
    }

    void ShelfCore::SwitchOn(bool on)
    {
        if (!Ready())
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

    std::vector<std::wstring> ShelfCore::PathsOf(const std::vector<size_t>& indices) const
    {
        std::vector<std::wstring> paths;
        for (size_t i : indices)
            if (i < m_items.size())
                paths.push_back(m_items[i].path);
        return paths;
    }

    void ShelfCore::RemoveAt(std::vector<size_t> indices)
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
            m_keyPart = m_pins ? Part::Pin : Part::Close;   // Clear goes with the last file
        Save();
        Animate();   // an empty shelf stays: it is where files can be dropped
    }

    void ShelfCore::Clear()
    {
        log::Info(L"shelf: cleared {} item(s)", m_items.size());
        m_items.clear();
        m_selection = shelf::Selection();
        m_hover = {};
        if (m_keyPart == Part::Clear)
            m_keyPart = m_pins ? Part::Pin : Part::Close;
        m_scrollTarget = 0.f;
        Save();
        Animate();   // stays on screen, empty, ready for a drop
    }

    void ShelfCore::RequestThumbnails()
    {
        if (!m_worker || m_thumbPx == 0)
            return;
        for (auto* list : { &m_items, &m_pinned, &m_recent })
        for (auto& item : *list)
        {
            if (item.requested)
                continue;
            item.requested = true;
            m_worker->Submit([this, path = item.path, px = m_thumbPx](std::stop_token stop) {
                Post([this, path, look = LookAt(path, px, stop)]() mutable { OnThumb(path, std::move(look)); });
            });
        }
    }

    void ShelfCore::OnThumb(const std::wstring& path, FileLook look)
    {
        const auto same = [&](const Item& i) { return shelf::SamePath(i.path, path); };
        if (!look.exists)
        {
            // Gone from every list: the shelf's, Pinned (saved) and Recent.
            log::Info(L"shelf: {} is gone; removed", path);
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
                item.folder = look.folder;
                const auto parent = std::filesystem::path(item.path).parent_path().filename().wstring();
                const auto what = look.folder ? std::wstring(L"Folder") : SizeText(look.size);
                item.detail = parent.empty() ? what : std::format(L"{} · {}", what, parent);
                if (!picture && !look.pixels.px.empty())
                    picture = Paint().MakePicture(std::move(look.pixels));
                if (picture)
                    item.picture = picture;
            }
        Animate();
    }

    void ShelfCore::CheckFiles()
    {
        if (m_checking || (m_items.empty() && m_pinned.empty()) || !m_worker)
            return;
        m_checking = true;
        std::vector<std::wstring> paths = PathsIn(m_items);
        for (const auto& item : m_pinned)
            paths.push_back(item.path);
        m_worker->Submit([this, paths = std::move(paths)](std::stop_token) {
            std::vector<std::wstring> gone;
            for (const auto& p : paths)
                if (IsGone(p))
                    gone.push_back(p);
            Post([this, gone = std::move(gone)] { OnCheck(gone); });
        });
    }

    void ShelfCore::OnCheck(const std::vector<std::wstring>& goneFiles)
    {
        m_checking = false;
        size_t unpinned = 0;
        for (const auto& gone : goneFiles)
            unpinned += std::erase_if(m_pinned, [&](const Item& i) { return shelf::SamePath(i.path, gone); });
        if (unpinned)
        {
            log::Info(L"shelf: {} pinned item(s) were moved or deleted; unpinned", unpinned);
            Save();
            Animate();
        }
        std::vector<size_t> indices;
        for (const auto& gone : goneFiles)
            for (size_t i = 0; i < m_items.size(); ++i)
                if (shelf::SamePath(m_items[i].path, gone))
                    indices.push_back(i);
        if (indices.empty())
            return;
        log::Info(L"shelf: {} item(s) were moved or deleted; removed", indices.size());
        RemoveAt(std::move(indices));
    }

    // ---- Carry -----------------------------------------------------------------------------------

    TopPanel::ResultActions ShelfCore::CarryActions(std::vector<std::wstring> outputs)
    {
        TopPanel::ResultActions actions{};
        if (outputs.empty())
            return actions;
        const std::weak_ptr<bool> alive = m_alive;
        actions.files = outputs.size();
        actions.open = [alive, this, outputs] {
            if (!alive.expired())
                Open(outputs);
        };
        actions.reveal = [alive, this, outputs] {
            if (!alive.expired())
                ShowInFolder(outputs);
        };
        RefreshRecent();   // a conversion just finished: it is the newest of Recent conversions
        actions.drag = [alive, this, outputs] {
            if (!alive.expired())
                DragOut(outputs);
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

    std::wstring ShelfCore::Copy(const std::vector<std::wstring>& files)
    {
        if (files.empty())
            return {};
        if (!ToClipboard(files))
            return L"Could not open the clipboard";
        log::Info(L"shelf: {} file(s) on the clipboard", files.size());
        if (files.size() != 1 || !shelf::IsClipboardImage(files[0]) || !m_worker)
            return files.size() == 1 ? std::wstring(L"Copied, paste it into a folder or an app")
                                     : std::format(L"Copied {} files, paste them into a folder or an app", files.size());
        PictureToClipboard(files[0]);
        return L"Copied, paste the picture into a chat or the file into a folder";
    }

    // ---- Pinned and Recent conversions (the header's drop-down) -----------------------------------

    std::vector<ShelfCore::Entry> ShelfCore::Entries() const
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

    shelf::ListShape ShelfCore::Shape(const std::vector<Entry>& entries)
    {
        if (!m_dropDown)
        {
            auto shape = shelf::ShelfShape(m_items.size());
            shape.dropDown = shelf::DropDownWidth(Paint(), m_dropDown, m_metrics.scale);
            shape.pin = m_pins;
            return shape;
        }
        shelf::ListShape shape;
        for (const auto& e : entries)
            shape.rows.push_back(e.label ? shelf::RowKind::Label : shelf::RowKind::Item);
        shape.dropDown = shelf::DropDownWidth(Paint(), m_dropDown, m_metrics.scale);
        shape.pin = m_pins;
        return shape;
    }

    shelf::Layout ShelfCore::CurrentLayout()
    {
        return shelf::LayOut(Content(), m_metrics, Shape(Entries()), m_scroll);
    }

    std::vector<ShelfCore::Item>& ShelfCore::ItemsOf(List list)
    {
        return list == List::Pinned ? m_pinned : list == List::Recent ? m_recent : m_items;
    }

    const std::vector<ShelfCore::Item>& ShelfCore::ItemsOf(List list) const
    {
        return list == List::Pinned ? m_pinned : list == List::Recent ? m_recent : m_items;
    }

    const ShelfCore::Item* ShelfCore::ItemAt(const std::vector<Entry>& entries, size_t entry) const
    {
        if (entry >= entries.size() || entries[entry].label)
            return nullptr;
        const auto& items = ItemsOf(entries[entry].list);
        return entries[entry].index < items.size() ? &items[entries[entry].index] : nullptr;
    }

    bool ShelfCore::IsPinned(const std::wstring& path) const
    {
        return std::any_of(m_pinned.begin(), m_pinned.end(), [&](const Item& i) { return shelf::SamePath(i.path, path); });
    }

    void ShelfCore::SetPinned(const std::wstring& path, bool pin)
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

    void ShelfCore::RunButton(Part part, size_t entry)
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
        case Part::Reveal: ShowInFolder(files); break;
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

    void ShelfCore::ToggleDropDown()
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

    void ShelfCore::RefreshRecent()
    {
        if (!m_worker || !m_recentSource || !Ready())
            return;
        if (m_recentBusy)
        {
            m_recentAgain = true;
            return;
        }
        m_recentBusy = true;
        // Enough to fill the list after the hidden ones and files that are gone are left out.
        const size_t want = shelf::kRecentCount + std::min<size_t>(m_hidden.size(), 200) + 20;
        m_worker->Submit([this, source = m_recentSource, want](std::stop_token) {
            std::vector<std::wstring> outputs;
            for (auto& path : source(want))
                if (PathExists(path))
                    outputs.push_back(std::move(path));
            Post([this, outputs = std::move(outputs)]() mutable { OnRecent(std::move(outputs)); });
        });
    }

    void ShelfCore::OnRecent(std::vector<std::wstring> outputs)
    {
        m_recentBusy = false;
        std::vector<Item> recent;
        for (const auto& path : shelf::RecentList(outputs, m_hidden, shelf::kRecentCount))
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

    void ShelfCore::FilesOver(bool over)
    {
        m_dropHover = over;
        if (over)
            WantOpen(true);
        else
            ScheduleFold(kFoldMs);
        Animate();
    }

    void ShelfCore::ShowNote(std::wstring note)
    {
        m_note = std::move(note);
        m_noteUntil = platform::MonotonicMilliseconds() + kNoteMs;
        Animate();
    }

    // ---- Showing, hiding, folding -------------------------------------------------------------

    Box ShelfCore::Expanded() const
    {
        const Box b{ m_x, m_y, m_x + m_metrics.width, m_y + m_h };
        return m_moving ? b : shelf::Dock(b, m_work, m_edge);
    }

    void ShelfCore::Appearing(float& dx, float& dy) const
    {
        // A pinned shelf slides out of its edge, a floating one rises a little.
        const float away = (1.f - EaseOutCubic(m_presence)) * 18.f * m_metrics.scale;
        shelf::Outward(m_edge, dx, dy);
        if (m_edge == Edge::None)
            dy = 0.5f;
        dx *= away;
        dy *= away;
    }

    Box ShelfCore::Content() const
    {
        float dx = 0.f, dy = 0.f;
        Appearing(dx, dy);
        return Expanded().Offset(m_slideX + dx, m_slideY + dy);
    }

    Box ShelfCore::Shown() const
    {
        const Box open = Expanded().Offset(m_slideX, m_slideY);
        Box b = open;
        if (m_edge != Edge::None)
            b = shelf::Lerp(shelf::Tab(open, m_work, m_edge, m_metrics.tabThickness, m_metrics.tabLength), open, m_open);
        float dx = 0.f, dy = 0.f;
        Appearing(dx, dy);
        return b.Offset(dx, dy);
    }

    void ShelfCore::Show(bool peek)
    {
        if (!Ready())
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
            Appear();
        }
        StayOnTop();
        if (peek)
        {
            WantOpen(true);
            ScheduleFold(kPeekMs);
        }
        Animate();
    }

    void ShelfCore::Hide()
    {
        if (!m_visible)
            return;
        Leave();
        m_hiding = true;
        if (!m_motion)
            m_presence = 0.f;
        Animate();
    }

    void ShelfCore::WantOpen(bool open)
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

    void ShelfCore::ScheduleFold(unsigned delayMs)
    {
        if (m_edge != Edge::None && Ready())
            FoldLater(delayMs);
    }

    bool ShelfCore::Advance(float ms)
    {
        // Without motion everything is where it is going at once.
        const auto approach = [ms, this](float& value, float target, float tau, float close) {
            if (m_motion)
                panel::Approach(value, target, ms, tau, close);
            else
                value = target;
        };
        const float height = shelf::PanelHeight(m_metrics, Shape(Entries()));
        approach(m_open, m_wantOpen ? 1.f : 0.f, kOpenTauMs, 0.002f);
        approach(m_h, height, kSizeTauMs, 0.3f);
        approach(m_slideX, 0.f, kSlideTauMs, 0.3f);
        approach(m_slideY, 0.f, kSlideTauMs, 0.3f);
        approach(m_scroll, m_scrollTarget, kScrollTauMs, 0.3f);
        if (!m_note.empty() && platform::MonotonicMilliseconds() >= m_noteUntil)
            m_note.clear();

        if (m_hiding)
        {
            m_presence = m_motion ? std::max(0.f, m_presence - ms / kHideMs) : 0.f;
            if (m_presence <= 0.f)
            {
                m_hiding = false;
                m_visible = false;
                return false;
            }
        }
        else
        {
            m_presence = m_motion ? std::min(1.f, m_presence + ms / kShowMs) : 1.f;
        }
        const bool settled = !m_hiding && m_presence >= 1.f && m_open == (m_wantOpen ? 1.f : 0.f) && m_h == height && m_slideX == 0.f &&
                             m_slideY == 0.f && m_scroll == m_scrollTarget && m_note.empty();
        return !settled;
    }

    // ---- Mouse and keyboard ----------------------------------------------------------------------

    Hit ShelfCore::HitAt(float x, float y)
    {
        if (Folded() || m_hiding || !m_visible)
            return {};
        return shelf::HitTest(CurrentLayout(), x, y);
    }

    void ShelfCore::PointerLeft()
    {
        m_mouseInside = false;
        m_hover = {};
        if (!m_pressed && !m_menu && !m_dropHover)
            ScheduleFold(kFoldMs);
        Animate();
    }

    std::vector<std::wstring> ShelfCore::Dragged() const
    {
        if (m_press.part != Part::Item && m_press.part != Part::Footer)
            return {};
        if (m_dropDown)
        {
            // A Pinned or recent item goes out alone, like any file.
            const auto entries = Entries();
            const Item* item = ItemAt(entries, m_press.index);
            return item ? std::vector<std::wstring>{ item->path } : std::vector<std::wstring>{};
        }
        return PathsOf(m_press.part == Part::Item ? m_selection.DragSet(m_press.index) : m_selection.HandleSet());
    }

    void ShelfCore::Click(const Hit& hit, bool ctrl, bool shift)
    {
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
                m_selection.Click(hit.index, ctrl, shift);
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

    void ShelfCore::Press(Part part)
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

    void ShelfCore::MoveButtonFocus(bool back)
    {
        // The stops in Tab order: the list (when there is one), then the header buttons.
        std::vector<Part> stops;
        const auto entries = Entries();
        if (std::any_of(entries.begin(), entries.end(), [](const Entry& e) { return !e.label; }))
            stops.push_back(Part::None);
        for (const Part part : kHeaderButtons)
            if ((part != Part::Clear || (!m_items.empty() && !m_dropDown)) && (part != Part::Pin || m_pins))
                stops.push_back(part);
        const auto at = std::find(stops.begin(), stops.end(), m_keyPart);
        const size_t i = at == stops.end() ? 0 : static_cast<size_t>(at - stops.begin());
        const size_t n = stops.size();
        m_keyPart = at == stops.end() ? stops.front() : stops[(i + (back ? n - 1 : 1)) % n];
        Animate();
    }

    void ShelfCore::TogglePin()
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
            const Box rest = shelf::ClampInto(before.Offset(-dx * 24.f * m_metrics.scale, -dy * 24.f * m_metrics.scale), m_work);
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

    Hit ShelfCore::KeyHit() const
    {
        return ItemAt(Entries(), m_focus) && m_keyPart == Part::None ? Hit{ Part::Item, m_focus } : Hit{};
    }

    Box ShelfCore::KeySpot(Hit hit)
    {
        const auto layout = CurrentLayout();
        for (const auto& r : layout.rows)
            if (hit.part == Part::Item && r.index == hit.index)
                return Box{ r.name.left, r.row.bottom, r.name.left, r.row.bottom };
        return Box{ layout.title.left, layout.header.bottom, layout.title.left, layout.header.bottom };
    }

    ShelfCore::Menu ShelfCore::MenuFor(Hit hit)
    {
        Menu menu;
        menu.hit = hit;
        const auto entries = Entries();
        const bool row = hit.part == Part::Item || hit.part == Part::Reveal || hit.part == Part::Remove || hit.part == Part::Open || hit.part == Part::PinItem;
        const Item* item = row ? ItemAt(entries, hit.index) : nullptr;
        if (item)
        {
            m_focus = hit.index;
            if (!m_dropDown)
            {
                if (!m_selection.IsSelected(hit.index))
                    m_selection.Click(hit.index, false, false);
                menu.targets = m_selection.Indices();
            }
            Animate();
        }
        menu.files = !item ? std::vector<std::wstring>{} : m_dropDown ? std::vector<std::wstring>{ item->path } : PathsOf(menu.targets);
        const List list = item ? entries[hit.index].list : List::Shelf;
        const auto add = [&](UINT id, std::wstring text, bool enabled = true) { menu.entries.push_back({ id, std::move(text), enabled }); };
        if (item)
        {
            const bool one = menu.files.size() == 1;
            const bool pinned = IsPinned(item->path);
            add(kMenuOpen, one ? std::wstring(L"&Open") : std::format(L"&Open {} items", menu.files.size()));
            add(kMenuReveal, L"Show in &folder");
            add(kMenuCopy, L"&Copy\tCtrl+C");
            add(kMenuPinItem, pinned ? L"U&npin\tP" : L"Pi&n\tP");
            add(kMenuRemove, list == List::Shelf ? L"&Remove from the shelf\tDel" : list == List::Pinned ? L"&Remove from Pinned\tDel" : L"&Remove from Recent\tDel");
            add(0, L"");
        }
        if (m_pins)
            add(kMenuPin, m_edge == Edge::None ? L"&Pin to the nearest edge" : L"Un&pin from the edge");
        add(kMenuClear, L"C&lear all", !m_items.empty());
        add(0, L"");
        add(kMenuClose, L"Cl&ose the shelf");
        return menu;
    }

    void ShelfCore::RunMenu(const Menu& menu, UINT id)
    {
        switch (id)
        {
        case kMenuOpen: Open(menu.files); break;
        case kMenuReveal: ShowInFolder(menu.files); break;
        case kMenuCopy: ShowNote(Copy(menu.files)); break;
        case kMenuPinItem: RunButton(Part::PinItem, menu.hit.index); break;
        case kMenuRemove:
            if (m_dropDown)
                RunButton(Part::Remove, menu.hit.index);
            else
                RemoveAt(menu.targets);
            break;
        case kMenuPin: TogglePin(); break;
        case kMenuClear: Clear(); break;
        case kMenuClose: SwitchOn(false); break;
        default: break;
        }
    }

    void ShelfCore::ScrollIntoView(size_t index)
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

    void ShelfCore::MoveFocus(int delta, bool extend)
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

    void ShelfCore::OnKey(UINT vk, bool ctrl, bool shift)
    {
        WantOpen(true);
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

    void ShelfCore::Scroll(float rows)
    {
        const float max = shelf::MaxScroll(m_metrics, Shape(Entries()));
        if (max <= 0.f)
            return;
        m_scrollTarget = std::clamp(m_scrollTarget - rows * m_metrics.row, 0.f, max);
        m_hover = {};
        Animate();
    }

    std::wstring ShelfCore::Tip(Part part) const
    {
        const auto entries = Entries();
        const Item* item = ItemAt(entries, m_hover.index);
        const List list = item ? entries[m_hover.index].list : List::Shelf;
        switch (part)
        {
        case Part::DropDown: return m_dropDown ? L"Back to the shelf" : L"Pinned items and recent conversions";
        case Part::Pin: return m_edge == Edge::None ? L"Pin to the nearest edge" : L"Unpin";
        case Part::Clear: return L"Take everything off the shelf (the files stay where they are)";
        case Part::Close: return L"Close the shelf (the tray icon brings it back)";
        // The hovered row's buttons.
        case Part::PinItem: return item && IsPinned(item->path) ? L"Unpin (P)" : L"Pin, to keep it in Pinned (P)";
        case Part::Open: return L"Open (Enter)";
        case Part::Reveal: return L"Show in folder";
        case Part::Remove:
            return list == List::Shelf    ? L"Remove from the shelf (the file stays where it is)"
                   : list == List::Pinned ? L"Remove from Pinned (the file stays where it is)"
                                          : L"Remove from Recent (the file and its History entry stay)";
        default: return {};
        }
    }

    // ---- Drawing ---------------------------------------------------------------------------------

    void ShelfCore::Draw()
    {
        const auto entries = Entries();
        const auto shape = Shape(entries);
        const auto layout = shelf::LayOut(Content(), m_metrics, shape, m_scroll);
        const shelf::ShelfState state{ .palette = m_palette, .controls = m_controls, .style = m_appearance.style, .metrics = m_metrics,
                                 .items = m_items, .pinned = m_pinned, .recent = m_recent, .dropDown = m_dropDown,
                                 .entries = entries, .shape = shape, .selection = m_selection, .note = m_note,
                                 .shown = Shown(), .work = m_work, .layout = layout, .edge = m_edge, .moving = m_moving, .open = m_open, .scroll = m_scroll,
                                 .hover = m_hover, .press = m_press, .pressed = m_pressed, .dropHover = m_dropHover,
                                 .active = m_active, .keyPart = m_keyPart, .focus = m_focus, .rowButton = m_rowButton };
        shelf::DrawShelf(Paint(), state);
    }
}
