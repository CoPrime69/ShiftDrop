#pragma once
#include <utility>

namespace sd
{
    // Runs a function when it goes out of scope, as wil::scope_exit does, for code every system builds:
    // const auto cleanUp = AtScopeExit([&] { ... });
    template <class Fn>
    class ScopeExit
    {
    public:
        explicit ScopeExit(Fn fn) : m_fn(std::move(fn)) {}
        ~ScopeExit() { m_fn(); }
        ScopeExit(const ScopeExit&) = delete;
        ScopeExit& operator=(const ScopeExit&) = delete;
    private:
        Fn m_fn;
    };

    template <class Fn>
    [[nodiscard]] ScopeExit<Fn> AtScopeExit(Fn fn)
    {
        return ScopeExit<Fn>(std::move(fn));
    }
}
