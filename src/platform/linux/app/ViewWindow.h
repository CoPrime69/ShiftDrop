#pragma once
#include "Accent.h"
#include "Utf.h"
#include "canvas/EditorView.h"
#include "platform/WinTypes.h"
#include "platform/linux/CairoPainter.h"
#include "platform/linux/app/DrawnWindow.h"
#include "platform/linux/app/Keys.h"
#include "platform/linux/app/WheelIcons.h"

#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace sd::linuxapp
{
    // What the app does to every open one.
    struct OpenWindow
    {
        virtual void LoadColours() = 0;   // the accent, or light or dark, changed
        virtual void Close() = 0;         // a menu or a dialog of its own goes with it

    protected:
        ~OpenWindow() = default;
    };

    // What every window with a view in it shares. Set when the app starts.
    struct ViewWindows
    {
        GtkApplication* app = nullptr;
        std::function<bool()> dark;   // do windows look dark now?
        std::vector<OpenWindow*> open;
    };
    inline ViewWindows& Windows()
    {
        static ViewWindows windows;
        return windows;
    }

    inline const char* CursorName(canvas::CursorShape shape)
    {
        switch (shape)
        {
        case canvas::CursorShape::Move: return "move";
        case canvas::CursorShape::SizeNS: return "ns-resize";
        case canvas::CursorShape::SizeWE: return "ew-resize";
        case canvas::CursorShape::SizeNWSE: return "nwse-resize";
        case canvas::CursorShape::SizeNESW: return "nesw-resize";
        case canvas::CursorShape::Cross: return "crosshair";
        case canvas::CursorShape::Hand: return "pointer";
        case canvas::CursorShape::Busy: return "progress";
        case canvas::CursorShape::Text: return "text";
        case canvas::CursorShape::Arrow: break;
        }
        return "default";
    }

    inline canvas::Modifiers ModifiersOf(GdkModifierType state)
    {
        return { (state & GDK_SHIFT_MASK) != 0, (state & GDK_CONTROL_MASK) != 0, (state & GDK_ALT_MASK) != 0 };
    }

    // A window with a shared view in it, the picture editor's, the signature pad's or a PDF editor's: it gives the view the
    // mouse and the keys, and does what every view asks of its window. `Host` is what the view in it takes
    // one for. Deletes itself some time after it closes.
    template <class Host>
    class ViewWindow : public Host, public OpenWindow
    {
    public:
        // Over `parent`, which waits until it has closed, or on its own; `shown`: not one that stays hidden at first.
        void Open(GtkWindow* parent, bool shown = true)
        {
            gtk_window_set_application(m_window, Windows().app);
            gtk_window_set_title(m_window, Narrow(m_view->Title()).c_str());
            if (parent)
            {
                gtk_window_set_transient_for(m_window, parent);
                gtk_window_set_modal(m_window, TRUE);
            }
            if (shown)
                gtk_window_present(m_window);
            gtk_widget_grab_focus(m_area);
            m_view->Start();
        }
        std::shared_ptr<std::atomic<bool>> IsOpen() const { return m_open; }

        void LoadColours() override
        {
            m_colours = theme::MakeEditorColors(Windows().dark && Windows().dark(), accent::Current());
            gtk_widget_queue_draw(m_area);
        }

        void Close() override
        {
            if (m_closed)
                return;
            m_closed = true;
            *m_open = false;
            m_view->Closing();
            Gone();
            if (m_asking)
                g_cancellable_cancel(m_asking);
            gtk_widget_set_visible(GTK_WIDGET(m_window), FALSE);
            // Once what is being handled now is over, a dialog of its own included.
            g_idle_add([](gpointer data) -> gboolean {
                auto* self = static_cast<ViewWindow*>(data);
                if (self->m_asking)
                    return G_SOURCE_CONTINUE;
                gtk_window_destroy(self->m_window);
                delete self;
                return G_SOURCE_REMOVE;
            }, this);
        }

    protected:
        ViewWindow() : m_painter(kDrawnFonts, ThemeIcons(gtk_icon_theme_get_for_display(gdk_display_get_default())))
        {
            Windows().open.push_back(this);
            m_area = gtk_drawing_area_new();
            m_window = GTK_WINDOW(gtk_window_new());
            // A menu over the drawing is a child of this: it gives one room again when it grows, which a drawing
            // area doesn't.
            m_over = gtk_overlay_new();
            gtk_overlay_set_child(GTK_OVERLAY(m_over), m_area);
            gtk_window_set_child(m_window, m_over);
            gtk_widget_set_focusable(m_area, TRUE);
            LoadColours();
            Connect();
        }
        ~ViewWindow() override { std::erase(Windows().open, this); }
        virtual void Gone() {}   // it closes: what else is going on stops

        // ---- ViewHost ---------------------------------------------------------------------------
        Painter& ViewPainter() override { return m_painter; }
        const theme::EditorPalette& Colours() const override { return m_colours; }
        float Pixels() const
        {
            GdkSurface* surface = gtk_native_get_surface(GTK_NATIVE(m_window));
            return surface ? static_cast<float>(gdk_surface_get_scale(surface)) : 1.f;
        }
        float Scale() const override { return Pixels(); }
        void SetTitle(const std::wstring& title) override
        {
            gtk_window_set_title(m_window, Narrow(title).c_str());
            gtk_accessible_update_property(GTK_ACCESSIBLE(m_area), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(title).c_str(), -1);
        }
        void Redraw() override
        {
            if (m_area && !m_closed)
                gtk_widget_queue_draw(m_area);
        }
        canvas::ViewHost::Poster Post() override
        {
            return [open = m_open](std::function<void()> run) {
                struct Posted
                {
                    std::shared_ptr<std::atomic<bool>> open;
                    std::function<void()> run;
                };
                g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
                    auto& p = *static_cast<Posted*>(data);
                    if (*p.open)
                        p.run();
                    return G_SOURCE_REMOVE;
                }, new Posted{ open, std::move(run) }, [](gpointer data) { delete static_cast<Posted*>(data); });
            };
        }
        void Capture(bool) override {}   // GTK gives a widget the mouse while a button is down on it
        bool PickImage(std::wstring& path) override
        {
            GtkFileDialog* dialog = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dialog, "Choose a picture");
            GtkFileFilter* pictures = gtk_file_filter_new();
            gtk_file_filter_set_name(pictures, "Pictures");
            gtk_file_filter_add_mime_type(pictures, "image/*");
            gtk_file_dialog_set_default_filter(dialog, pictures);
            g_object_unref(pictures);
            GFile* picked = nullptr;
            Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gtk_file_dialog_open(dialog, m_window, stop, done, data); },
                [&](GAsyncResult* result) { picked = gtk_file_dialog_open_finish(dialog, result, nullptr); });
            g_object_unref(dialog);
            if (!picked)
                return false;
            gchar* name = g_file_get_path(picked);
            path = name ? Widen(name) : std::wstring();
            g_free(name);
            g_object_unref(picked);
            return !path.empty();
        }

        // Waits for something GTK answers later, as Windows' dialogs are waited for, with the app's
        // loop running. One at a time; closing the window gives it up.
        void Ask(const std::function<void(GCancellable*, GAsyncReadyCallback, gpointer)>& start, const std::function<void(GAsyncResult*)>& finish)
        {
            if (m_asking || m_closed)
                return;
            struct Waiting
            {
                GMainLoop* loop;
                const std::function<void(GAsyncResult*)>& finish;
            } waiting{ g_main_loop_new(nullptr, FALSE), finish };
            m_asking = g_cancellable_new();
            start(m_asking, [](GObject*, GAsyncResult* result, gpointer data) {
                auto& w = *static_cast<Waiting*>(data);
                w.finish(result);
                g_main_loop_quit(w.loop);
            }, &waiting);
            g_main_loop_run(waiting.loop);
            g_main_loop_unref(waiting.loop);
            g_clear_object(&m_asking);
        }

        // ---- What several views ask for (EditorHost, PageHost, MediaHost) ----------------------------
        bool PasteText(std::wstring& text)
        {
            GdkClipboard* clipboard = gtk_widget_get_clipboard(m_area);
            char* read = nullptr;
            Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gdk_clipboard_read_text_async(clipboard, stop, done, data); },
                [&](GAsyncResult* result) { read = gdk_clipboard_read_text_finish(clipboard, result, nullptr); });
            if (!read)
                return false;
            text = Widen(read);
            g_free(read);
            return !m_closed;
        }
        // `patterns`: "*.png;*.jpg"
        bool PickFiles(const std::wstring& title, const std::wstring& kind, const std::wstring& patterns, std::vector<std::wstring>& files)
        {
            GtkFileDialog* dialog = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dialog, Narrow(title).c_str());
            GtkFileFilter* filter = gtk_file_filter_new();
            gtk_file_filter_set_name(filter, Narrow(kind).c_str());
            for (const auto& part : std::views::split(std::wstring_view(patterns), L';'))
                if (const std::wstring_view pattern(part.begin(), part.end()); pattern.starts_with(L"*."))
                    gtk_file_filter_add_suffix(filter, Narrow(pattern.substr(2)).c_str());
            gtk_file_dialog_set_default_filter(dialog, filter);
            g_object_unref(filter);
            GListModel* picked = nullptr;
            Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gtk_file_dialog_open_multiple(dialog, m_window, stop, done, data); },
                [&](GAsyncResult* result) { picked = gtk_file_dialog_open_multiple_finish(dialog, result, nullptr); });
            g_object_unref(dialog);
            if (!picked)
                return false;
            for (guint i = 0; i < g_list_model_get_n_items(picked); ++i)
            {
                auto* file = static_cast<GFile*>(g_list_model_get_item(picked, i));
                if (gchar* name = g_file_get_path(file))
                {
                    files.push_back(Widen(name));
                    g_free(name);
                }
                g_object_unref(file);
            }
            g_object_unref(picked);
            return !files.empty() && !m_closed;
        }
        void Beep() { gtk_widget_error_bell(m_area); }
        void Hide() { gtk_widget_set_visible(GTK_WIDGET(m_window), FALSE); }

        // ---- The window ---------------------------------------------------------------------------
        void SizeTo(int width, int height, int least, int leastHeight)
        {
            const GdkRectangle screen = TallestScreen();
            gtk_widget_set_size_request(m_area, std::min(least, screen.width), std::min(leastHeight, screen.height));
            gtk_window_set_default_size(m_window, std::min(width, screen.width), std::min(height, screen.height));
        }

        // Where an event is on the drawing.
        std::optional<D2D1_POINT_2F> PointOf(GdkEvent* event) const
        {
            double x = 0, y = 0, dx = 0, dy = 0;
            if (!gdk_event_get_position(event, &x, &y))
                return std::nullopt;
            gtk_native_get_surface_transform(GTK_NATIVE(m_window), &dx, &dy);
            const graphene_point_t in = GRAPHENE_POINT_INIT(static_cast<float>(x - dx), static_cast<float>(y - dy));
            graphene_point_t out;
            if (!gtk_widget_compute_point(GTK_WIDGET(m_window), m_area, &in, &out))
                return std::nullopt;
            return D2D1_POINT_2F{ out.x, out.y };
        }

        // The first click, the second and the third on the same spot, then the first again.
        int Clicks(D2D1_POINT_2F p, guint32 time)
        {
            int within = 400, apart = 5;
            g_object_get(gtk_settings_get_default(), "gtk-double-click-time", &within, "gtk-double-click-distance", &apart, nullptr);
            const bool again = m_clicks > 0 && time - m_clicked <= static_cast<guint32>(within) && std::abs(p.x - m_clickedAt.x) <= static_cast<float>(apart) &&
                               std::abs(p.y - m_clickedAt.y) <= static_cast<float>(apart);
            m_clicks = again ? m_clicks % 3 + 1 : 1;
            m_clicked = time;
            m_clickedAt = p;
            return m_clicks;
        }

        // All of a press, its drag (outside the window too) and its end.
        bool Mouse(GdkEvent* event)
        {
            const auto type = gdk_event_get_event_type(event);
            if (type != GDK_BUTTON_PRESS && type != GDK_BUTTON_RELEASE && type != GDK_MOTION_NOTIFY)
                return false;
            const auto p = PointOf(event);
            if (!p)
                return false;
            const auto held = ModifiersOf(gdk_event_get_modifier_state(event));
            if (type == GDK_MOTION_NOTIFY)
            {
                m_view->Move(*p, held);
                Point(*p, held);
                return false;
            }
            const guint button = gdk_button_event_get_button(event);
            if (button == GDK_BUTTON_SECONDARY)
            {
                gtk_widget_grab_focus(m_area);
                if (type == GDK_BUTTON_PRESS)
                    m_view->RightDown(*p, held);
                else
                    m_view->ContextMenu(*p);
                return true;
            }
            if (button != GDK_BUTTON_PRIMARY && button != GDK_BUTTON_MIDDLE)
                return false;
            if (type == GDK_BUTTON_RELEASE)
                m_view->Up(*p, button == GDK_BUTTON_MIDDLE ? canvas::HostedView::Press::Middle : canvas::HostedView::Press::Main, held);
            else
            {
                gtk_widget_grab_focus(m_area);
                m_view->Down(*p, button == GDK_BUTTON_MIDDLE ? canvas::HostedView::Press::Middle : canvas::HostedView::Press::Main,
                             button == GDK_BUTTON_MIDDLE ? 1 : Clicks(*p, gdk_event_get_time(event)), held);
            }
            Point(*p, held);
            return true;
        }

        void Point(D2D1_POINT_2F p, canvas::Modifiers held)
        {
            m_at = p;
            if (!m_closed)
                gtk_widget_set_cursor_from_name(m_area, CursorName(m_view->CursorAt(p, held)));
        }

        bool Key(guint keyval, GdkModifierType state)
        {
            const auto held = ModifiersOf(state);
            const UINT vk = WindowsKey(keyval);
            if (held.alt || vk == VK_F10)
                return vk && m_view->SysKey(vk, held);   // else the window's own
            if (vk)
                m_view->Key(vk, held);
            // What it types, after the key itself, as Windows sends them.
            const guint32 typed = gdk_keyval_to_unicode(keyval);
            const bool types = typed >= 0x20 && typed != 0x7F && !held.ctrl;
            if (types && !m_closed)
                m_view->Char(static_cast<wchar_t>(typed), held);   // the pointer changes when the mouse next moves, as on Windows
            return vk || types;
        }

        void Connect()
        {
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(m_area), [](GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer data) {
                auto& self = *static_cast<ViewWindow*>(data);
                if (self.m_closed)
                    return;
                self.m_painter.SetPixels(self.Pixels());
                self.m_painter.Begin(cr);
                const D2D1_SIZE_F size{ static_cast<float>(width), static_cast<float>(height) };
                self.m_painter.FillBox({ 0.f, 0.f, size.width, size.height }, self.m_colours.window);
                self.m_view->Paint(size);
            }, this, nullptr);
            g_signal_connect(m_area, "resize", G_CALLBACK(+[](GtkDrawingArea*, int width, int height, ViewWindow* self) {
                                 if (!self->m_closed)
                                     self->m_view->Layout({ static_cast<float>(width), static_cast<float>(height) });
                             }), this);

            GtkEventController* mouse = gtk_event_controller_legacy_new();
            g_signal_connect(mouse, "event", G_CALLBACK(+[](GtkEventControllerLegacy*, GdkEvent* event, ViewWindow* self) -> gboolean {
                                 return !self->m_closed && self->Mouse(event);
                             }), this);
            gtk_widget_add_controller(m_area, mouse);

            GtkEventController* crossing = gtk_event_controller_motion_new();
            g_signal_connect(crossing, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, ViewWindow* self) {
                                 if (!self->m_closed)
                                     self->m_view->Leave();
                             }), this);
            gtk_widget_add_controller(m_area, crossing);

            GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
            g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll* controller, double dx, double dy, ViewWindow* self) -> gboolean {
                                 if (self->m_closed)
                                     return FALSE;
                                 // A notch of a wheel is 1; a touchpad counts in pixels.
                                 const bool pixels = gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_SURFACE;
                                 const auto held = ModifiersOf(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(controller)));
                                 const auto turned = [&](double& so, double by) {
                                     so += (pixels ? by / 60 : by) * canvas::HostedView::kNotch;
                                     const int whole = static_cast<int>(so);
                                     so -= whole;
                                     return whole;
                                 };
                                 if (const int down = turned(self->m_scrolled, dy))
                                     self->m_view->Wheel(self->m_at, -down, held);
                                 if (const int right = turned(self->m_scrolledAcross, dx); right && !self->m_closed)
                                     self->m_view->WheelAcross(self->m_at, right, held);
                                 return TRUE;
                             }), this);
            gtk_widget_add_controller(m_area, scroll);

            GtkEventController* keys = gtk_event_controller_key_new();
            g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state, ViewWindow* self) -> gboolean {
                                 return !self->m_closed && self->Key(key, state);
                             }), this);
            g_signal_connect(keys, "key-released", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType, ViewWindow* self) {
                                 if (!self->m_closed)
                                     self->m_view->KeyUp(WindowsKey(key));
                             }), this);
            gtk_widget_add_controller(m_area, keys);

            g_signal_connect(m_window, "notify::is-active", G_CALLBACK(+[](GtkWindow* window, GParamSpec*, ViewWindow* self) {
                                 if (!self->m_closed && !gtk_window_is_active(window))
                                     self->m_view->Deactivated();
                             }), this);
            // The screen it is on can have another scale than the one before.
            g_signal_connect(m_window, "realize", G_CALLBACK(+[](GtkWidget* window, ViewWindow* self) {
                                 g_signal_connect(gtk_native_get_surface(GTK_NATIVE(window)), "notify::scale", G_CALLBACK(+[](GdkSurface*, GParamSpec*, ViewWindow* to) {
                                                      if (!to->m_closed)
                                                          to->m_view->ScaleChanged();
                                                  }), self);
                             }), this);
            g_signal_connect(m_window, "close-request", G_CALLBACK(+[](GtkWindow*, ViewWindow* self) -> gboolean {
                                 self->Close();
                                 return TRUE;
                             }), this);
        }

        GtkWindow* m_window = nullptr;
        GtkWidget* m_over = nullptr;
        GtkWidget* m_area = nullptr;
        CairoPainter m_painter;
        theme::EditorPalette m_colours{};
        std::unique_ptr<canvas::HostedView> m_view;   // the window's own constructor makes it
        std::shared_ptr<std::atomic<bool>> m_open = std::make_shared<std::atomic<bool>>(true);
        bool m_closed = false;
        GCancellable* m_asking = nullptr;   // a dialog is open
        D2D1_POINT_2F m_at{};               // where the mouse is
        double m_scrolled = 0, m_scrolledAcross = 0;
        int m_clicks = 0;
        guint32 m_clicked = 0;
        D2D1_POINT_2F m_clickedAt{};
    };
}
