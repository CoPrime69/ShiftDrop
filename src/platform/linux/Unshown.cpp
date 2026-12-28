// The Linux side of share/Share.h and ocr/OcrEngine.h: features of Windows itself that Linux doesn't
// offer, so their slices are not on the wheel at all (rather than dimmed on every file). Share is
// Windows' share sheet; text recognition is Windows.Media.Ocr, and Linux has none without a trained
// model of its own (#96).
#include "PathUtil.h"
#include "ocr/OcrEngine.h"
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

    namespace ocr
    {
        std::unique_ptr<IEngine> MakeOcrEngine(const EngineServices&)
        {
            return std::make_unique<UnshownEngine>("ocr.");
        }
    }
}
