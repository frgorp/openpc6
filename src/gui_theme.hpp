#pragma once
#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace openpc6::ui {

// Modern dark-slate motorsport / dyno engineering theme
inline constexpr Fl_Color kBgWindow     = 0x14171E00; // #14171E
inline constexpr Fl_Color kBgSurface    = 0x1C212B00; // #1C212B
inline constexpr Fl_Color kBgElevated   = 0x252B3800; // #252B38
inline constexpr Fl_Color kBgInput      = 0x10131800; // #101318
inline constexpr Fl_Color kBorder       = 0x333C4E00; // #333C4E
inline constexpr Fl_Color kBorderLight  = 0x45506800; // #455068

inline constexpr Fl_Color kTextPrimary  = 0xE6ECF500; // #E6ECF5
inline constexpr Fl_Color kTextMuted    = 0x8F9BB000; // #8F9BB0
inline constexpr Fl_Color kTextDim      = 0x64708500; // #647085

inline constexpr Fl_Color kAccentBlue   = 0x3B82F600; // #3B82F6
inline constexpr Fl_Color kAccentCyan   = 0x22D3EE00; // #22D3EE
inline constexpr Fl_Color kAccentGreen  = 0x22C55E00; // #22C55E
inline constexpr Fl_Color kAccentAmber  = 0xF59E0B00; // #F59E0B
inline constexpr Fl_Color kAccentRed    = 0xEF444400; // #EF4444
inline constexpr Fl_Color kAccentPurple = 0xC084FC00; // #C084FC

inline Fl_Color rgb(int r, int g, int b) {
    auto clamp8 = [](int v) -> uchar {
        return static_cast<uchar>(std::max(0, std::min(255, v)));
    };
    return fl_rgb_color(clamp8(r), clamp8(g), clamp8(b));
}

inline void apply_dark_theme() {
    Fl::scheme("gtk+");
    Fl::background(0x1C, 0x21, 0x2B);
    Fl::background2(0x10, 0x13, 0x18);
    Fl::foreground(0xE6, 0xEC, 0xF5);
    Fl::set_color(FL_SELECTION_COLOR, 0x3B, 0x82, 0xF6);
    Fl::set_color(FL_INACTIVE_COLOR,  0x64, 0x70, 0x85);
    Fl::visible_focus(0);
}

// Compute RGB heatmap color for fuel/ignition/diff cells.
inline void heatmap_rgb(float val, float max_abs, bool diff_mode, int& r, int& g, int& b) {
    float span = std::max(1.0f, max_abs);
    float t = std::max(-1.0f, std::min(1.0f, val / span));

    if (diff_mode) {
        if (std::fabs(val) < 0.001f) {
            r = 32; g = 38; b = 50;
            return;
        }
        if (t > 0.0f) {
            // Slate -> Emerald green
            r = static_cast<int>(30 - 10 * t);
            g = static_cast<int>(45 + 145 * t);
            b = static_cast<int>(52 + 45 * t);
        } else {
            float u = -t;
            // Slate -> Crimson red
            r = static_cast<int>(45 + 175 * u);
            g = static_cast<int>(38 + 12 * (1.0f - u));
            b = static_cast<int>(48 + 12 * (1.0f - u));
        }
        return;
    }

    if (std::fabs(val) < 0.001f) {
        r = 34; g = 40; b = 53;
        return;
    }

    if (t < 0.0f) {
        // Lean / Retard: dark slate -> cobalt -> bright cyan-blue
        float u = -t;
        if (u < 0.5f) {
            float k = u * 2.0f;
            r = static_cast<int>(34 - 16 * k);
            g = static_cast<int>(48 + 48 * k);
            b = static_cast<int>(76 + 96 * k);
        } else {
            float k = (u - 0.5f) * 2.0f;
            r = static_cast<int>(18 + 16 * k);
            g = static_cast<int>(96 + 86 * k);
            b = static_cast<int>(172 + 56 * k);
        }
    } else {
        // Rich / Advance: dark olive -> warm amber -> vivid orange-red
        float u = t;
        if (u < 0.5f) {
            float k = u * 2.0f;
            r = static_cast<int>(52 + 142 * k);
            g = static_cast<int>(64 + 80 * k);
            b = static_cast<int>(40 - 14 * k);
        } else {
            float k = (u - 0.5f) * 2.0f;
            r = static_cast<int>(194 + 34 * k);
            g = static_cast<int>(144 - 84 * k);
            b = static_cast<int>(26 + 18 * k);
        }
    }
}

inline Fl_Color heatmap_color(float val, float max_abs, bool diff_mode) {
    int r = 34, g = 40, b = 53;
    heatmap_rgb(val, max_abs, diff_mode, r, g, b);
    return rgb(r, g, b);
}

inline Fl_Color contrast_text_for_rgb(int r, int g, int b) {
    float lum = 0.299f * r + 0.587f * g + 0.114f * b;
    return lum > 142.0f ? rgb(14, 18, 24) : kTextPrimary;
}

} // namespace openpc6::ui
