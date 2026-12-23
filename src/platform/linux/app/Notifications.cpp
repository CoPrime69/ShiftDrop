// A finished batch's notification as a GNotification (Notifications.h).
#include "platform/linux/app/Notifications.h"
#include "Utf.h"

namespace sd::linuxapp
{
    namespace
    {
        std::vector<std::string> Narrowed(const std::vector<std::wstring>& paths)
        {
            std::vector<std::string> out;
            out.reserve(paths.size());
            for (const auto& p : paths)
                out.push_back(Narrow(p));
            return out;
        }

        GVariant* Target(const std::string& action, const std::vector<std::string>& paths)
        {
            if (action == std::string("app.") + kOpenAction)
                return g_variant_new_string(paths.empty() ? "" : paths.front().c_str());
            GVariantBuilder list;
            g_variant_builder_init(&list, G_VARIANT_TYPE("as"));
            for (const auto& p : paths)
                g_variant_builder_add(&list, "s", p.c_str());
            return g_variant_builder_end(&list);
        }
    }

    NotificationSpec NotificationFor(const toast::Content& content)
    {
        NotificationSpec spec;
        spec.title = Narrow(content.title);
        spec.body = Narrow(content.text);
        if (content.outputs.empty() || content.update)
            return spec;
        const auto paths = Narrowed(content.outputs);
        const std::string reveal = std::string("app.") + kRevealAction, open = std::string("app.") + kOpenAction;
        spec.defaultAction = reveal;
        spec.defaultPaths = paths;
        if (content.failed)
            return spec;
        if (paths.size() == 1)
            spec.buttons.push_back({ "Open", open, paths });
        spec.buttons.push_back({ "Open folder", reveal, paths });
        return spec;
    }

    GNotification* MakeNotification(const NotificationSpec& spec)
    {
        GNotification* n = g_notification_new(spec.title.c_str());
        if (!spec.body.empty())
            g_notification_set_body(n, spec.body.c_str());
        if (!spec.defaultAction.empty())
            g_notification_set_default_action_and_target_value(n, spec.defaultAction.c_str(), Target(spec.defaultAction, spec.defaultPaths));
        for (const auto& b : spec.buttons)
            g_notification_add_button_with_target_value(n, b.label.c_str(), b.action.c_str(), Target(b.action, b.paths));
        return n;
    }
}
