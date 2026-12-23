#pragma once
#include "toast/ToastXml.h"

#include <gio/gio.h>

#include <string>
#include <vector>

// A finished batch's notification on Linux: the same title, text and buttons as Windows' toast
// (toast::BuildXml), as a GNotification the desktop shows for the app (GApplication sends it, under
// the app's ID). A click and the buttons call the app's actions: "app.reveal" with the outputs, to
// show them in the file manager, and "app.open" with the one output, to open it.
namespace sd::linuxapp
{
    inline constexpr const char* kRevealAction = "reveal";   // parameter: the paths (as)
    inline constexpr const char* kOpenAction = "open";       // parameter: the path (s)

    struct NotificationSpec
    {
        struct Button
        {
            std::string label;
            std::string action;              // "app.open", "app.reveal"
            std::vector<std::string> paths;  // its target: one path for app.open, the outputs for app.reveal
            bool operator==(const Button&) const = default;
        };
        std::string title;
        std::string body;
        std::string defaultAction;           // a click on the notification; empty: nothing
        std::vector<std::string> defaultPaths;
        std::vector<Button> buttons;
    };

    // What Windows' toast for `content` says and does, as a notification. A failed batch has no
    // buttons: the desktop's own close is Windows' Dismiss. Update offers are Windows' alone.
    NotificationSpec NotificationFor(const toast::Content& content);
    // The GNotification for it (a new reference).
    GNotification* MakeNotification(const NotificationSpec& spec);
}
