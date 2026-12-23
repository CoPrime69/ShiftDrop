#include "platform/linux/app/WheelWindow.h"
#include "Accent.h"
#include "Log.h"
#include "Palette.h"
#include "Utf.h"
#include "platform/linux/CairoPainter.h"
#include "platform/linux/app/Carry.h"
#include "platform/linux/app/DrawnWindow.h"
#include "platform/linux/app/WheelIcons.h"

#include <gtk/gtk.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sd::linuxapp
{
    namespace
    {
        // A window nobody can see gets no frames to fade out in (another workspace, a covered window): it
        // goes by itself soon after it should have.
        constexpr guint kCloseAnywayMs = 400;
        // A drag takes the keyboard from the wheel, which then waits this long for the files to come over it,
        // and for them to come back once they have left.
        constexpr guint kComingMs = 3000;
        constexpr guint kBackMs = 900;
        // A drag shorter than this was the hand moving as it let go; a longer one took the files elsewhere.
        constexpr gint64 kTwitchMs = 1200;
        // Letting go gives the wheel the keyboard back first, and only then the files.
        constexpr guint kDropMs = 300;
        // How long a wheel opened for a drag waits to hear what is dragged.
        constexpr guint kTellMs = 1500;
    }

    struct WheelWindow::State
    {
        GtkApplication* app;
        Run run;
        std::function<void(std::vector<std::wstring> files)> open;   // on others, as it is open now
        std::vector<std::wstring> dropped;                             // those
        CairoPainter painter;
        wheel::WheelModel wheel;
        GtkWindow* window = nullptr;     // null while closed
        GtkWidget* area = nullptr;
        guint tick = 0;                  // the frame callback, while something moves
        guint closeAnyway = 0;
        gint64 lastFrame = 0;
        bool wasActive = false;
        bool held = false;               // opened by a held click that hasn't been let go yet
        guint leaving = 0;               // closes it, unless the files come
        gint64 dragged = 0;              // since when they are, in microseconds
        bool over = false;               // and they have been over the wheel
        D2D1_POINT_2F pointer{};         // where they are on it
        bool waiting = false;            // open for a drag, and not told yet what is dragged: nothing is drawn
        wheel::WheelModel::Look look;
        gint64 came = 0;                 // when they first came over the wheel
        double scrolled = 0;

        State(GtkApplication* a, std::vector<WheelRing> rings, wheel::WheelModel::Provider provider, Run r)
            : app(a), run(std::move(r)), painter(kDrawnFonts, ThemeIcons(gtk_icon_theme_get_for_display(gdk_display_get_default()))),
              wheel(painter, std::move(rings), std::move(provider))
        {
        }

        void Destroy()
        {
            if (!window)
                return;
            tick = 0;
            if (closeAnyway)
                g_source_remove(std::exchange(closeAnyway, 0));
            Stay();
            area = nullptr;
            gtk_window_destroy(std::exchange(window, nullptr));
        }

        void Stay()
        {
            if (leaving)
                g_source_remove(std::exchange(leaving, 0));
        }
        void LeaveIn(guint ms)
        {
            Stay();
            leaving = g_timeout_add_once(ms, [](gpointer data) {
                auto& s = *static_cast<State*>(data);
                s.leaving = 0;
                s.wheel.Cancel();
                s.Animate();
            }, this);
        }

        // The drag's files are known: the wheel springs open on them, under the mouse.
        void Tell(std::vector<std::wstring> files, D2D1_POINT_2F at)
        {
            waiting = false;
            log::Info(L"wheel: {} file(s) dragged over it", files.size());
            wheel.Open(look, std::move(files), 0);
            wheel.PointerAt(at);
            Animate();
        }

        // Something changed: draw it, and keep drawing while it moves.
        void Animate()
        {
            if (!area)
                return;
            gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(wheel.Title()).c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                           Narrow(wheel.Spoken()).c_str(), -1);
            gtk_widget_queue_draw(area);
            if (wheel.Closed())
            {
                Destroy();
                return;
            }
            if (wheel.Closing() && !closeAnyway)
                closeAnyway = g_timeout_add_once(kCloseAnywayMs, [](gpointer data) {
                    auto& s = *static_cast<State*>(data);
                    s.closeAnyway = 0;
                    s.Destroy();
                }, this);
            if (tick)
                return;
            lastFrame = 0;
            tick = gtk_widget_add_tick_callback(area, [](GtkWidget* widget, GdkFrameClock* clock, gpointer data) -> gboolean {
                auto& s = *static_cast<State*>(data);
                const gint64 now = gdk_frame_clock_get_frame_time(clock);
                // At most 50 ms, so a stall does not jump.
                const float ms = s.lastFrame ? std::min(50.f, static_cast<float>(now - s.lastFrame) / 1000.f) : 0.f;
                s.lastFrame = now;
                const bool moving = s.wheel.Tick(ms) || ms == 0.f;
                if (s.wheel.Closed())
                {
                    // Once this frame's callbacks are over: the widget is theirs until then.
                    s.tick = 0;
                    g_idle_add_once([](gpointer d) { static_cast<State*>(d)->Finish(); }, data);
                    return G_SOURCE_REMOVE;
                }
                gtk_widget_queue_draw(widget);
                if (moving)
                    return G_SOURCE_CONTINUE;
                s.tick = 0;
                return G_SOURCE_REMOVE;
            }, this, nullptr);
        }

        void Finish()
        {
            if (wheel.Closed())   // not opened on other files meanwhile
                Destroy();
        }

        void Did(wheel::WheelModel::Outcome outcome)
        {
            if (outcome == wheel::WheelModel::Outcome::Runs)
            {
                log::Info(L"wheel: '{}' on {} file(s)", wheel.Chosen(), wheel.Files().size());
                // Handed over before the window goes, so the app already knows something runs.
                run(wheel.Files(), wheel.Chosen());
            }
            Animate();
        }

        bool Key(guint key)
        {
            switch (key)
            {
            case GDK_KEY_Escape: wheel.Cancel(); break;
            case GDK_KEY_Left: case GDK_KEY_KP_Left: wheel.Press(keynav::Key::Left); break;
            case GDK_KEY_Right: case GDK_KEY_KP_Right: wheel.Press(keynav::Key::Right); break;
            case GDK_KEY_Up: case GDK_KEY_KP_Up: wheel.Press(keynav::Key::Up); break;
            case GDK_KEY_Down: case GDK_KEY_KP_Down: wheel.Press(keynav::Key::Down); break;
            case GDK_KEY_Page_Up: wheel.Scroll(-1); break;
            case GDK_KEY_Page_Down: case GDK_KEY_Tab: wheel.Scroll(1); break;
            case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_space: Did(wheel.Enter()); return true;
            default: return false;
            }
            Animate();
            return true;
        }

        void Create()
        {
            area = gtk_drawing_area_new();
            window = NewDrawnWindow(app, area);
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), [](GtkDrawingArea*, cairo_t* cr, int, int, gpointer data) {
                auto& s = *static_cast<State*>(data);
                if (s.waiting)
                    return;
                cairo_push_group(cr);
                s.painter.Begin(cr);
                s.wheel.Draw();
                cairo_pop_group_to_source(cr);
                cairo_paint_with_alpha(cr, s.wheel.Opacity());
            }, this, nullptr);

            GtkEventController* motion = gtk_event_controller_motion_new();
            const auto moved = +[](GtkEventControllerMotion*, double x, double y, State* s) {
                s->held = false;   // the mouse is the wheel's own only once the button is up
                s->wheel.PointerAt({ static_cast<float>(x), static_cast<float>(y) });
                s->Animate();
            };
            g_signal_connect(motion, "enter", G_CALLBACK(moved), this);
            g_signal_connect(motion, "motion", G_CALLBACK(moved), this);
            gtk_widget_add_controller(area, motion);

            GtkGesture* click = gtk_gesture_click_new();
            g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, State* s) {
                                 s->Did(s->wheel.Click({ static_cast<float>(x), static_cast<float>(y) }));
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(click));

            // Files dragged onto a slice, as on Windows: the held click in Files opens the wheel with them still
            // under the mouse (files/HoldToOpen.cpp). Copies only, so nothing takes the originals away.
            GtkDropTarget* drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
            const auto over = +[](GtkDropTarget*, double x, double y, State* s) -> GdkDragAction {
                s->Stay();
                if (!s->came)
                    s->came = g_get_monotonic_time();
                s->over = true;
                s->pointer = { static_cast<float>(x), static_cast<float>(y) };
                if (s->waiting)
                    return GDK_ACTION_COPY;
                s->wheel.PointerAt(s->pointer);
                s->Animate();
                return GDK_ACTION_COPY;
            };
            gtk_drop_target_set_preload(drop, TRUE);   // what is dragged is known before it is dropped
            g_signal_connect(drop, "notify::value", G_CALLBACK(+[](GtkDropTarget* target, GParamSpec*, State* s) {
                                 const GValue* value = gtk_drop_target_get_value(target);
                                 if (!value || !s->waiting)
                                     return;
                                 if (auto files = FilesIn(value); !files.empty())
                                     s->Tell(std::move(files), s->pointer);
                             }), this);
            g_signal_connect(drop, "enter", G_CALLBACK(over), this);
            g_signal_connect(drop, "motion", G_CALLBACK(over), this);
            g_signal_connect(drop, "leave", G_CALLBACK(+[](GtkDropTarget*, State* s) {
                                 if (s->held)
                                     s->LeaveIn(kBackMs);
                             }), this);
            g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double x, double y, State* s) -> gboolean {
                                 s->Stay();
                                 auto files = FilesIn(value);
                                 if (files.empty())
                                     return FALSE;
                                 if (s->waiting)
                                 {
                                     // Let go before it could show anything: it opens on them, to be clicked.
                                     s->held = false;
                                     s->Tell(std::move(files), { static_cast<float>(x), static_cast<float>(y) });
                                     return TRUE;
                                 }
                                 // Let go beside the slices, which are still to be picked from.
                                 s->wheel.PointerAt({ static_cast<float>(x), static_cast<float>(y) });
                                 if (s->wheel.Hot() < 0 && g_get_monotonic_time() - s->came <= kTwitchMs * 1000)
                                 {
                                     s->held = s->over = false;   // the drag is over; the focus may only come back now
                                     s->dragged = s->came = 0;
                                     return TRUE;
                                 }
                                 // Others than it is open on: what it offers was for those, so it opens on these first.
                                 auto has = s->wheel.Files();
                                 std::sort(files.begin(), files.end());
                                 std::sort(has.begin(), has.end());
                                 if (files != has)
                                 {
                                     s->dropped = std::move(files);
                                     // After the drop, whose widget goes with the window that is replaced.
                                     g_idle_add_once([](gpointer data) {
                                         auto& state = *static_cast<State*>(data);
                                         const auto again = state.open;   // Open() sets it anew
                                         again(std::move(state.dropped));
                                     }, s);
                                 }
                                 else
                                     s->Did(s->wheel.Click({ static_cast<float>(x), static_cast<float>(y) }));
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drop));

            // A notch of a mouse wheel is 1; a touchpad sends fractions that add up to one.
            GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
            g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll* controller, double, double dy, State* s) -> gboolean {
                                 const bool surface = gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_SURFACE;
                                 s->scrolled += surface ? dy / 60 : dy;
                                 for (; s->scrolled >= 1; s->scrolled -= 1)
                                     s->wheel.Scroll(1);
                                 for (; s->scrolled <= -1; s->scrolled += 1)
                                     s->wheel.Scroll(-1);
                                 s->Animate();
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(area, scroll);

            GtkEventController* keys = gtk_event_controller_key_new();
            g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType, State* s) -> gboolean {
                                 return s->Key(key);
                             }), this);
            gtk_widget_add_controller(GTK_WIDGET(window), keys);

            // Another window was picked: as a click outside the wheel does on Windows.
            g_signal_connect(window, "notify::is-active", G_CALLBACK(+[](GtkWindow* w, GParamSpec*, State* s) {
                                 const bool active = gtk_window_is_active(w);
                                 if (active)
                                     s->Stay();
                                 if (const gint64 since = active ? std::exchange(s->dragged, 0) : 0)
                                 {
                                     // The drag is over: here, if a drop follows, or else somewhere else.
                                     const gint64 now = g_get_monotonic_time();
                                     if (now - since > kTwitchMs * 1000 || s->over)
                                         s->LeaveIn(kDropMs);
                                 }
                                 if (s->wasActive && !active && s->window && s->held)
                                 {
                                     s->dragged = g_get_monotonic_time();
                                     s->over = false;
                                     s->LeaveIn(kComingMs);
                                 }
                                 else if (s->wasActive && !active && s->window)
                                 {
                                     s->wheel.Cancel();
                                     s->Animate();
                                 }
                                 s->wasActive = s->wasActive || active;
                             }), this);
            g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow*, State* s) -> gboolean {
                                 s->wheel.Cancel();
                                 s->Animate();
                                 return TRUE;
                             }), this);
        }
    };

    WheelWindow::WheelWindow(GtkApplication* app, std::vector<WheelRing> rings, wheel::WheelModel::Provider provider, Run run)
        : m(std::make_unique<State>(app, std::move(rings), std::move(provider), std::move(run)))
    {
    }

    WheelWindow::~WheelWindow()
    {
        g_idle_remove_by_data(m.get());
        m->Destroy();
    }

    bool WheelWindow::IsOpen() const
    {
        return m->window != nullptr;
    }

    void WheelWindow::Open(std::vector<std::wstring> files, const Appearance& appearance, bool dark, bool held)
    {
        auto& s = *m;
        const size_t count = files.size();
        Show(appearance, dark);
        s.waiting = false;
        s.held = held;
        s.wheel.Open(s.look, std::move(files), 0);
        s.Animate();
        log::Info(L"wheel: open on {} file(s), {}, scale {:.2f}", count, s.wheel.Title(), s.look.scale);
    }

    void WheelWindow::OpenForDrag(const Appearance& appearance, bool dark)
    {
        auto& s = *m;
        Show(appearance, dark);
        s.waiting = s.held = true;
        s.dragged = g_get_monotonic_time();
        s.LeaveIn(kTellMs);
        log::Info(L"wheel: open for a drag");
    }

    void WheelWindow::NextSection()
    {
        if (!m->window || m->waiting)
            return;
        m->wheel.Scroll(1);
        m->Animate();
    }

    void WheelWindow::Show(const Appearance& appearance, bool dark)
    {
        auto& s = *m;
        s.look.style = appearance.style;
        s.look.palette = theme::MakePalette(appearance.style, dark, accent::Current());
        s.look.scale = SizeScale(appearance.size, 1.f, static_cast<float>(TallestScreen().height));   // GTK scales a DIP to the screen's pixels
        s.look.motion = AnimationsOn();
        s.open = [this, appearance, dark](std::vector<std::wstring> others) { Open(std::move(others), appearance, dark); };
        s.painter.SetScale(s.look.scale);
        s.Destroy();
        s.wasActive = false;
        s.over = false;
        s.dragged = s.came = 0;
        s.scrolled = 0;
        s.waiting = true;   // until there is something to draw
        s.Create();
        gtk_window_set_title(s.window, kWheelTitle);
        const int side = static_cast<int>(std::ceil(wheel::WheelModel::SideAt(s.look.scale)));
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(s.area), side);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(s.area), side);
        gtk_window_present(s.window);
        gtk_widget_grab_focus(s.area);
    }
}
