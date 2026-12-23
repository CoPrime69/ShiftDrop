#pragma once
#include "platform/WinTypes.h"

#include <glib.h>

namespace sd::linuxapp
{
    // A key as shared code takes it: its Windows code (WinTypes.h), or its upper-case letter or digit.
    // 0 for any other.
    UINT WindowsKey(guint keyval);
}
