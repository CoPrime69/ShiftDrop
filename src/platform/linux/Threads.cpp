// The Linux side of platform/Threads.h: there is no COM, so a thread has nothing to join and nothing
// to undo.
#include "platform/Threads.h"

namespace sd::platform
{
    ComApartmentForThread::ComApartmentForThread(bool singleThreaded)
    {
        (void)singleThreaded;
        (void)m_joined;   // stays false: there was nothing to join
    }

    ComApartmentForThread::~ComApartmentForThread() = default;
}
