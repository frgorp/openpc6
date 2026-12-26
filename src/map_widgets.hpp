#pragma once
#include "pvm_format.hpp"
#include <FL/Fl_Input.H>
#include <FL/Fl_Table.H>
#include <FL/Fl_Widget.H>
#include <functional>
#include <string>

namespace openpc6::ui {

class MapTableWidget : public Fl_Table {
public:
    MapTableWidget(int X, int Y, int W, int H, const char* L = nullptr);

    void set_map_data(PvmDeviceMap* dev, size_t table_idx);
    void set_compare_map(const PvmDeviceMap* cmp, bool show_diff);
    void set_show_total(bool show_total);
    void set_live_point(bool active, float rpm, float tps);
    void set_limits(bool enforce_limits);

    void get_selection_bounds(int& r1, int& c1, int& r2, int& c2) const;
    void set_selection_bounds(int r1, int c1, int r2, int c2);

    // Trigger inline editor on current anchor cell
    void begin_edit_cell(int r, int c, const char* initial_text = nullptr);
    void commit_edit();
    void cancel_edit();

    std::string selection_to_tsv() const;
    bool paste_tsv(const std::string& tsv);

    // Callbacks
    std::function<void()> on_before_mutate;
    std::function<void()> on_data_changed;
    std::function<void()> on_selection_changed;
    std::function<void()> on_undo;
    std::function<void()> on_redo;

protected:
    void draw_cell(TableContext context, int R = 0, int C = 0,
                   int X = 0, int Y = 0, int W = 0, int H = 0) override;
    int handle(int event) override;

private:
    static void input_cb(Fl_Widget* w, void* data);
    void sync_dimensions();
    float clamp_value(float v) const;
    float table_max_abs() const;
    float get_compare_value(size_t r, size_t c, bool& ok) const;
    float get_base_value(size_t r, size_t c, bool& ok) const;
    int find_nearest_index(const std::vector<float>& axis, float target) const;

    PvmDeviceMap* dev_ = nullptr;
    size_t table_idx_ = 0;
    const PvmDeviceMap* cmp_dev_ = nullptr;
    bool show_diff_ = false;
    bool show_total_ = false;
    bool enforce_limits_ = false;

    bool live_active_ = false;
    float live_rpm_ = 0.0f;
    float live_tps_ = 0.0f;

    int sel_r1_ = 0, sel_c1_ = 0, sel_r2_ = 0, sel_c2_ = 0;
    int anchor_r_ = 0, anchor_c_ = 0;
    bool dragging_ = false;

    Fl_Input* edit_input_ = nullptr;
    int edit_r_ = -1;
    int edit_c_ = -1;
};

class Surface3DWidget : public Fl_Widget {
public:
    Surface3DWidget(int X, int Y, int W, int H, const char* L = nullptr);

    void set_map_data(const PvmDeviceMap* dev, size_t table_idx);
    void set_compare_map(const PvmDeviceMap* cmp, bool show_diff);
    void set_show_total(bool show_total);
    void set_live_point(bool active, float rpm, float tps, float value);
    void reset_view();

protected:
    void draw() override;
    int handle(int event) override;

private:
    struct Vec3 { float x, y, z; };
    struct ScreenPt { float sx, sy, depth; };

    ScreenPt project(float nx, float ny, float nz, float cx, float cy, float scale) const;
    float sample_value(size_t r, size_t c) const;

    const PvmDeviceMap* dev_ = nullptr;
    size_t table_idx_ = 0;
    const PvmDeviceMap* cmp_dev_ = nullptr;
    bool show_diff_ = false;
    bool show_total_ = false;

    bool live_active_ = false;
    float live_rpm_ = 0.0f;
    float live_tps_ = 0.0f;
    float live_val_ = 0.0f;

    float yaw_deg_ = -42.0f;
    float pitch_deg_ = 28.0f;
    float zoom_ = 1.0f;

    bool dragging_ = false;
    int last_x_ = 0;
    int last_y_ = 0;
};

} // namespace openpc6::ui
