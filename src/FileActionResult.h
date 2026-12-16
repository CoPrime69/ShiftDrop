#pragma once
#include <string>

namespace sd
{
    // What an instant file action (FileActions.h) came to: a one-line message for the notification, or
    // an error message with ok = false.
    struct FileActionResult
    {
        bool ok = false;
        std::wstring message;
    };
}
