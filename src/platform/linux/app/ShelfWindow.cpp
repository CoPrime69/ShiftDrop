#include "platform/linux/app/ShelfWindow.h"
#include "Accent.h"
#include "Brand.h"
#include "Log.h"
#include "PanelDrawing.h"
#include "Utf.h"
#include "platform/linux/Thumbnail.h"
#include "platform/linux/CairoPainter.h"
#include "platform/linux/app/Carry.h"
#include "platform/linux/app/DrawnWindow.h"
#include "platform/linux/app/Keys.h"
#include "platform/linux/app/WheelIcons.h"

#include <gdk/gdkkeysyms.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <format>
#include <sys/stat.h>
#include <utility>

using sd::shelf::Box;
using sd::shelf::Hit;
using sd::shelf::Part;

namespace sd::linuxapp
{
    namespace
    {
        constexpr float kPadDip = 26.f;        // shadow room around the panel, as on Windows
        constexpr guint kCheckMs = 4000;       // files that disappeared are dropped this often
        constexpr guint kBeatMs = 200;         // its steps while the desktop gives it no frames (JobPanel.cpp)

        // The key as ShelfCore takes it; 0 for one it has no use for.
        UINT KeyOf(guint key)
        {
            switch (const UINT vk = WindowsKey(key))
            {
            case VK_TAB: case VK_RETURN: case VK_SPACE: case VK_ESCAPE: case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT:
            case VK_HOME: case VK_END: case VK_DELETE: case 'A': case 'C': case 'P': return vk;
            default: return 0;
            }
        }

        // A menu entry's text as GTK writes it, with the letter that picks it after "_", and its key.
        std::pair<std::string, const char*> MenuText(const std::wstring& text)
        {
            const size_t tab = text.find(L'\t');
            std::wstring label;
            for (const wchar_t c : text.substr(0, tab))
                label += c == L'&' ? std::wstring(L"_") : c == L'_' ? std::wstring(L"__") : std::wstring(1, c);
            const std::wstring key = tab == std::wstring::npos ? std::wstring() : text.substr(tab + 1);
            return { Narrow(label), key == L"Ctrl+C" ? "<Control>c" : key == L"Del" ? "Delete" : key == L"P" ? "p" : nullptr };
        }

        // One pixel, for a tooltip that is for that place alone; good until the next call.
        const GdkRectangle* Spot(int x, int y)
        {
            static GdkRectangle spot;
            spot = { x, y, 1, 1 };
            return &spot;
        }
    }

    struct Shelf::Window
    {
        Shelf& shelf;
        GtkApplication* app;
        Needs needs;
        bool dark = false;
        CairoPainter painter;
        GtkWindow* window = nullptr;        // made when it is first shown, then kept
        GtkWidget* area = nullptr;
        GtkWidget* menu = nullptr;          // open, or null
        unsigned menus = 0;                 // how many there have been
        guint tick = 0;                     // the frame callback
        guint beat = 0;                     // kBeatMs
        guint check = 0;                    // kCheckMs
        gint64 lastMoved = 0;
        D2D1_POINT_2F pressedAt{};
        bool draggingOut = false;           // our own drag: never accept it back
        GdkContentProvider* copied = nullptr;   // what we last put on the clipboard
        Box clickable;
        std::wstring spoken;

        Window(Shelf& s, GtkApplication* a, Needs n)
            : shelf(s), app(a), needs(std::move(n)), painter(kDrawnFonts, ThemeIcons(gtk_icon_theme_get_for_display(gdk_display_get_default())))
        {
        }
        ~Window()
        {
            StopMoving();
            StopChecking();
            g_clear_object(&copied);
            if (window)
            {
                CloseMenu();
                gtk_window_destroy(window);
            }
        }

        void StopMoving()
        {
            if (tick && area)
                gtk_widget_remove_tick_callback(area, std::exchange(tick, 0));
            if (beat)
                g_source_remove(std::exchange(beat, 0));
        }
        void StopChecking()
        {
            if (check)
                g_source_remove(std::exchange(check, 0));
        }

        // Only the panel takes the mouse: what is under the empty room around it stays in reach.
        void Reach()
        {
            GdkSurface* surface = gtk_native_get_surface(GTK_NATIVE(window));
            const Box b = shelf.Shown();
            if (!surface || b == clickable)
                return;
            clickable = b;
            const cairo_rectangle_int_t box{ static_cast<int>(std::floor(b.left)), static_cast<int>(std::floor(b.top)), static_cast<int>(std::ceil(b.Width())),
                                             static_cast<int>(std::ceil(b.Height())) };
            cairo_region_t* region = cairo_region_create_rectangle(&box);
            gdk_surface_set_input_region(surface, region);
            cairo_region_destroy(region);
        }

        // To where it is by now. False once nothing moves any more.
        bool Move()
        {
            const gint64 now = g_get_monotonic_time();
            const bool moving = shelf.Advance(static_cast<float>(std::min<gint64>(now - std::exchange(lastMoved, now), 50'000)) / 1000.f);
            if (!shelf.m_visible)
            {
                gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
                return false;
            }
            Reach();
            gtk_widget_queue_draw(area);
            return moving;
        }

        void Animate()
        {
            if (!window || !shelf.m_visible)
                return;
            Say();
            Reach();
            gtk_widget_queue_draw(area);
            if (tick)
                return;
            lastMoved = g_get_monotonic_time();
            tick = gtk_widget_add_tick_callback(area, [](GtkWidget*, GdkFrameClock*, gpointer data) -> gboolean {
                auto& w = *static_cast<Window*>(data);
                if (w.Move())
                    return G_SOURCE_CONTINUE;
                w.tick = 0;
                if (w.beat)
                    g_source_remove(std::exchange(w.beat, 0));
                return G_SOURCE_REMOVE;
            }, this, nullptr);
            if (!beat)
                beat = g_timeout_add(kBeatMs, [](gpointer data) -> gboolean {
                    auto& w = *static_cast<Window*>(data);
                    if (g_get_monotonic_time() - w.lastMoved < kBeatMs * 1000 || w.Move())
                        return G_SOURCE_CONTINUE;
                    w.beat = 0;
                    w.StopMoving();
                    return G_SOURCE_REMOVE;
                }, this);
        }

        // For screen readers: where the keyboard is.
        void Say()
        {
            const auto entries = shelf.Entries();
            std::wstring words = L"Float shelf";
            if (shelf.m_keyPart != Part::None)
                words = shelf.m_keyPart == Part::Clear ? std::wstring(L"Clear all") : Tip(shelf.m_keyPart);
            else if (const auto* item = shelf.ItemAt(entries, shelf.m_focus))
            {
                words = std::format(L"{}{}{}, {} of {}", item->name, item->detail.empty() ? L"" : L", ", item->detail, shelf.m_focus + 1, entries.size());
                if (shelf.m_rowButton >= 0)
                    words = std::format(L"{}: {}", item->name, Tip(shelf::kRowButtons[shelf.m_rowButton]));
            }
            else
                words += shelf.m_dropDown ? L", pinned and recent" : L", empty. Drag files here to keep them for later.";
            if (!shelf.m_note.empty())
                words = shelf.m_note + L". " + words;
            if (words == spoken)
                return;
            spoken = std::move(words);
            gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(spoken).c_str(), -1);
        }
        std::wstring Tip(Part part) const
        {
            return part == Part::Close ? std::wstring(L"Close the shelf (the next file you float, or Settings, brings it back)") : shelf.ShelfCore::Tip(part);
        }

        void CloseMenu()
        {
            shelf.m_menu = false;
            if (menu)
                gtk_widget_unparent(std::exchange(menu, nullptr));
        }
        void ShowMenu(Hit hit, const Box& at)
        {
            CloseMenu();
            struct Open
            {
                Window* window;
                ShelfCore::Menu what;
            };
            auto* open = new Open{ this, shelf.MenuFor(hit) };
            GSimpleActionGroup* actions = g_simple_action_group_new();
            GMenu* model = g_menu_new();
            GMenu* section = g_menu_new();
            const auto end = [&] {
                g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
                g_object_unref(section);
            };
            for (const auto& entry : open->what.entries)
            {
                if (!entry.id)
                {
                    end();
                    section = g_menu_new();
                    continue;
                }
                const auto name = std::format("pick{}", entry.id);
                GSimpleAction* action = g_simple_action_new(name.c_str(), nullptr);
                g_simple_action_set_enabled(action, entry.enabled);
                g_object_set_data(G_OBJECT(action), "id", GUINT_TO_POINTER(entry.id));
                g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction* a, GVariant*, Open* o) {
                                     Window& w = *o->window;
                                     w.shelf.RunMenu(o->what, GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(a), "id")));
                                 }), open);
                g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(action));
                g_object_unref(action);
                const auto [label, accel] = MenuText(entry.text);
                GMenuItem* item = g_menu_item_new(label.c_str(), ("shelf." + name).c_str());
                if (accel)
                    g_menu_item_set_attribute(item, "accel", "s", accel);
                g_menu_append_item(section, item);
                g_object_unref(item);
            }
            end();
            menu = gtk_popover_menu_new_from_model(G_MENU_MODEL(model));
            g_object_unref(model);
            gtk_widget_insert_action_group(menu, "shelf", G_ACTION_GROUP(actions));
            g_object_unref(actions);
            g_object_set_data_full(G_OBJECT(menu), "open", open, [](gpointer data) { delete static_cast<Open*>(data); });
            gtk_widget_set_parent(menu, area);
            gtk_popover_set_has_arrow(GTK_POPOVER(menu), FALSE);
            gtk_widget_set_halign(menu, GTK_ALIGN_START);
            const GdkRectangle spot{ static_cast<int>(at.left), static_cast<int>(at.top), std::max(1, static_cast<int>(at.Width())), std::max(1, static_cast<int>(at.Height())) };
            gtk_popover_set_pointing_to(GTK_POPOVER(menu), &spot);
            g_signal_connect(menu, "closed", G_CALLBACK(+[](GtkPopover*, Window* w) {
                                 w->shelf.m_menu = false;
                                 // What was picked runs after this: the menu goes once it has.
                                 w->shelf.Post([w, which = w->menus] {
                                     if (w->menus == which)
                                         w->CloseMenu();
                                 });
                             }), this);
            ++menus;
            shelf.m_menu = true;
            gtk_popover_popup(GTK_POPOVER(menu));
        }

        void Create()
        {
            area = gtk_drawing_area_new();
            window = NewDrawnWindow(app, area);
            gtk_window_set_title(window, Narrow(L"" SD_NAME L" Float shelf").c_str());
            clickable = {};
            spoken.clear();
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), [](GtkDrawingArea*, cairo_t* cr, int, int, gpointer data) {
                auto& w = *static_cast<Window*>(data);
                const float opacity = theme::EaseOutCubic(w.shelf.m_presence);
                if (opacity < 1.f)
                    cairo_push_group(cr);
                w.painter.Begin(cr);
                w.shelf.Draw();
                if (opacity < 1.f)
                {
                    cairo_pop_group_to_source(cr);
                    cairo_paint_with_alpha(cr, opacity);
                }
            }, this, nullptr);
            AddMouse();
            AddDragging();

            GtkEventController* keys = gtk_event_controller_key_new();
            g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state, Window* w) -> gboolean {
                                 const bool ctrl = state & GDK_CONTROL_MASK;
                                 const bool shift = state & GDK_SHIFT_MASK;
                                 if (key == GDK_KEY_Menu || (shift && key == GDK_KEY_F10))
                                 {
                                     const Hit hit = w->shelf.KeyHit();
                                     w->ShowMenu(hit, w->shelf.KeySpot(hit));
                                     return TRUE;
                                 }
                                 const UINT code = KeyOf(key);
                                 if (!code || (state & (GDK_ALT_MASK | GDK_SUPER_MASK)))
                                     return FALSE;
                                 w->shelf.OnKey(code, ctrl, shift);
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(GTK_WIDGET(window), keys);
            g_signal_connect_swapped(window, "notify::is-active", G_CALLBACK(+[](Window* w) {
                                         w->shelf.m_active = gtk_window_is_active(w->window);
                                         w->Animate();
                                     }), this);
            g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow*, Window* w) -> gboolean {
                                 w->shelf.SwitchOn(false);
                                 return TRUE;
                             }), this);

            gtk_widget_set_has_tooltip(area, TRUE);
            g_signal_connect(area, "query-tooltip", G_CALLBACK(+[](GtkWidget*, int x, int y, gboolean keyboard, GtkTooltip* tooltip, Window* w) -> gboolean {
                                 if (keyboard || w->menu)
                                     return FALSE;
                                 const auto tip = w->Tip(w->shelf.HitAt(static_cast<float>(x), static_cast<float>(y)).part);
                                 if (tip.empty())
                                     return FALSE;
                                 gtk_tooltip_set_text(tooltip, Narrow(tip).c_str());
                                 gtk_tooltip_set_tip_area(tooltip, Spot(x, y));   // asked again as the mouse moves on
                                 return TRUE;
                             }), this);
        }

        void AddMouse()
        {
            GtkEventController* motion = gtk_event_controller_motion_new();
            const auto moved = +[](GtkEventControllerMotion* controller, double x, double y, Window* w) {
                auto& s = w->shelf;
                s.m_mouseInside = true;
                // Picked up by its header (the title is part of it): the desktop moves it.
                if (s.m_pressed && (s.m_press.part == Part::Header || s.m_press.part == Part::DropDown) &&
                    gtk_drag_check_threshold(w->area, static_cast<int>(w->pressedAt.x), static_cast<int>(w->pressedAt.y), static_cast<int>(x), static_cast<int>(y)))
                {
                    s.m_pressed = false;
                    GdkSurface* surface = gtk_native_get_surface(GTK_NATIVE(w->window));
                    GtkEventController* c = GTK_EVENT_CONTROLLER(controller);
                    if (GDK_IS_TOPLEVEL(surface))
                        gdk_toplevel_begin_move(GDK_TOPLEVEL(surface), gtk_event_controller_get_current_event_device(c), GDK_BUTTON_PRIMARY, x, y,
                                                gtk_event_controller_get_current_event_time(c));
                    return;
                }
                const Hit hover = s.HitAt(static_cast<float>(x), static_cast<float>(y));
                if (hover == s.m_hover)
                    return;
                s.m_hover = hover;
                const bool button = hover.part != Part::None && hover.part != Part::Header && hover.part != Part::Item && hover.part != Part::Label && hover.part != Part::Footer;
                gtk_widget_set_cursor_from_name(w->area, button ? "pointer" : hover.part == Part::Footer ? "grab" : nullptr);
                w->Animate();
            };
            g_signal_connect(motion, "enter", G_CALLBACK(moved), this);
            g_signal_connect(motion, "motion", G_CALLBACK(moved), this);
            g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, Window* w) { w->shelf.PointerLeft(); }), this);
            gtk_widget_add_controller(area, motion);

            GtkGesture* click = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
            g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick*, int presses, double x, double y, Window* w) {
                                 auto& s = w->shelf;
                                 w->pressedAt = D2D1_POINT_2F(static_cast<float>(x), static_cast<float>(y));
                                 s.m_press = s.HitAt(w->pressedAt.x, w->pressedAt.y);
                                 s.m_pressed = true;
                                 if (presses == 2 && s.m_press.part == Part::Item)
                                     s.RunButton(Part::Open, s.m_press.index);
                                 w->Animate();
                             }), this);
            g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick* gesture, int, double x, double y, Window* w) {
                                 auto& s = w->shelf;
                                 if (!std::exchange(s.m_pressed, false))
                                     return;
                                 const Hit hit = s.HitAt(static_cast<float>(x), static_cast<float>(y));
                                 const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
                                 if (hit == s.m_press)
                                     s.Click(hit, state & GDK_CONTROL_MASK, state & GDK_SHIFT_MASK);
                                 w->Animate();
                             }), this);
            g_signal_connect(click, "cancel", G_CALLBACK(+[](GtkGesture*, GdkEventSequence*, Window* w) {
                                 w->shelf.m_pressed = false;   // a drag took it
                                 w->Animate();
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(click));

            GtkGesture* right = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
            g_signal_connect(right, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, Window* w) {
                                 const float px = static_cast<float>(x);
                                 const float py = static_cast<float>(y);
                                 w->ShowMenu(w->shelf.HitAt(px, py), { px, py, px, py });
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(right));

            GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
            g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll* c, double, double dy, Window* w) -> gboolean {
                                 // A wheel's notches are rows; a touchpad gives pixels.
                                 const bool rows = gtk_event_controller_scroll_get_unit(c) == GDK_SCROLL_UNIT_WHEEL;
                                 w->shelf.Scroll(-static_cast<float>(rows ? dy : dy / w->shelf.m_metrics.row));
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(area, scroll);
        }

        void AddDragging()
        {
            // Out: copies and links only, so no target can move the originals away.
            GtkDragSource* out = gtk_drag_source_new();
            gtk_drag_source_set_actions(out, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_LINK));
            g_signal_connect(out, "prepare", G_CALLBACK(+[](GtkDragSource*, double x, double y, Window* w) -> GdkContentProvider* {
                                 w->shelf.m_press = w->shelf.HitAt(static_cast<float>(x), static_cast<float>(y));
                                 const auto files = w->shelf.Dragged();
                                 return files.empty() ? nullptr : FilesToCarry(files);
                             }), this);
            g_signal_connect(out, "drag-begin", G_CALLBACK(+[](GtkDragSource* source, GdkDrag*, Window* w) {
                                 w->draggingOut = true;
                                 w->shelf.m_pressed = false;
                                 const auto files = w->shelf.Dragged();
                                 log::Info(L"carry: dragging {} file(s) out", files.size());
                                 if (GdkPaintable* picture = w->DragPicture(files))
                                 {
                                     gtk_drag_source_set_icon(source, picture, 0, 0);
                                     g_object_unref(picture);
                                 }
                             }), this);
            g_signal_connect(out, "drag-end", G_CALLBACK(+[](GtkDragSource*, GdkDrag*, gboolean, Window* w) {
                                 w->draggingOut = false;
                                 w->shelf.m_hover = {};
                                 w->shelf.CheckFiles();
                                 w->Animate();
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(out));

            GtkDropTarget* in = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
            g_signal_connect(in, "accept", G_CALLBACK(+[](GtkDropTarget*, GdkDrop* drop, Window* w) -> gboolean {
                                 return !w->draggingOut && gdk_content_formats_contain_gtype(gdk_drop_get_formats(drop), GDK_TYPE_FILE_LIST);
                             }), this);
            g_signal_connect(in, "enter", G_CALLBACK(+[](GtkDropTarget*, double, double, Window* w) -> GdkDragAction {
                                 w->shelf.FilesOver(true);
                                 return GDK_ACTION_COPY;
                             }), this);
            g_signal_connect(in, "leave", G_CALLBACK(+[](GtkDropTarget*, Window* w) { w->shelf.FilesOver(false); }), this);
            g_signal_connect(in, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double, double, Window* w) -> gboolean {
                                 const auto files = FilesIn(value);
                                 w->shelf.FilesOver(false);
                                 if (files.empty())
                                 {
                                     w->shelf.ShowNote(L"The dropped file could not be saved");   // one that is in no folder here
                                     return FALSE;
                                 }
                                 w->shelf.Add(files);
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(in));
        }

        // Under the pointer while files are dragged: the first one's picture, and how many there are.
        GdkPaintable* DragPicture(const std::vector<std::wstring>& files)
        {
            const float s = shelf.m_metrics.scale;
            const int w = static_cast<int>(64 * s), h = static_cast<int>(64 * s);
            GtkSnapshot* snapshot = gtk_snapshot_new();
            const graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, static_cast<float>(w), static_cast<float>(h));
            cairo_t* cr = gtk_snapshot_append_cairo(snapshot, &bounds);
            painter.Begin(cr);
            for (const auto* list : { &shelf.m_items, &shelf.m_pinned, &shelf.m_recent })
            {
                const auto it = std::find_if(list->begin(), list->end(), [&](const shelf::Item& i) { return !files.empty() && i.path == files.front(); });
                if (it == list->end())
                    continue;
                if (it->picture)
                {
                    const auto& px = it->picture->Pixels();
                    const float k = std::min(48.f * s / static_cast<float>(px.w), 48.f * s / static_cast<float>(px.h));
                    painter.DrawPicture(*it->picture, { (static_cast<float>(w) - static_cast<float>(px.w) * k) / 2, (static_cast<float>(h) - static_cast<float>(px.h) * k) / 2 },
                                        k, 6.f * s, 0.9f);
                }
                else
                    panel::DrawFileMark(painter, { 12 * s, 8 * s, 52 * s, 56 * s }, shelf.m_palette, false, 0.9f);
                break;
            }
            if (files.size() > 1)
            {
                const Painter::Font font{ .dip = 11.f, .bold = true };
                const auto number = std::to_wstring(files.size());
                const float bw = std::max(20.f * s, painter.TextWidth(number, font) + 10.f * s);
                const D2D1_RECT_F badge{ static_cast<float>(w) - bw, static_cast<float>(h) - 20.f * s, static_cast<float>(w), static_cast<float>(h) };
                painter.FillRounded(badge, 10.f * s, shelf.m_palette.accent, 1.f);
                painter.Text(number, font, badge, shelf.m_palette.textOnAccent);
            }
            cairo_destroy(cr);
            const graphene_size_t size = GRAPHENE_SIZE_INIT(static_cast<float>(w), static_cast<float>(h));
            return gtk_snapshot_free_to_paintable(snapshot, &size);
        }
    };

    Shelf::Shelf(GtkApplication* app, std::wstring storePath, Needs needs)
        : ShelfCore(std::move(storePath), false), m(std::make_unique<Window>(*this, app, std::move(needs)))
    {
        m_worker = std::make_unique<JobQueue>(1);
    }

    Shelf::~Shelf()
    {
        m_worker.reset();   // joins: nothing is posted after this
        m.reset();
    }

    void Shelf::Start(const Appearance& appearance, bool dark)
    {
        m_appearance = appearance;
        m->dark = dark;
        Refresh();
        Restore();
        RequestThumbnails();
    }

    void Shelf::SetAppearance(const Appearance& appearance, bool dark)
    {
        m_appearance = appearance;
        m->dark = dark;
        Refresh();
        Animate();
    }

    void Shelf::Present()
    {
        SwitchOn(true);
    }

    bool Shelf::Ready() const { return true; }
    Painter& Shelf::Paint() { return m->painter; }

    void Shelf::Refresh()
    {
        const auto screen = TallestScreen();
        const float scale = SizeScale(m_appearance.size, 1.f, static_cast<float>(screen.height));   // GTK scales a DIP to the screen's pixels
        if (scale != m_metrics.scale || m_thumbPx == 0)
        {
            m_h = m_h > 0.f ? m_h * scale / m_metrics.scale : 0.f;
            m_metrics = shelf::Metrics(scale);
            m->painter.SetScale(scale);
        }
        m_palette = theme::MakePalette(m_appearance.style, m->dark, accent::Current());
        m_controls = theme::MakeEditorColors(m->dark, accent::Current());
        m_motion = AnimationsOn();
        // The window has room for the longest list: it can't be made larger and stay where it is.
        const float pad = std::round(kPadDip * scale);
        shelf::ListShape longest;
        longest.rows.assign(m_metrics.maxRows, shelf::RowKind::Item);
        longest.footer = true;
        m_work = Box{ 0.f, 0.f, m_metrics.width + 2.f * pad, shelf::PanelHeight(m_metrics, longest) + 2.f * pad };
        m_x = m_y = pad;
        if (m_h <= 0.f)
            m_h = shelf::PanelHeight(m_metrics, Shape(Entries()));
        // Thumbnails for the sharpest screen there is, asked for again only if they would be too small.
        int sharpest = 1;
        GListModel* monitors = gdk_display_get_monitors(gdk_display_get_default());
        for (guint i = 0; i < g_list_model_get_n_items(monitors); ++i)
        {
            auto* monitor = GDK_MONITOR(g_list_model_get_item(monitors, i));
            sharpest = std::max(sharpest, gdk_monitor_get_scale_factor(monitor));
            g_object_unref(monitor);
        }
        const auto px = static_cast<unsigned>(std::ceil(m_metrics.thumb)) * static_cast<unsigned>(sharpest);
        if (px > m_thumbPx)
        {
            m_thumbPx = px;
            for (auto& item : m_items)
                item.requested = false;
            RequestThumbnails();
        }
        if (m->area)
        {
            gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(m->area), static_cast<int>(m_work.right));
            gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(m->area), static_cast<int>(m_work.bottom));
        }
    }

    void Shelf::Appear()
    {
        if (!m->window)
        {
            m->Create();
            Refresh();
        }
        if (!m->check)
            m->check = g_timeout_add(kCheckMs, [](gpointer data) -> gboolean {
                static_cast<Shelf*>(data)->CheckFiles();
                return G_SOURCE_CONTINUE;
            }, this);
        gtk_widget_set_visible(GTK_WIDGET(m->window), TRUE);
        gtk_widget_grab_focus(m->area);
        m->needs.switched();
    }

    void Shelf::Leave()
    {
        m->StopChecking();
        m->CloseMenu();
        m->needs.switched();
    }

    void Shelf::Animate() { m->Animate(); }

    void Shelf::StayOnTop()
    {
        // Open but behind other windows: the desktop brings it forward, if it lets it.
        if (m->window && !gtk_window_is_active(m->window))
            gtk_window_present(m->window);
    }

    void Shelf::Post(std::function<void()> run)
    {
        struct Run
        {
            std::weak_ptr<bool> living;
            std::function<void()> run;
        };
        g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
            auto& r = *static_cast<Run*>(data);
            if (!r.living.expired())
                r.run();
            return G_SOURCE_REMOVE;
        }, new Run{ m_living, std::move(run) }, [](gpointer data) { delete static_cast<Run*>(data); });
    }

    Shelf::FileLook Shelf::LookAt(const std::wstring& path, unsigned px, std::stop_token stop) const
    {
        FileLook look;
        struct stat info{};
        if (stat(Narrow(path).c_str(), &info) != 0)
        {
            look.exists = errno != ENOENT && errno != ENOTDIR;
            return look;
        }
        look.folder = S_ISDIR(info.st_mode);
        look.size = static_cast<unsigned long long>(info.st_size);
        if (S_ISREG(info.st_mode) && !stop.stop_requested())   // never a pipe or a device, whose reading may not end
            look.pixels = platform::Thumbnail(path, px);
        return look;
    }

    bool Shelf::IsGone(const std::wstring& path) const
    {
        struct stat info{};
        return stat(Narrow(path).c_str(), &info) != 0 && (errno == ENOENT || errno == ENOTDIR);
    }

    void Shelf::Open(const std::vector<std::wstring>& files)
    {
        if (const auto target = shelf::ChooseOpen(files); !target.path.empty())
            m->needs.open(target.path);
    }

    void Shelf::ShowInFolder(const std::vector<std::wstring>& files) { m->needs.reveal(files); }

    bool Shelf::ToClipboard(const std::vector<std::wstring>& files)
    {
        GdkContentProvider* provider = FilesToCarry(files);
        g_set_object(&m->copied, provider);
        g_object_unref(provider);
        return gdk_clipboard_set_content(gdk_display_get_clipboard(gdk_display_get_default()), m->copied);
    }

    void Shelf::PictureToClipboard(const std::wstring& file)
    {
        m_worker->Submit([this, file](std::stop_token) {
            std::wstring error;
            auto png = platform::PngOfPicture(file, error);
            if (png.empty())
                log::Info(L"shelf: no picture for the clipboard: {}", error);
            Post([this, file, png = std::move(png)] {
                GdkClipboard* clipboard = gdk_display_get_clipboard(gdk_display_get_default());
                // Only if nothing else was copied meanwhile; then the file goes back on with the picture.
                if (png.empty() || gdk_clipboard_get_content(clipboard) != m->copied)
                    return;
                GBytes* bytes = g_bytes_new(png.data(), png.size());
                GdkContentProvider* both[] = { FilesToCarry({ file }), gdk_content_provider_new_for_bytes("image/png", bytes) };
                g_bytes_unref(bytes);
                GdkContentProvider* provider = gdk_content_provider_new_union(both, std::size(both));   // takes them
                g_set_object(&m->copied, provider);
                g_object_unref(provider);
                log::Info(L"shelf: picture added to the clipboard: {}", gdk_clipboard_set_content(clipboard, m->copied) ? L"yes" : L"no");
            });
        });
    }
}
