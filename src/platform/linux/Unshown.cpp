// The Linux side of share/Share.h: Windows' share sheet, which Linux doesn't have, so its slice is not on the
// wheel at all (rather than dimmed on every file).
#include "PathUtil.h"
#include "share/Share.h"

namespace sd
{
    namespace
    {
        class UnshownEngine final : public IEngine
        {
        public:
            explicit UnshownEngine(const char* prefix) : m_prefix(prefix) {}
            bool Handles(const Recipe& recipe) const override { return !recipe.steps.empty() && recipe.steps.front().action.starts_with(m_prefix); }
            bool Applies(const Recipe&, const std::wstring&) const override { return false; }
            bool Accepts(const Recipe&, const std::wstring&, std::wstring* why) const override
            {
                if (why)
                    *why = L"not on Linux";
                return false;
            }
            ItemResult Run(const Recipe&, int64_t, const std::wstring&, std::stop_token, const ProgressFn&) const override
            {
                ItemResult r;
                r.error = L"not on Linux";
                return r;
            }
        private:
            const char* m_prefix;
        };
    }

    namespace share
    {
        Hooks& Platform()
        {
            static Hooks hooks;
            return hooks;
        }

        std::unique_ptr<IEngine> MakeShareEngine(const EngineServices&)
        {
            return std::make_unique<UnshownEngine>("share.");
        }
    }
}
