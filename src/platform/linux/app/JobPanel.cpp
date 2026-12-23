#include "platform/linux/app/JobPanel.h"
#include "Accent.h"
#include "Log.h"
#include "Palette.h"
#include "PanelModel.h"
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
        // How long the desktop has to give a new window the keyboard before it counts as out of sight.
        constexpr guint kSettleMs = 1000;
        // A window nobody can see gets no frames (covered, another workspace). Its time goes by all the same,
        // in steps of this, or a result would wait there for good.
        constexpr guint kBeatMs = 200;

        // Has screen readers say it, where the keyboard isn't on it too.
        void Announce([[maybe_unused]] GtkWidget* widget, [[maybe_unused]] const std::string& text)
        {
#if GTK_CHECK_VERSION(4, 14, 0)
            // Without an accessibility bus GTK has a stand-in here that can't announce: it would call a null
            // function (seen in 4.22).
            GtkATContext* context = gtk_accessible_get_at_context(GTK_ACCESSIBLE(widget));
            if (context && g_str_equal(G_OBJECT_TYPE_NAME(context), "GtkAtSpiContext"))
                gtk_accessible_announce(GTK_ACCESSIBLE(widget), text.c_str(), GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
            g_clear_object(&context);
#endif
        }
    }

    struct JobPanel::State
    {
        GtkApplication* app;
        std::function<void()> missed;
        CairoPainter painter;
        panel::PanelModel panel;
        GtkWindow* window = nullptr;     // null while closed
        GtkWidget* area = nullptr;
        guint tick = 0;                  // the frame callback
        guint beat = 0;                  // kBeatMs
        guint settle = 0;                // running until kSettleMs after it opened
        gint64 lastMoved = 0;
        std::vector<std::wstring> files;
        D2D1_RECT_F clickable{};
        std::wstring spoken;

        State(GtkApplication* a, std::function<void()> m)
            : app(a), missed(std::move(m)), painter(kDrawnFonts, ThemeIcons(gtk_icon_theme_get_for_display(gdk_display_get_default()))), panel(painter)
        {
        }

        bool InSight() const
        {
            return window && !panel.Hidden() && !panel.Leaving() && (gtk_window_is_active(window) || settle);
        }

        void Destroy()
        {
            if (!window)
                return;
            tick = 0;
            for (guint* timer : { &settle, &beat })
                if (*timer)
                    g_source_remove(std::exchange(*timer, 0));
            area = nullptr;
            gtk_window_destroy(std::exchange(window, nullptr));
        }

        // Only the panel itself takes the mouse: what is under the empty room around it stays in reach.
        void Reach()
        {
            GdkSurface* surface = gtk_native_get_surface(GTK_NATIVE(window));
            if (!surface)
                return;
            const auto r = panel.Pill();
            if (r.left == clickable.left && r.right == clickable.right && r.top == clickable.top && r.bottom == clickable.bottom)
                return;
            clickable = r;
            const cairo_rectangle_int_t box{ static_cast<int>(std::floor(r.left)), static_cast<int>(std::floor(r.top)), static_cast<int>(std::ceil(r.right - r.left)),
                                             static_cast<int>(std::ceil(r.bottom - r.top)) };
            cairo_region_t* region = cairo_region_create_rectangle(&box);
            gdk_surface_set_input_region(surface, region);
            cairo_region_destroy(region);
        }

        void Animate()
        {
            if (!area)
                return;
            if (panel.Hidden())
            {
                Destroy();
                return;
            }
            if (auto words = panel.Spoken(); words != spoken)
            {
                spoken = std::move(words);
                gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(spoken).c_str(), -1);
                Announce(area, Narrow(spoken));
            }
            gtk_widget_queue_draw(area);
            if (tick)
                return;
            lastMoved = g_get_monotonic_time();
            tick = gtk_widget_add_tick_callback(area, [](GtkWidget*, GdkFrameClock*, gpointer data) -> gboolean {
                auto& s = *static_cast<State*>(data);
                if (s.Move())
                    return G_SOURCE_CONTINUE;
                // Once this frame's callbacks are over: the widget is theirs until then.
                s.tick = 0;
                g_idle_add_once([](gpointer d) { static_cast<State*>(d)->Gone(); }, data);
                return G_SOURCE_REMOVE;
            }, this, nullptr);
            if (!beat)
                beat = g_timeout_add(kBeatMs, [](gpointer data) -> gboolean {
                    auto& s = *static_cast<State*>(data);
                    if (g_get_monotonic_time() - s.lastMoved < kBeatMs * 1000 || s.Move())
                        return G_SOURCE_CONTINUE;
                    s.beat = 0;
                    s.Gone();
                    return G_SOURCE_REMOVE;
                }, this);
        }

        // To where it is by now. False: it has gone.
        bool Move()
        {
            const gint64 now = g_get_monotonic_time();
            panel.Tick(static_cast<float>(now - std::exchange(lastMoved, now)) / 1000.f);
            if (panel.Hidden())
                return false;
            Reach();
            gtk_widget_queue_draw(area);
            return true;
        }

        void Gone()
        {
            if (panel.Hidden())   // not opened again meanwhile
                Destroy();
        }

        void Open(const Appearance& appearance, int panelSize, bool dark)
        {
            panel::PanelModel::Look look;
            look.style = appearance.style;
            look.palette = theme::MakePalette(appearance.style, dark, accent::Current());
            const auto screen = TallestScreen();
            const float wheel = SizeScale(appearance.size, 1.f, static_cast<float>(screen.height));   // GTK scales a DIP to the screen's pixels
            look.workWidth = static_cast<float>(screen.width);
            look.scale = panel::FitScale(panel::Scale(wheel, panelSize), panel::Scale(wheel), {}, look.workWidth, static_cast<float>(screen.height));
            look.motion = AnimationsOn();
            painter.SetScale(look.scale);
            panel.SetLook(look);
            if (!window)
                Create();
            gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), static_cast<int>(panel.Width()));
            gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), static_cast<int>(panel.Height()));
        }

        // Once the panel has something to show.
        void Present()
        {
            if (!gtk_widget_get_mapped(GTK_WIDGET(window)))
            {
                gtk_window_present(window);
                gtk_widget_grab_focus(area);
                settle = g_timeout_add_once(kSettleMs, [](gpointer data) {
                    auto& s = *static_cast<State*>(data);
                    s.settle = 0;
                    // The desktop kept it behind: a result nobody saw is said again.
                    if (s.window && s.panel.Shown() == panel::View::Result && !gtk_window_is_active(s.window))
                    {
                        s.Destroy();
                        s.missed();
                    }
                }, this);
            }
            Reach();
            Animate();
        }

        void Create()
        {
            area = gtk_drawing_area_new();
            window = NewDrawnWindow(app, area);
            clickable = {};
            spoken.clear();
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), [](GtkDrawingArea*, cairo_t* cr, int, int, gpointer data) {
                auto& s = *static_cast<State*>(data);
                cairo_push_group(cr);
                s.painter.Begin(cr);
                s.panel.Draw();
                cairo_pop_group_to_source(cr);
                cairo_paint_with_alpha(cr, s.panel.Opacity());
            }, this, nullptr);

            GtkEventController* motion = gtk_event_controller_motion_new();
            const auto moved = +[](GtkEventControllerMotion*, double x, double y, State* s) {
                s->panel.PointerAt(D2D1_POINT_2F{ static_cast<float>(x), static_cast<float>(y) });
                s->Animate();
            };
            g_signal_connect(motion, "enter", G_CALLBACK(moved), this);
            g_signal_connect(motion, "motion", G_CALLBACK(moved), this);
            g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, State* s) {
                                 s->panel.PointerAt(std::nullopt);
                                 s->Animate();
                             }), this);
            gtk_widget_add_controller(area, motion);

            GtkGesture* click = gtk_gesture_click_new();
            g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, State* s) {
                                 s->panel.Click({ static_cast<float>(x), static_cast<float>(y) });
                                 s->Animate();
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(click));

            // The result's files, dragged into another app.
            GtkDragSource* drag = gtk_drag_source_new();
            g_signal_connect(drag, "prepare", G_CALLBACK(+[](GtkDragSource*, double x, double y, State* s) -> GdkContentProvider* {
                                 const bool can = s->panel.CanDragFrom({ static_cast<float>(x), static_cast<float>(y) }) && !s->files.empty();
                                 return can ? FilesToCarry(s->files) : nullptr;
                             }), this);
            g_signal_connect(drag, "drag-begin", G_CALLBACK(+[](GtkDragSource*, GdkDrag*, State* s) { s->panel.Dragging(true); }), this);
            g_signal_connect(drag, "drag-end", G_CALLBACK(+[](GtkDragSource*, GdkDrag*, gboolean, State* s) {
                                 s->panel.Dragging(false);
                                 s->Animate();
                             }), this);
            gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));

            // It can't help having the keyboard, so it gives it back at the first key: what is typed next goes
            // where it was meant to.
            GtkEventController* keys = gtk_event_controller_key_new();
            g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey* controller, guint, guint, GdkModifierType, State* s) -> gboolean {
                                 GdkEvent* event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller));
                                 if (event && gdk_key_event_is_modifier(event))
                                     return FALSE;
                                 s->panel.Retract();
                                 s->Animate();
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(GTK_WIDGET(window), keys);
            g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow*, State* s) -> gboolean {
                                 s->panel.Retract();
                                 s->Animate();
                                 return TRUE;
                             }), this);
        }
    };

    JobPanel::JobPanel(GtkApplication* app, std::function<void()> missed) : m(std::make_unique<State>(app, std::move(missed))) {}

    JobPanel::~JobPanel()
    {
        g_idle_remove_by_data(m.get());
        m->Destroy();
    }

    void JobPanel::ShowProgress(const std::wstring& title, size_t total, std::function<void()> onCancel, const Appearance& appearance, int panelSize, bool dark)
    {
        m->files.clear();
        m->Open(appearance, panelSize, dark);
        m->panel.ShowProgress(title, total, std::move(onCancel));
        m->Present();
    }

    void JobPanel::SetProgress(double done)
    {
        m->panel.SetProgress(done);
        m->Animate();
    }

    void JobPanel::ShowResult(TopPanel::Outcome outcome, const std::wstring& title, const std::wstring& subtitle, TopPanel::ResultActions actions,
                              std::vector<std::wstring> files, const Appearance& appearance, int panelSize, bool dark)
    {
        if (!m->window)
            m->Open(appearance, panelSize, dark);
        m->files = std::move(files);
        m->panel.ShowResult(outcome, title, subtitle, std::move(actions));
        m->Present();
    }

    void JobPanel::Close()
    {
        m->panel.Retract();
        m->Animate();
    }

    bool JobPanel::InSight() const
    {
        return m->InSight();
    }
}
