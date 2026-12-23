// The Linux windows' look (Style.h).
#include "platform/linux/app/Style.h"

#include <format>

namespace sd::linuxapp
{
    namespace
    {
        std::string Hex(uint32_t rgb)
        {
            return std::format("#{:06X}", rgb & 0xFFFFFF);
        }
    }

    std::string StyleSheet(const accent::Variants& accent, bool dark)
    {
        // The accent's tone for the theme, with the text that reads on it (accent::Variants): GTK's
        // own accent colours, so every control that has one uses ShiftDrop's.
        const uint32_t fill = dark ? accent.dark : accent.light;
        const uint32_t onFill = dark ? accent::kTextOnDark : accent::kTextOnLight;
        // Status text, readable on the window and cards of either theme: the brand's colours, as
        // theme::brand has them on Windows (kError, kErrorOnDark, kWarn, kWarnOnDark in Theme.h).
        const uint32_t problem = dark ? 0xFF7A7A : 0xC02B2B, warn = dark ? 0xF5C04A : 0x8A5A00;
        std::string css = std::format("@define-color accent_bg_color {0};\n"
                                      "@define-color accent_fg_color {1};\n"
                                      "@define-color accent_color {0};\n"
                                      "@define-color sd_problem {2};\n"
                                      "@define-color sd_warn {3};\n",
                                      Hex(fill), Hex(onFill), Hex(problem), Hex(warn));
        // GTK's own theme writes its blue into each rule instead of naming it, so the rules that show
        // the accent are given ShiftDrop's, in the same shades GTK derives from its blue: the suggested
        // button (a disabled one keeps GTK's grey), a checked box or radio, a switch that is on, focus
        // rings, selections and links.
        const auto darker = [&](double t) { return Hex(accent::Mix(fill, 0x000000, t)); };
        const auto lighter = [&](double t) { return Hex(accent::Mix(fill, 0xFFFFFF, t)); };
        const auto alpha = [&](double a) { return std::format("rgba({}, {}, {}, {})", fill >> 16 & 0xFF, fill >> 8 & 0xFF, fill & 0xFF, a); };
        css += std::format(
            "button.suggested-action:not(:disabled) {{ color: {1}; border-color: {7}; background-image: linear-gradient(to top, {2} 2px, {0}); }}\n"
            "button.suggested-action:hover:not(:disabled) {{ color: {1}; border-color: {6}; background-image: linear-gradient(to top, {6}, {3} 1px); }}\n"
            "button.suggested-action:active:not(:disabled), button.suggested-action:checked:not(:disabled) {{ color: {1}; border-color: {6}; background-image: image({5}); }}\n"
            "button.suggested-action.flat:not(:disabled) {{ color: {0}; }}\n"
            "check:checked, radio:checked {{ background-image: linear-gradient(to bottom, {9} 20%, {0} 90%); border-color: {4}; color: {1}; }}\n"
            "check:checked:hover, radio:checked:hover {{ background-image: linear-gradient(to bottom, {10} 10%, {8} 90%); }}\n"
            "switch:checked {{ color: {1}; border-color: {6}; background-color: {0}; }}\n"
            "switch:checked > slider {{ border: 1px solid {6}; }}\n"
            "entry:focus-within, spinbutton:focus-within {{ outline-color: {12}; }}\n"
            "button:focus:focus-visible:not(.suggested-action), checkbutton:focus:focus-visible, switch:focus:focus-visible, row:focus:focus-visible,"
            " label:focus:focus-visible, link:focus:focus-visible {{ outline-color: {12}; }}\n"
            "text > selection:focus-within, label > selection:focus-within {{ background-color: {11}; }}\n"
            "link, button.link {{ color: {0}; }}\n"
            "progressbar > trough > progress {{ background-color: {0}; border-color: {4}; }}\n",
            // 0 the accent, 1 text on it, 2..7 darker, 8..10 lighter, 11 and 12 see-through
            Hex(fill), Hex(onFill), darker(0.04), darker(0.15), darker(0.2), darker(0.28), darker(0.3), darker(0.4), lighter(0.05), lighter(0.1),
            lighter(0.2), alpha(0.3), alpha(0.5));
        // History (HistoryWindow.cpp on Windows): 58 px rows, a file's mark in a rounded square, the
        // file's name in semibold, pills for what isn't plainly done.
        css += R"css(
.sd-runs row { min-height: 58px; padding: 0 16px; }
.sd-runs row:selected { background-color: @accent_bg_color; color: @accent_fg_color; }
.sd-runs row:selected .dim-label { color: @accent_fg_color; opacity: 0.8; }
.sd-runs .sd-day { padding: 12px 16px 4px; font-weight: 600; }
.sd-runs.sd-fields row { min-height: 32px; }
.sd-mark { min-width: 32px; min-height: 32px; border-radius: 6px; background-color: alpha(currentColor, 0.08); }
.sd-files { font-weight: 600; }
.sd-muted .sd-files { opacity: 0.6; }
.sd-pill { border-radius: 999px; padding: 1px 8px; font-size: smaller; font-weight: 600; background-color: alpha(currentColor, 0.12); }
.sd-problem { color: @sd_problem; }
.sd-warn { color: @sd_warn; }
.sd-runs row:selected .sd-problem, .sd-runs row:selected .sd-warn { color: @accent_fg_color; }
.sd-card { border-radius: 8px; }
window.wheel { background: none; box-shadow: none; }
window.wheel *:drop(active) { box-shadow: none; outline: none; border: none; }
.sd-side { padding: 16px 12px; }
.sd-page { padding: 24px; }
.sd-setting { border-radius: 8px; padding: 14px 16px; background-color: alpha(currentColor, 0.04); border: 1px solid alpha(currentColor, 0.08); }
.sd-setting-title { font-weight: 600; }
.sd-example { border-radius: 6px; padding: 10px 12px; background-color: alpha(currentColor, 0.05); }
.sd-swatch { padding: 2px; min-width: 32px; min-height: 32px; border-radius: 999px; }
.sd-swatch:checked { background: none; }
.sd-chip { border-radius: 999px; padding: 3px 12px; }
.sd-chip:checked { background-color: @accent_bg_color; background-image: none; color: @accent_fg_color; border-color: @accent_bg_color; }
)css";
        return css;
    }
}
