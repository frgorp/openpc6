#include "telemetry_widgets.hpp"
#include "gui_theme.hpp"
#include <FL/fl_draw.H>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace openpc6::ui {

// ============================================================================
// GaugeCardWidget
// ============================================================================

GaugeCardWidget::GaugeCardWidget(int X, int Y, int W, int H, const char* title)
    : Fl_Widget(X, Y, W, H, nullptr), title_(title ? title : "") {}

void GaugeCardWidget::set_config(const std::string& unit, float min_v, float max_v,
                                 Fl_Color accent, float warn_v, float danger_v) {
    unit_ = unit;
    min_v_ = min_v;
    max_v_ = max_v;
    accent_ = accent;
    warn_v_ = warn_v;
    danger_v_ = danger_v;
}

void GaugeCardWidget::set_value(float val, const std::string& formatted, const std::string& subtitle) {
    value_ = val;
    formatted_ = formatted;
    subtitle_ = subtitle;
    redraw();
}

void GaugeCardWidget::draw() {
    fl_push_clip(x(), y(), w(), h());

    // Card background + border
    fl_color(kBgSurface);
    fl_rectf(x(), y(), w(), h());
    fl_color(kBorder);
    fl_rect(x(), y(), w(), h());

    // Determine dynamic bar color
    Fl_Color bar_col = accent_;
    if (value_ >= danger_v_) bar_col = kAccentRed;
    else if (value_ >= warn_v_) bar_col = kAccentAmber;

    // Top accent strip
    fl_color(bar_col);
    fl_rectf(x() + 1, y() + 1, w() - 2, 3);

    // Title
    fl_font(FL_HELVETICA_BOLD, 11);
    fl_color(kTextMuted);
    fl_draw(title_.c_str(), x() + 12, y() + 10, w() - 24, 16, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    // Unit (top-right)
    if (!unit_.empty()) {
        fl_font(FL_HELVETICA, 10);
        fl_color(kTextDim);
        fl_draw(unit_.c_str(), x() + 12, y() + 10, w() - 24, 16, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    }

    // Big numeric value
    fl_font(FL_COURIER_BOLD, 24);
    fl_color(kTextPrimary);
    fl_draw(formatted_.c_str(), x() + 12, y() + 28, w() - 24, 30, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    // Optional subtitle
    if (!subtitle_.empty()) {
        fl_font(FL_HELVETICA, 10);
        fl_color(kTextMuted);
        fl_draw(subtitle_.c_str(), x() + 12, y() + 56, w() - 24, 14, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }

    // Horizontal gauge bar at bottom
    int bx = x() + 12;
    int bw = std::max(20, w() - 24);
    int by = y() + h() - 15;
    int bh = 7;

    fl_color(kBgInput);
    fl_rectf(bx, by, bw, bh);
    float frac = (max_v_ > min_v_) ? (value_ - min_v_) / (max_v_ - min_v_) : 0.0f;
    frac = std::max(0.0f, std::min(1.0f, frac));
    int fw = static_cast<int>(bw * frac);
    if (fw > 0) {
        fl_color(bar_col);
        fl_rectf(bx, by, fw, bh);
    }
    fl_color(kBorder);
    fl_rect(bx, by, bw, bh);

    fl_pop_clip();
}

// ============================================================================
// StripChartWidget
// ============================================================================

StripChartWidget::StripChartWidget(int X, int Y, int W, int H, const char* L)
    : Fl_Widget(X, Y, W, H, L) {}

void StripChartWidget::push_sample(const TelemetrySample& s) {
    samples_.push_back(s);
    while (samples_.size() > kMaxSamples) {
        samples_.pop_front();
    }
    redraw();
}

void StripChartWidget::clear() {
    samples_.clear();
    redraw();
}

void StripChartWidget::draw() {
    fl_push_clip(x(), y(), w(), h());

    fl_color(kBgInput);
    fl_rectf(x(), y(), w(), h());
    fl_color(kBorder);
    fl_rect(x(), y(), w(), h());

    // Header / legend strip
    fl_color(kBgElevated);
    fl_rectf(x() + 1, y() + 1, w() - 2, 28);
    fl_color(kBorder);
    fl_xyline(x() + 1, y() + 28, x() + w() - 2);

    fl_font(FL_HELVETICA_BOLD, 12);
    fl_color(kTextPrimary);
    fl_draw("Live Multi-Channel Strip Chart (24s Window)",
            x() + 12, y() + 1, 320, 28, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    // Legend swatches
    struct LegendItem { const char* name; Fl_Color col; };
    const LegendItem items[4] = {
        {"RPM (0-15k)", kAccentCyan},
        {"TPS (0-100%)", kAccentAmber},
        {"AFR (10-17)", kAccentGreen},
        {"Fuel (-15..+15%)", kAccentPurple},
    };
    int lx = x() + w() - 480;
    if (lx < x() + 280) lx = x() + 280;
    fl_font(FL_HELVETICA_BOLD, 10);
    for (int i = 0; i < 4; ++i) {
        fl_color(items[i].col);
        fl_rectf(lx, y() + 10, 10, 10);
        fl_color(kTextPrimary);
        fl_draw(items[i].name, lx + 14, y() + 1, 105, 28, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        lx += 116;
    }

    // Plot area
    int px = x() + 48;
    int py = y() + 38;
    int pw = std::max(40, w() - 62);
    int ph = std::max(40, h() - 56);

    // Subtle horizontal & vertical grid
    fl_color(rgb(30, 37, 48));
    for (int i = 0; i <= 4; ++i) {
        int gy = py + (ph * i) / 4;
        fl_xyline(px, gy, px + pw);
        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "%d%%", 100 - i * 25);
        fl_font(FL_COURIER, 10);
        fl_color(kTextDim);
        fl_draw(lbl, x() + 4, gy - 6, 38, 12, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
        fl_color(rgb(30, 37, 48));
    }
    for (int i = 0; i <= 8; ++i) {
        int gx = px + (pw * i) / 8;
        fl_yxline(gx, py, py + ph);
    }

    fl_color(kBorder);
    fl_rect(px, py, pw, ph);

    if (samples_.size() < 2) {
        fl_font(FL_HELVETICA, 12);
        fl_color(kTextMuted);
        fl_draw("Connect to a PC6 or Simulator to stream live telemetry...",
                px, py, pw, ph, FL_ALIGN_CENTER);
        fl_pop_clip();
        return;
    }

    auto draw_trace = [&](Fl_Color col, auto norm_fn) {
        fl_color(col);
        fl_line_style(FL_SOLID, 2);
        size_t n = samples_.size();
        for (size_t i = 1; i < n; ++i) {
            float x0 = px + pw * (static_cast<float>(kMaxSamples - n + i - 1) / static_cast<float>(kMaxSamples - 1));
            float x1 = px + pw * (static_cast<float>(kMaxSamples - n + i)     / static_cast<float>(kMaxSamples - 1));
            float v0 = std::max(0.0f, std::min(1.0f, norm_fn(samples_[i - 1])));
            float v1 = std::max(0.0f, std::min(1.0f, norm_fn(samples_[i])));
            int y0 = py + ph - static_cast<int>(v0 * ph);
            int y1 = py + ph - static_cast<int>(v1 * ph);
            fl_line(static_cast<int>(x0), y0, static_cast<int>(x1), y1);
        }
        fl_line_style(0);
    };

    draw_trace(kAccentCyan,   [](const TelemetrySample& s) { return s.rpm / 15000.0f; });
    draw_trace(kAccentAmber,  [](const TelemetrySample& s) { return s.tps / 100.0f; });
    draw_trace(kAccentGreen,  [](const TelemetrySample& s) { return (s.afr - 10.0f) / 7.0f; });
    draw_trace(kAccentPurple, [](const TelemetrySample& s) { return (s.fuel_adj + 15.0f) / 30.0f; });

    fl_pop_clip();
}

} // namespace openpc6::ui
