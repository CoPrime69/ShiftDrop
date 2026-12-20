// Merge PDFs (and Edit PDF with several files): the dropped PDFs in Explorer's order, top to
// bottom; drag (or Alt+Up/Down) to change the order, Delete to leave one out, Enter to merge.
// More... shows every page in the page view (PageView.h), whose Back comes back here with the
// page edits kept, and with the PDFs its Add files... brought in at the end of the list.
#include "pdf/MergeView.h"
#include "EditorChrome.h"
#include "FormatText.h"
#include "KitButtons.h"
#include "KitDrawing.h"
#include "PathUtil.h"
#include "pdf/PageEdits.h"
#include "pdf/PdfDoc.h"
#include "pdf/PdfModule.h"
#include "pdf/ScrollList.h"
#include "platform/WinTypes.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <memory>
#include <thread>

namespace sd::pdf
{
    namespace
    {
        // DIPs
        constexpr float kMargin = 16.f, kHeader = 56.f, kRowH = 50.f, kFooter = chrome::kFooterHeight, kButtonW = 104.f, kButtonH = 32.f;

        struct Item
        {
            uint32_t file = 0;      // index in the drop: the page plan and the file's tag go by it
            std::wstring path;
            uint64_t bytes = 0;
            long long pages = -1;   // -1 while counting, -2 unreadable
        };

        struct Counted
        {
            uint32_t file = 0;
            long long pages = -2;
        };

        class MergeView final : public canvas::HostedView
        {
        public:
            MergeView(MergeRequest request, PageHost& host)
                : m_host(host), m_files(std::move(request.files)), m_names(std::move(request.names)), m_edit(request.edit), m_done(std::move(request.done))
            {
                for (uint32_t i = 0; i < m_files.size(); ++i)
                    m_items.push_back(MakeItem(i, m_files[i]));
                m_planOrder = Order();
                // In ButtonId order.
                m_buttons.push_back(kit::Button{ L"More…", 0, false, true, {}, [this] { More(); } });
                m_buttons.push_back(kit::Button{ L"Cancel", 0, false, true, {}, [this] { Cancel(); } });
                m_buttons.push_back(kit::Button{ L"Merge", 0, true, true, {}, [this] { Finish(); } });
            }

            std::wstring Title() const override { return m_edit ? (m_names.empty() ? L"Edit PDFs" : L"Edit files") : L"Merge PDFs"; }

            // Edit PDF starts with every page in the page view; the list shows after Back.
            void Start() override
            {
                StartCounting(m_items);
                if (m_edit && !More())
                    m_host.Show(true);
            }

        private:
            enum ButtonId { kMore, kCancel, kMerge };

            size_t MinFiles() const { return m_edit ? 1 : 2; }   // a merge needs two files

            std::vector<uint32_t> Order() const
            {
                std::vector<uint32_t> order;
                for (const auto& i : m_items)
                    order.push_back(i.file);
                return order;
            }

            static Item MakeItem(uint32_t file, const std::wstring& path)
            {
                std::error_code ec;
                const auto size = std::filesystem::file_size(path, ec);
                return Item{ file, path, ec ? 0 : size };
            }

            void StartCounting(const std::vector<Item>& items)
            {
                // Page counts read on a worker (QPDF opens each file); posted back one by one.
                std::thread([this, post = m_host.Post(), items, stop = m_stop] {
                    for (const auto& item : items)
                    {
                        if (stop->load())
                            return;
                        std::vector<uint32_t> counts;
                        std::wstring error;
                        Counted counted{ item.file };
                        try
                        {
                            if (CountPages({ item.path }, counts, error) && !counts.empty())
                                counted.pages = counts.front();
                        }
                        catch (...)
                        {
                        }
                        post([this, counted] {
                            for (auto& i : m_items)
                                if (i.file == counted.file)
                                    i.pages = counted.pages;
                            m_host.Redraw();
                        });
                    }
                }).detach();
            }

            void Closing() override
            {
                m_stop->store(true);
                // The edited pages go with the export when it uses them; otherwise nothing reads them now.
                if (!m_editFolder.empty() && !m_exported)
                    RemoveEditFolder(m_editFolder);
            }

            // ---- The page view ------------------------------------------------------------------

            // The page plan holds changes the user would lose by closing.
            bool PagesChanged() const
            {
                if (!m_hasPlan)
                    return false;
                std::vector<uint32_t> counts(m_files.size(), 0);
                for (const auto& i : m_items)
                {
                    if (i.pages < 0)
                        return true;
                    counts[i.file] = static_cast<uint32_t>(i.pages);
                }
                return EditedPages(m_plan) > 0 || m_plan != AllPages(counts, Order());
            }

            bool More()
            {
                PageViewRequest request;
                request.kind = m_edit ? PageViewKind::Edit : PageViewKind::Merge;
                request.files = m_files;
                request.names = m_names;
                request.order = Order();
                if (m_hasPlan)
                    request.plan = m_plan;
                request.changed = PagesChanged();
                request.editFolder = m_editFolder;
                // The list stays (hidden) while the pages are up; it goes only with them.
                request.save = [this, closed = m_stop](PageViewResult result) {
                    if (closed->load())
                        return;
                    TakePages(std::move(result));
                    if (!Finish())   // deletes this when it goes ahead
                    {
                        m_host.Show(false);
                        m_host.Redraw();
                    }
                };
                request.back = [this, closed = m_stop](PageViewResult result) {
                    if (closed->load())
                        return;
                    TakePages(std::move(result));
                    m_notice.clear();
                    m_host.Show(true);
                    m_host.Redraw();
                };
                request.cancelled = [this, closed = m_stop] {
                    if (closed->load())
                        return;
                    m_editFolder.clear();   // the page view removed it
                    m_host.Close();         // deletes this
                };
                if (!m_host.OpenPages(std::move(request)))
                {
                    m_notice = L"The pages cannot be shown.";
                    m_host.Redraw();
                    return false;
                }
                m_host.Hide();
                return true;
            }

            // The page view's plan and edits, and the files its Add files... brought in: they join
            // the list at the end, in the order they were added (as the page view shows them).
            void TakePages(PageViewResult result)
            {
                m_plan = std::move(result.plan);
                m_hasPlan = true;
                m_editFolder = std::move(result.editFolder);
                const size_t known = m_files.size();
                if (result.files.size() > known)
                {
                    m_files = std::move(result.files);
                    std::vector<Item> added;
                    for (const auto f : result.order)
                        if (f >= known && f < m_files.size())
                            added.push_back(MakeItem(f, m_files[f]));
                    m_items.insert(m_items.end(), added.begin(), added.end());
                    StartCounting(added);
                }
                m_planOrder = Order();
            }

            // ---- The list -----------------------------------------------------------------------

            bool Finish()
            {
                const auto order = Order();
                PagePlan plan;
                if (m_hasPlan)
                    plan = InListOrder(m_plan, order);
                if (order.size() < MinFiles() || (m_hasPlan && plan.empty()))
                {
                    m_host.Beep();   // nothing left to write
                    return false;
                }
                std::vector<std::wstring> ordered;
                for (const auto f : order)
                    ordered.push_back(m_files[f]);
                m_exported = EditedPages(plan) > 0;   // the export removes the edited pages once written
                auto done = std::move(m_done);
                m_host.Close();   // deletes this
                done(std::move(ordered), std::move(plan));
                return true;
            }

            void Cancel()
            {
                if (PagesChanged() && !m_host.ConfirmDiscard(Title()))
                    return;
                m_host.Close();   // deletes this
            }

            // The list changed: the page plan follows the files' new order.
            void ListChanged()
            {
                const auto order = Order();
                if (m_hasPlan)
                {
                    bool regrouped = false;
                    m_plan = PlanForFileOrder(m_plan, m_planOrder, order, &regrouped);
                    if (regrouped)
                        m_notice = L"Pages you had moved in among another file's are back with their own file.";
                }
                m_planOrder = order;
                EnsureVisible(m_focus);
                m_host.Redraw();
            }

            D2D1_RECT_F ListRect(D2D1_SIZE_F size) const { return D2D1_RECT_F{ kMargin, kHeader, size.width - kMargin, size.height - kFooter }; }
            float ListHeight() const
            {
                const auto list = ListRect(m_size);
                return list.bottom - list.top;
            }

            void Layout(D2D1_SIZE_F size) override
            {
                m_size = size;
                const float y = size.height - kFooter + (kFooter - kButtonH) / 2.f;
                m_buttons[kMerge].rect = D2D1_RECT_F{ size.width - kMargin - kButtonW, y, size.width - kMargin, y + kButtonH };
                m_buttons[kCancel].rect = D2D1_RECT_F{ m_buttons[kMerge].rect.left - 8.f - kButtonW, y, m_buttons[kMerge].rect.left - 8.f, y + kButtonH };
                m_buttons[kMore].rect = D2D1_RECT_F{ m_buttons[kCancel].rect.left - 8.f - kButtonW, y, m_buttons[kCancel].rect.left - 8.f, y + kButtonH };
                const auto list = ListRect(size);
                m_scroll.cellWidth = std::max(1.f, list.right - list.left);
                m_scroll.rowHeight = kRowH;
                m_scroll.columns = 1;
                m_scroll.Clamp(m_items.size(), list.bottom - list.top);
            }

            void EnsureVisible(size_t index) { m_scroll.Reveal(index, m_items.size(), ListHeight()); }

            void MoveFile(int delta)
            {
                if (m_items.empty())
                    return;
                const size_t to = delta < 0 ? (m_focus == 0 ? 0 : m_focus - 1) : std::min(m_items.size(), m_focus + 2);
                m_focus = MoveItems(m_items, { m_focus }, to).front();
                ListChanged();
            }

            void Remove()
            {
                if (m_items.size() <= MinFiles())
                {
                    m_host.Beep();
                    return;
                }
                const auto next = RemoveItems(m_items, { m_focus });
                m_focus = next < 0 ? 0 : static_cast<size_t>(next);
                m_scroll.Clamp(m_items.size(), ListHeight());
                ListChanged();
            }

            // The document's name for its laid-out pages (Edit on a Word file), else the file's.
            std::wstring Name(const Item& item) const { return item.file < m_names.size() && !m_names[item.file].empty() ? m_names[item.file] : FileName(item.path); }

            std::wstring Details(const Item& item) const
            {
                std::wstring pages = item.pages == -1 ? L"counting pages…" : item.pages == -2 ? L"cannot be read" : item.pages == 1 ? L"1 page" : std::format(L"{} pages", item.pages);
                if (m_hasPlan && item.pages >= 0)
                    pages = std::format(L"{} of {}", PagesKept(m_plan, item.file), pages);
                return std::format(L"{} · {}", pages, SizeText(item.bytes));
            }

            void Paint(D2D1_SIZE_F size) override
            {
                const auto& c = Theme();
                long long total = 0;
                bool counting = false;
                for (const auto& i : m_items)
                {
                    if (i.pages >= 0)
                        total += i.pages;
                    counting |= i.pages == -1;
                }
                if (m_hasPlan)
                    total = static_cast<long long>(InListOrder(m_plan, Order()).size());
                const std::wstring heading = m_edit ? std::format(L"Edit {} {}, top to bottom", m_items.size(), m_names.empty() ? L"PDFs" : L"files") : std::format(L"Merge {} PDFs, top to bottom", m_items.size());
                P().Text(heading, kit::LineFont(chrome::kPanelTitle, true), D2D1_RECT_F{ kMargin, 8.f, size.width - kMargin, 34.f }, c.text);
                std::wstring hint = L"Drag to reorder · Alt+↑/↓ moves · Delete leaves one out · More… (Alt+M) shows every page";
                bool notice = true;
                if (!m_notice.empty())
                    hint = m_notice;
                else if (m_hasPlan && !FilesStayTogether(m_plan))
                    hint = L"Some pages sit among another file's. Moving a file here puts its pages back together.";
                else
                    notice = false;
                P().Text(hint, kit::LineFont(12.f), D2D1_RECT_F{ kMargin, 32.f, size.width - kMargin, 50.f }, notice ? c.text : c.textDim);

                const auto list = ListRect(size);
                P().Clip(list);
                const auto [first, end] = m_scroll.Visible(m_items.size(), list.bottom - list.top);
                for (size_t i = first; i < end; ++i)
                {
                    const float top = list.top + static_cast<float>(i) * kRowH - m_scroll.offset;
                    // Each file a card: its place, its tag, its name over its pages and size (the kit's Merge list).
                    const auto row = D2D1_RECT_F{ list.left, top + 3.f, list.right, top + kRowH - 3.f };
                    const bool dragged = m_drag.dragging && i == m_focus;
                    kit::FillRound(P(), row, i == m_focus ? (dragged ? theme::WithAlpha(c.accentSoft, 0.5f) : c.accentSoft) : c.control, kit::kControlRadius);
                    kit::StrokeRound(P(), row, i == m_focus ? c.accent : c.controlLine, 1.f, kit::kControlRadius);
                    const auto& item = m_items[i];
                    P().Text(std::format(L"{}", i + 1), kit::LineFont(12.f, false, kit::Side::Right), D2D1_RECT_F{ row.left, row.top, row.left + 24.f, row.bottom }, c.textDim);
                    // The file's tag, as its pages carry it in the page view.
                    const auto letter = FileTagLetter(item.file);
                    const float cy = (row.top + row.bottom) / 2.f, tagW = std::max(20.f, 10.f + 7.f * static_cast<float>(letter.size()));
                    const auto tag = D2D1_RECT_F{ row.left + 34.f, cy - 10.f, row.left + 34.f + tagW, cy + 10.f };
                    P().FillRounded(tag, 4.f, FileTagColor(item.file), 1.f);
                    P().Text(letter, kit::LineFont(11.f, true, kit::Side::Middle), tag, D2D1_COLOR_F{ 1, 1, 1, 1 });
                    P().Text(Name(item), kit::LineFont(13.f), D2D1_RECT_F{ tag.right + 10.f, cy - 17.f, row.right - 12.f, cy + 1.f }, c.text);
                    P().Text(Details(item), kit::LineFont(11.5f), D2D1_RECT_F{ tag.right + 10.f, cy, row.right - 12.f, cy + 16.f }, c.textDim);
                }
                if (m_drag.dragging)
                {
                    const float y = list.top + static_cast<float>(m_insert) * kRowH - m_scroll.offset;
                    P().FillBox(D2D1_RECT_F{ list.left + 4.f, y - 1.5f, list.right - 4.f, y + 1.5f }, c.accent);
                }
                P().Unclip();

                const std::wstring summary = counting && !m_hasPlan ? std::wstring(L"Counting pages…") : total == 1 ? std::wstring(L"1 page in all") : std::format(L"{} pages in all", total);
                kit::DrawFooterBar(P(), Theme(), D2D1_RECT_F{ 0, size.height - kFooter, size.width, size.height }, summary, m_buttons[kMore].rect.left, -1.f);
                m_buttons[kMerge].text = m_edit && m_items.size() == 1 ? L"Save" : L"Merge";
                m_buttons[kMerge].enabled = m_items.size() >= MinFiles() && (!m_hasPlan || total > 0);
                m_row.Draw(P(), Theme(), m_buttons);
            }

            void Key(unsigned vk, canvas::Modifiers held) override
            {
                m_held = held;
                OnKey(vk, false);   // may delete this
            }
            bool SysKey(unsigned vk, canvas::Modifiers held) override
            {
                m_held = held;
                return OnKey(vk, true);   // may delete this
            }

            void Down(D2D1_POINT_2F p, Press button, int clicks, canvas::Modifiers) override
            {
                if (button != Press::Main || clicks == 2)
                    return;
                if (m_row.Down(m_buttons, p))
                {
                    if (m_row.Held())
                    {
                        m_host.Capture(true);
                        m_host.Redraw();
                    }
                    return;
                }
                const auto list = ListRect(m_size);
                const auto row = m_scroll.ItemAt(p.x - list.left, p.y - list.top, m_items.size());
                if (row >= 0 && p.y >= list.top && p.y < list.bottom)
                {
                    m_focus = static_cast<size_t>(row);
                    m_drag.Press(p.x, p.y);
                    m_host.Capture(true);
                    m_host.Redraw();
                }
            }
            void Move(D2D1_POINT_2F p, canvas::Modifiers) override
            {
                if (m_row.Move(m_buttons, p))
                    m_host.Redraw();
                if (m_row.Held() || !m_drag.pressed)
                    return;
                m_drag.Move(p.x, p.y, m_host.DragDistance().height);
                if (m_drag.dragging)
                {
                    const auto list = ListRect(m_size);
                    m_scroll.EdgeScroll(p.y - list.top, list.bottom - list.top, m_items.size());
                    m_insert = m_scroll.InsertAt(p.x - list.left, p.y - list.top, m_items.size());
                    m_host.Redraw();
                }
            }
            void Up(D2D1_POINT_2F p, Press button, canvas::Modifiers) override
            {
                if (button != Press::Main)
                    return;
                if (m_row.Held())
                {
                    const auto action = m_row.Up(m_buttons, p);
                    m_host.Capture(false);
                    m_host.Redraw();
                    if (action)
                        action();   // may close the window: nothing after this touches members
                    return;
                }
                if (!m_drag.pressed)
                    return;
                const bool dragged = m_drag.dragging;
                m_drag.Reset();
                m_host.Capture(false);
                if (dragged)
                {
                    m_focus = MoveItems(m_items, { m_focus }, m_insert).front();
                    ListChanged();
                }
                m_host.Redraw();
            }
            void Leave() override
            {
                if (m_row.Leave())
                    m_host.Redraw();
            }
            void CaptureLost(bool toUs) override
            {
                if (m_row.Cancel())
                    m_host.Redraw();
                if (m_drag.pressed && !toUs)
                {
                    m_drag.Reset();
                    m_host.Redraw();
                }
            }
            void Wheel(D2D1_POINT_2F, int delta, canvas::Modifiers) override
            {
                m_scroll.Wheel(delta, 2.f, m_items.size(), ListHeight());
                m_host.Redraw();
            }
            canvas::CursorShape CursorAt(D2D1_POINT_2F, canvas::Modifiers) override { return canvas::CursorShape::Arrow; }

            bool OnKey(unsigned key, bool alt)
            {
                const bool move = alt || m_held.ctrl;
                switch (key)
                {
                case VK_UP:
                    if (move)
                        MoveFile(-1);
                    else if (m_focus > 0)
                        --m_focus;
                    break;
                case VK_DOWN:
                    if (move)
                        MoveFile(+1);
                    else if (m_focus + 1 < m_items.size())
                        ++m_focus;
                    break;
                case VK_HOME:
                    m_focus = 0;
                    break;
                case VK_END:
                    m_focus = m_items.empty() ? 0 : m_items.size() - 1;
                    break;
                case VK_DELETE:
                    Remove();
                    break;
                case 'M':
                    if (!alt)
                        return false;
                    More();
                    return true;
                case VK_RETURN:
                    Finish();   // may delete this
                    return true;
                case VK_ESCAPE:
                    Cancel();   // may delete this
                    return true;
                default:
                    return false;   // Alt+F4 and the rest are the window's
                }
                EnsureVisible(m_focus);
                m_host.Redraw();
                return true;
            }

            Painter& P() const { return m_host.ViewPainter(); }
            const theme::EditorPalette& Theme() const { return m_host.Colours(); }

            PageHost& m_host;
            D2D1_SIZE_F m_size{};
            canvas::Modifiers m_held;   // with the key that is being handled
            std::vector<kit::Button> m_buttons;
            kit::ButtonRow m_row;

            std::vector<std::wstring> m_files;   // as dropped; Item::file and the plan point here
            std::vector<std::wstring> m_names;   // what each is called (MergeRequest)
            bool m_edit = false;
            std::function<void(std::vector<std::wstring>, PagePlan)> m_done;
            std::vector<Item> m_items;
            std::shared_ptr<std::atomic<bool>> m_stop = std::make_shared<std::atomic<bool>>(false);

            // The page view's plan, once it was used (file indices into m_files), and the list order
            // it was made for.
            PagePlan m_plan;
            bool m_hasPlan = false, m_exported = false;
            std::vector<uint32_t> m_planOrder;
            std::wstring m_editFolder, m_notice;

            size_t m_focus = 0, m_insert = 0;
            ScrollList m_scroll;
            DragGesture m_drag;
        };
    }

    std::unique_ptr<canvas::HostedView> MakeMergeView(MergeRequest request, PageHost& host)
    {
        return std::make_unique<MergeView>(std::move(request), host);
    }
}
