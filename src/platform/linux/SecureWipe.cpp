// The Linux side of platform/SecureWipe.h.
#include "platform/SecureWipe.h"

#include <string.h>

namespace sd::platform
{
    void WipeSecret(void* data, size_t bytes)
    {
        explicit_bzero(data, bytes);   // glibc's memset that the compiler may not optimise away
    }
}
