// The question window in GTK (QuestionWindow.h), as AskWindow.cpp is on Windows.
#include "platform/linux/app/QuestionWindow.h"
#include "Brand.h"
#include "Log.h"
#include "Utf.h"

#include <string>
#include <vector>

namespace sd::linuxapp
{
    namespace
    {
        constexpr int kWidth = 440, kPad = 24;

        // One question on screen: its window, its nested loop, and the answer.
        struct Asking
        {
            const ask::Question* question = nullptr;
            const ask::PasswordRequest* password = nullptr;
            Secret* secret = nullptr;
            GtkWindow* window = nullptr;
            GMainLoop* loop = nullptr;
            GtkWidget* field = nullptr;            // the password
            GtkWidget* primary = nullptr;          // the button Enter presses
            GtkWidget* buttonNote = nullptr;       // what the focused button does
            std::vector<GtkWidget*> options;       // pickOne's radio buttons
            int answer = ask::kCancel;
            bool done = false;

            void Answer(int id)
            {
                if (done)
                    return;
                done = true;
                answer = id;
                g_main_loop_quit(loop);
            }
        };

        // The window's Asking, for Presenter::close (which gets the window back as an HWND).
        constexpr const char* kAskingKey = "sd-asking";

        GtkWidget* Label(const std::wstring& text, const char* cssClass)
        {
            GtkWidget* l = gtk_label_new(Narrow(text).c_str());
            gtk_label_set_wrap(GTK_LABEL(l), TRUE);
            gtk_label_set_xalign(GTK_LABEL(l), 0.f);
            gtk_label_set_max_width_chars(GTK_LABEL(l), 1);   // wrap to the window's width, not the text's
            gtk_widget_set_hexpand(l, TRUE);
            if (cssClass)
                gtk_widget_add_css_class(l, cssClass);
            return l;
        }

        // What was typed, straight into the secret: decoded character by character, with no other
        // copy of the text in between. False when it doesn't fit.
        bool TakePassword(GtkWidget* field, Secret& secret)
        {
            const char* text = gtk_editable_get_text(GTK_EDITABLE(field));
            size_t n = 0;
            for (const char* p = text; p && *p; p = g_utf8_next_char(p))
            {
                if (n == Secret::kCapacity)
                {
                    secret.Clear();
                    return false;
                }
                secret.Buffer()[n++] = static_cast<wchar_t>(g_utf8_get_char(p));
            }
            secret.SetSize(n);
            return true;
        }

        int Run(GtkApplication* app, HWND owner, const ask::Question* question, const ask::PasswordRequest* password, Secret* secret,
                const std::function<void(HWND)>& shown)
        {
            Asking a;
            a.question = question;
            a.password = password;
            a.secret = secret;
            a.loop = g_main_loop_new(nullptr, FALSE);

            // The password box asks as a question with one confirm button, as on Windows.
            ask::Question passwordQuestion;
            passwordQuestion.pickOne = true;
            passwordQuestion.confirm = ask::kPasswordOpen;
            const ask::Question& q = password ? passwordQuestion : *question;

            const std::wstring title = password ? password->title : question->title;
            a.window = GTK_WINDOW(gtk_window_new());
            g_object_ref_sink(a.window);
            if (app)
                gtk_window_set_application(a.window, app);
            gtk_window_set_title(a.window, Narrow(title.empty() ? std::wstring(SD_NAME) : title).c_str());
            gtk_window_set_default_size(a.window, kWidth, -1);
            gtk_window_set_resizable(a.window, FALSE);
            gtk_widget_add_css_class(GTK_WIDGET(a.window), "sd-question");
            if (owner)
            {
                // Over the window that asks, like a dialog of its own.
                gtk_window_set_transient_for(a.window, GTK_WINDOW(reinterpret_cast<GtkWidget*>(owner)));
                gtk_window_set_modal(a.window, TRUE);
            }
            g_object_set_data(G_OBJECT(a.window), kAskingKey, &a);

            GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
            gtk_widget_set_margin_start(page, kPad);
            gtk_widget_set_margin_end(page, kPad);
            gtk_widget_set_margin_top(page, kPad);
            gtk_widget_set_margin_bottom(page, kPad);
            const std::wstring heading = password ? std::wstring(ask::kPasswordHeading) : question->heading;
            gtk_box_append(GTK_BOX(page), Label(heading, "title-4"));
            const std::wstring text = password ? ask::PasswordText(*password) : question->text;
            if (!text.empty())
                gtk_box_append(GTK_BOX(page), Label(text, nullptr));
            if (password)
            {
                a.field = gtk_password_entry_new();
                gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(a.field), TRUE);
                const std::string field = Narrow(ask::kPasswordField);
                g_object_set(a.field, "placeholder-text", field.c_str(), nullptr);
                gtk_accessible_update_property(GTK_ACCESSIBLE(a.field), GTK_ACCESSIBLE_PROPERTY_LABEL, field.c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                               Narrow(text).c_str(), -1);
                gtk_widget_set_margin_top(a.field, 8);
                gtk_box_append(GTK_BOX(page), a.field);
                if (password->wrong)
                    gtk_box_append(GTK_BOX(page), Label(ask::kPasswordWrong, "error"));
                GtkWidget* note = Label(ask::kPasswordNote, "caption");
                gtk_widget_add_css_class(note, "dim-label");
                gtk_box_append(GTK_BOX(page), note);
            }
            else if (q.pickOne)
            {
                GtkWidget* list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
                gtk_widget_set_margin_top(list, 8);
                for (size_t i = 0; i < q.choices.size(); ++i)
                {
                    const auto& c = q.choices[i];
                    GtkWidget* option = gtk_check_button_new();
                    GtkWidget* lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
                    gtk_box_append(GTK_BOX(lines), Label(c.label, "heading"));
                    if (!c.note.empty())
                    {
                        GtkWidget* note = Label(c.note, "caption");
                        gtk_widget_add_css_class(note, "dim-label");
                        gtk_box_append(GTK_BOX(lines), note);
                    }
                    gtk_check_button_set_child(GTK_CHECK_BUTTON(option), lines);
                    gtk_accessible_update_property(GTK_ACCESSIBLE(option), GTK_ACCESSIBLE_PROPERTY_LABEL, Narrow(c.label).c_str(),
                                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, Narrow(c.note).c_str(), -1);
                    if (!a.options.empty())
                        gtk_check_button_set_group(GTK_CHECK_BUTTON(option), GTK_CHECK_BUTTON(a.options.front()));
                    gtk_check_button_set_active(GTK_CHECK_BUTTON(option), i == 0);
                    gtk_box_append(GTK_BOX(list), option);
                    a.options.push_back(option);
                }
                gtk_box_append(GTK_BOX(page), list);
            }

            // The buttons: the primary one first (Enter presses it), Cancel last (Esc).
            const auto buttons = ask::ButtonsOf(q);
            bool notes = false;
            GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_set_halign(bar, GTK_ALIGN_END);
            gtk_widget_set_margin_top(bar, 16);
            struct Pressed
            {
                Asking* asking;
                int id;
                std::string note;
            };
            for (const auto& b : buttons)
            {
                GtkWidget* button = gtk_button_new_with_label(Narrow(b.label).c_str());
                if (b.primary && b.id != ask::kCancel)
                {
                    gtk_widget_add_css_class(button, "suggested-action");
                    a.primary = button;
                }
                std::string note;
                if (!password && !q.pickOne)
                    for (const auto& c : q.choices)
                        if (c.id == b.id)
                            note = Narrow(c.note);
                if (!note.empty())
                {
                    notes = true;
                    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, note.c_str(), -1);
                }
                auto* pressed = new Pressed{ &a, b.id, note };
                g_signal_connect_data(button, "clicked", G_CALLBACK(+[](GtkButton*, Pressed* p) {
                                          Asking& s = *p->asking;
                                          if (p->id != ask::kConfirm)
                                          {
                                              s.Answer(p->id);
                                              return;
                                          }
                                          if (s.password)
                                          {
                                              s.Answer(TakePassword(s.field, *s.secret) && !s.secret->empty() ? IDOK : ask::kCancel);
                                              return;
                                          }
                                          // The option picked.
                                          for (size_t i = 0; i < s.options.size(); ++i)
                                              if (gtk_check_button_get_active(GTK_CHECK_BUTTON(s.options[i])))
                                              {
                                                  s.Answer(s.question->choices[i].id);
                                                  return;
                                              }
                                          s.Answer(ask::kCancel);
                                      }),
                                      pressed, [](gpointer data, GClosure*) { delete static_cast<Pressed*>(data); }, GConnectFlags(0));
                // The line under the question says what the focused button does.
                GtkEventController* focus = gtk_event_controller_focus_new();
                g_signal_connect_data(focus, "enter", G_CALLBACK(+[](GtkEventControllerFocus*, Pressed* p) {
                                          if (p->asking->buttonNote)
                                              gtk_label_set_text(GTK_LABEL(p->asking->buttonNote), p->note.c_str());
                                      }),
                                      new Pressed{ &a, b.id, note }, [](gpointer data, GClosure*) { delete static_cast<Pressed*>(data); }, GConnectFlags(0));
                gtk_widget_add_controller(button, focus);
                gtk_box_append(GTK_BOX(bar), button);
            }
            if (notes)
            {
                a.buttonNote = Label(L"", "caption");
                gtk_widget_add_css_class(a.buttonNote, "dim-label");
                gtk_box_append(GTK_BOX(page), a.buttonNote);
            }
            gtk_box_append(GTK_BOX(page), bar);
            gtk_window_set_child(a.window, page);
            if (a.primary)
                gtk_window_set_default_widget(a.window, a.primary);
            if (a.field)
            {
                // Nothing typed, nothing to open; Enter in the field opens.
                gtk_widget_set_sensitive(a.primary, FALSE);
                g_signal_connect(a.field, "changed", G_CALLBACK(+[](GtkEditable* field, Asking* s) {
                                     gtk_widget_set_sensitive(s->primary, gtk_editable_get_text(field)[0] != '\0');
                                 }),
                                 &a);
                g_signal_connect(a.field, "activate", G_CALLBACK(+[](GtkPasswordEntry*, Asking* s) {
                                     if (gtk_widget_get_sensitive(s->primary))
                                         gtk_widget_activate(s->primary);
                                 }),
                                 &a);
            }

            // Esc and the window's own close are Cancel.
            GtkEventController* keys = gtk_shortcut_controller_new();
            gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                                 gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)),
                                                                  gtk_callback_action_new(
                                                                      [](GtkWidget*, GVariant*, gpointer data) -> gboolean {
                                                                          static_cast<Asking*>(data)->Answer(ask::kCancel);
                                                                          return TRUE;
                                                                      },
                                                                      &a, nullptr)));
            gtk_widget_add_controller(GTK_WIDGET(a.window), keys);
            g_signal_connect(a.window, "close-request", G_CALLBACK(+[](GtkWindow*, Asking* s) -> gboolean {
                                 s->Answer(ask::kCancel);
                                 return TRUE;   // the window goes below, once the answer is taken
                             }),
                             &a);

            gtk_window_present(a.window);
            if (a.field)
                gtk_widget_grab_focus(a.field);
            else if (!a.options.empty())
                gtk_widget_grab_focus(a.options.front());
            else if (a.primary)
                gtk_widget_grab_focus(a.primary);
            if (shown)
                shown(reinterpret_cast<HWND>(a.window));   // closes it at once if the job has gone
            if (!a.done)
                g_main_loop_run(a.loop);

            // What was typed goes with the window: the field is emptied before it does.
            if (a.field)
                gtk_editable_set_text(GTK_EDITABLE(a.field), "");
            g_object_set_data(G_OBJECT(a.window), kAskingKey, nullptr);
            g_signal_handlers_disconnect_by_data(a.window, &a);
            if (a.field)
                g_signal_handlers_disconnect_by_data(a.field, &a);
            gtk_window_destroy(a.window);
            g_object_unref(a.window);
            g_main_loop_unref(a.loop);
            return a.answer;
        }
    }

    ask::Presenter QuestionWindows(GtkApplication* app)
    {
        ask::Presenter presenter;
        presenter.choose = [app](HWND owner, const ask::Question& question, const std::function<void(HWND)>& shown) {
            return Run(app, owner, &question, nullptr, nullptr, shown);
        };
        presenter.password = [app](const ask::PasswordRequest& request, Secret& password, const std::function<void(HWND)>& shown) {
            return Run(app, nullptr, nullptr, &request, &password, shown);
        };
        presenter.close = [](HWND window) {
            // On the UI thread: the window may already have gone (answered just before the job stopped).
            auto* widget = reinterpret_cast<GtkWidget*>(window);
            for (GList* w = gtk_window_list_toplevels(); w; w = g_list_delete_link(w, w))
                if (w->data == widget)
                    if (auto* a = static_cast<Asking*>(g_object_get_data(G_OBJECT(widget), kAskingKey)))
                        a->Answer(ask::kCancel);
        };
        return presenter;
    }
}
