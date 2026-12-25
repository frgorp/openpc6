#pragma once
#include "pc6_protocol.hpp"
#include <FL/Fl_Widget.H>
#include <deque>
#include <string>

namespace openpc6::ui {

class GaugeCardWidget : public Fl_Widget {
public:
    GaugeCardWidget(int X, int Y, int W, int H, const char* title);

    void set_config(const std::string& unit, float min_v, float max_v,
                    Fl_Color accent, float warn_v = 1e9f, float danger_v = 1e9f);
    void set_value(float val, const std::string& formatted, const std::string& subtitle = "");

protected:
    void draw() override;

private:
    std::string title_;
    std::string unit_;
    std::string formatted_ = "--";
    std::string subtitle_;
    float value_ = 0.0f;
    float min_v_ = 0.0f;
    float max_v_ = 100.0f;
    float warn_v_ = 1e9f;
    float danger_v_ = 1e9f;
    Fl_Color accent_ = 0x3B82F600;
};

struct TelemetrySample {
    float rpm = 0.0f;
    float tps = 0.0f;
    float afr = 14.7f;
    float fuel_adj = 0.0f;
    float duty_out = 0.0f;
};

class StripChartWidget : public Fl_Widget {
public:
    StripChartWidget(int X, int Y, int W, int H, const char* L = nullptr);

    void push_sample(const TelemetrySample& s);
    void clear();
    size_t sample_count() const { return samples_.size(); }

protected:
    void draw() override;

private:
    std::deque<TelemetrySample> samples_;
    static constexpr size_t kMaxSamples = 240;
};

} // namespace openpc6::ui
