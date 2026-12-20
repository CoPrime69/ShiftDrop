#pragma once
#include "Log.h"
#include "Utf.h"
#include "platform/Threads.h"

#include <exception>
#include <thread>
#include <utility>

namespace sd
{
    // Runs `fn` on a new detached thread with COM in the multithreaded apartment (WinRT and WIC calls
    // block, so never on the UI thread). An exception is logged, not thrown.
    template <class Fn>
    void RunMtaDetached(Fn fn)
    {
        std::thread([fn = std::move(fn)]() mutable {
            const platform::ComApartmentForThread com(false);
            try
            {
                fn();
            }
            catch (const std::exception& e)
            {
                log::Warn(L"worker: {}", Widen(e.what()));
            }
            catch (...)
            {
                log::Warn(L"worker: unknown error");
            }
        }).detach();
    }
}
