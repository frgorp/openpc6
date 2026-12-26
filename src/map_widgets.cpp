#include "map_widgets.hpp"
#include "gui_theme.hpp"
#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace openpc6::ui {

static constexpr float kPi = 3.14159265358979323846f;

static const PvmTable* find_matching_base_table(const PvmDeviceMap* dev, const PvmTable& tbl) {
    if (!dev) return nullptr;
    uint8_t base_cls = 0;
    if (tbl.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment)) {
        base_cls = static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment);
    } else if (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)) {
        base_cls = static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment);
    } else {
        return nullptr;
    }
    const PvmTable* fallback = nullptr;
    for (const auto& bt : dev->tables) {
        if (bt.table_class != base_cls || bt.position != tbl.position) continue;
        if (bt.gears_mask == tbl.gears_mask) return &bt;
        if (!fallback && (bt.gears_mask & tbl.gears_mask) != 0) fallback = &bt;
    }
    return fallback;
}

// ============================================================================
// MapTableWidget
// ============================================================================

MapTableWidget::MapTableWidget(int X, int Y, int W, int H, const char* L)
    : Fl_Table(X, Y, W, H, L) {
    box(FL_BORDER_BOX);
    color(kBgInput);
    selection_color(kAccentBlue);
    row_header(1);
    row_header_width(64);
    row_header_color(kBgElevated);
    col_header(1);
    col_header_height(26);
    col_header_color(kBgElevated);
    row_resize(0);
    col_resize(1);
    col_width_all(58);
    row_height_all(23);
    when(FL_WHEN_NEVER);

    edit_input_ = new Fl_Input(0, 0, 0, 0);
    edit_input_->box(FL_FLAT_BOX);
    edit_input_->color(rgb(16, 26, 44));
    edit_input_->textcolor(kTextPrimary);
    edit_input_->textfont(FL_COURIER_BOLD);
    edit_input_->textsize(12);
    edit_input_->cursor_color(kAccentCyan);
    edit_input_->when(FL_WHEN_ENTER_KEY_ALWAYS);
    edit_input_->callback(input_cb, this);
    edit_input_->hide();

    end();
}

void MapTableWidget::set_map_data(PvmDeviceMap* dev, size_t table_idx) {
    cancel_edit();
    dev_ = dev;
    table_idx_ = table_idx;
    sync_dimensions();
    sel_r1_ = sel_r2_ = anchor_r_ = 0;
    sel_c1_ = sel_c2_ = anchor_c_ = 0;
    redraw();
}

void MapTableWidget::set_compare_map(const PvmDeviceMap* cmp, bool show_diff) {
    cmp_dev_ = cmp;
    show_diff_ = show_diff;
    redraw();
}

void MapTableWidget::set_show_total(bool show_total) {
    show_total_ = show_total;
    redraw();
}

void MapTableWidget::set_live_point(bool active, float rpm, float tps) {
    bool changed = (live_active_ != active) ||
                   (std::fabs(live_rpm_ - rpm) > 10.0f) ||
                   (std::fabs(live_tps_ - tps) > 0.25f);
    live_active_ = active;
    live_rpm_ = rpm;
    live_tps_ = tps;
    if (changed) redraw();
}

void MapTableWidget::set_limits(bool enforce_limits) {
    enforce_limits_ = enforce_limits;
}

void MapTableWidget::sync_dimensions() {
    if (!dev_ || table_idx_ >= dev_->tables.size()) {
        rows(0);
        cols(0);
        return;
    }
    const auto& tbl = dev_->tables[table_idx_];
    rows(static_cast<int>(tbl.ny));
    cols(static_cast<int>(tbl.nx));
    row_height_all(23);
    // Size columns comfortably to fill available width when possible
    int avail = std::max(300, w() - row_header_width() - 22);
    int cw = tbl.nx > 0 ? std::max(50, std::min(72, avail / static_cast<int>(tbl.nx))) : 56;
    col_width_all(cw);
}

void MapTableWidget::get_selection_bounds(int& r1, int& c1, int& r2, int& c2) const {
    r1 = std::min(sel_r1_, sel_r2_);
    r2 = std::max(sel_r1_, sel_r2_);
    c1 = std::min(sel_c1_, sel_c2_);
    c2 = std::max(sel_c1_, sel_c2_);
}

void MapTableWidget::set_selection_bounds(int r1, int c1, int r2, int c2) {
    if (rows() <= 0 || cols() <= 0) return;
    sel_r1_ = std::max(0, std::min(rows() - 1, r1));
    sel_r2_ = std::max(0, std::min(rows() - 1, r2));
    sel_c1_ = std::max(0, std::min(cols() - 1, c1));
    sel_c2_ = std::max(0, std::min(cols() - 1, c2));
    anchor_r_ = sel_r1_;
    anchor_c_ = sel_c1_;
    redraw();
    if (on_selection_changed) on_selection_changed();
}

float MapTableWidget::clamp_value(float v) const {
    if (!dev_ || table_idx_ >= dev_->tables.size()) return v;
    const auto& tbl = dev_->tables[table_idx_];
    bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment) ||
                   tbl.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment));
    if (enforce_limits_) {
        if (is_ign) {
            return std::max(-8.0f, std::min(8.0f, v));
        }
        return std::max(-15.0f, std::min(15.0f, v));
    }
    return is_ign ? std::max(-25.0f, std::min(25.0f, v)) : std::max(-100.0f, std::min(250.0f, v));
}

float MapTableWidget::table_max_abs() const {
    if (!dev_ || table_idx_ >= dev_->tables.size()) return 15.0f;
    const auto& tbl = dev_->tables[table_idx_];
    if (show_diff_) return 10.0f;
    bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment) ||
                   tbl.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment));
    float m = is_ign ? 8.0f : 15.0f;
    if (show_total_) {
        bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
        for (size_t r = 0; r < tbl.ny; ++r) {
            for (size_t c = 0; c < tbl.nx; ++c) {
                bool ok = false;
                float b = get_base_value(r, c, ok);
                float uv = tbl.values[r * tbl.nx + c];
                float v = ok ? combine_pc6_base_and_user(b, uv, is_ign) : uv;
                m = std::max(m, std::fabs(v));
            }
        }
        return m;
    }
    for (float v : tbl.values) m = std::max(m, std::fabs(v));
    return m;
}

float MapTableWidget::get_compare_value(size_t r, size_t c, bool& ok) const {
    ok = false;
    if (!cmp_dev_ || table_idx_ >= cmp_dev_->tables.size()) return 0.0f;
    const auto& ct = cmp_dev_->tables[table_idx_];
    if (r < ct.ny && c < ct.nx && r * ct.nx + c < ct.values.size()) {
        ok = true;
        return ct.values[r * ct.nx + c];
    }
    return 0.0f;
}

float MapTableWidget::get_base_value(size_t r, size_t c, bool& ok) const {
    ok = false;
    if (!dev_ || table_idx_ >= dev_->tables.size()) return 0.0f;
    const PvmTable* bt = find_matching_base_table(dev_, dev_->tables[table_idx_]);
    if (!bt) return 0.0f;
    if (r < bt->ny && c < bt->nx && r * bt->nx + c < bt->values.size()) {
        ok = true;
        return bt->values[r * bt->nx + c];
    }
    return 0.0f;
}

int MapTableWidget::find_nearest_index(const std::vector<float>& axis, float target) const {
    if (axis.empty()) return -1;
    int best = 0;
    float best_d = std::fabs(axis[0] - target);
    for (size_t i = 1; i < axis.size(); ++i) {
        float d = std::fabs(axis[i] - target);
        if (d < best_d) {
            best_d = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

void MapTableWidget::begin_edit_cell(int r, int c, const char* initial_text) {
    if (!dev_ || table_idx_ >= dev_->tables.size()) return;
    if (r < 0 || c < 0 || r >= rows() || c >= cols()) return;
    int X = 0, Y = 0, W = 0, H = 0;
    find_cell(CONTEXT_CELL, r, c, X, Y, W, H);
    edit_r_ = r;
    edit_c_ = c;
    edit_input_->resize(X + 1, Y + 1, std::max(24, W - 2), std::max(18, H - 2));
    if (initial_text) {
        edit_input_->value(initial_text);
        edit_input_->insert_position(static_cast<int>(std::strlen(initial_text)));
    } else {
        const auto& tbl = dev_->tables[table_idx_];
        float cur_v = tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)];
        if (show_total_ && !show_diff_) {
            bool ok = false;
            float bv = get_base_value(static_cast<size_t>(r), static_cast<size_t>(c), ok);
            bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            if (ok) cur_v = combine_pc6_base_and_user(bv, cur_v, is_ign);
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", cur_v);
        edit_input_->value(buf);
        edit_input_->insert_position(0, static_cast<int>(std::strlen(buf)));
    }
    edit_input_->show();
    edit_input_->take_focus();
    redraw();
}

void MapTableWidget::commit_edit() {
    if (edit_r_ < 0 || edit_c_ < 0 || !edit_input_->visible()) return;
    const char* txt = edit_input_->value();
    char* endp = nullptr;
    float val = std::strtof(txt, &endp);
    int er = edit_r_, ec = edit_c_;
    edit_r_ = edit_c_ = -1;
    edit_input_->hide();

    if (endp != txt && dev_ && table_idx_ < dev_->tables.size()) {
        if (on_before_mutate) on_before_mutate();
        auto& tbl = dev_->tables[table_idx_];
        if (show_total_ && !show_diff_) {
            // In Total view, typing a target total solves for User Fuel multiplicatively (or additive for Ignition).
            bool ok = false;
            float bv = get_base_value(static_cast<size_t>(er), static_cast<size_t>(ec), ok);
            bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            if (ok) val = uncombine_pc6_target_from_base(val, bv, is_ign);
        }
        val = std::round(clamp_value(val) * 10.0f) / 10.0f;
        tbl.values[static_cast<size_t>(er) * tbl.nx + static_cast<size_t>(ec)] = val;
        if (on_data_changed) on_data_changed();
    }
    take_focus();
    redraw();
}

void MapTableWidget::cancel_edit() {
    if (edit_input_ && edit_input_->visible()) {
        edit_input_->hide();
    }
    edit_r_ = edit_c_ = -1;
}

void MapTableWidget::input_cb(Fl_Widget*, void* data) {
    auto* self = static_cast<MapTableWidget*>(data);
    int next_r = self->edit_r_ + 1;
    int next_c = self->edit_c_;
    self->commit_edit();
    if (next_r < self->rows()) {
        self->set_selection_bounds(next_r, next_c, next_r, next_c);
    }
}

std::string MapTableWidget::selection_to_tsv() const {
    if (!dev_ || table_idx_ >= dev_->tables.size()) return "";
    const auto& tbl = dev_->tables[table_idx_];
    int r1, c1, r2, c2;
    get_selection_bounds(r1, c1, r2, c2);
    std::ostringstream oss;
    for (int r = r1; r <= r2; ++r) {
        for (int c = c1; c <= c2; ++c) {
            if (c > c1) oss << '\t';
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1f", tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)]);
            oss << buf;
        }
        if (r < r2) oss << '\n';
    }
    return oss.str();
}

bool MapTableWidget::paste_tsv(const std::string& tsv) {
    if (!dev_ || table_idx_ >= dev_->tables.size() || tsv.empty()) return false;
    auto& tbl = dev_->tables[table_idx_];
    int r1, c1, r2, c2;
    get_selection_bounds(r1, c1, r2, c2);
    if (on_before_mutate) on_before_mutate();

    std::istringstream iss(tsv);
    std::string line;
    int r = r1;
    bool any = false;
    while (std::getline(iss, line) && r < static_cast<int>(tbl.ny)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream lss(line);
        std::string tok;
        int c = c1;
        while (std::getline(lss, tok, '\t') && c < static_cast<int>(tbl.nx)) {
            char* endp = nullptr;
            float v = std::strtof(tok.c_str(), &endp);
            if (endp != tok.c_str()) {
                tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)] =
                    std::round(clamp_value(v) * 10.0f) / 10.0f;
                any = true;
            }
            ++c;
        }
        ++r;
    }
    if (any) {
        if (on_data_changed) on_data_changed();
        redraw();
    }
    return any;
}

void MapTableWidget::draw_cell(TableContext context, int R, int C, int X, int Y, int W, int H) {
    if (!dev_ || table_idx_ >= dev_->tables.size()) {
        if (context == CONTEXT_CELL || context == CONTEXT_TABLE) {
            fl_draw_box(FL_FLAT_BOX, X, Y, W, H, kBgInput);
        }
        return;
    }

    const auto& tbl = dev_->tables[table_idx_];
    const PvmAxis* x_axis = (tbl.x_axis_index >= 0 && static_cast<size_t>(tbl.x_axis_index) < dev_->axes.size())
                                ? &dev_->axes[tbl.x_axis_index] : nullptr;
    const PvmAxis* y_axis = (tbl.y_axis_index >= 0 && static_cast<size_t>(tbl.y_axis_index) < dev_->axes.size())
                                ? &dev_->axes[tbl.y_axis_index] : nullptr;

    int live_r = -1, live_c = -1;
    if (live_active_) {
        if (y_axis) live_r = find_nearest_index(y_axis->values, live_rpm_);
        if (x_axis) live_c = find_nearest_index(x_axis->values, live_tps_);
    }

    switch (context) {
    case CONTEXT_STARTPAGE:
        fl_font(FL_HELVETICA, 12);
        return;

    case CONTEXT_RC_RESIZE:
        return;

    case CONTEXT_COL_HEADER: {
        fl_push_clip(X, Y, W, H);
        Fl_Color bg = (C == live_c) ? rgb(26, 62, 82) : kBgElevated;
        fl_draw_box(FL_FLAT_BOX, X, Y, W, H, bg);
        fl_color(kBorder);
        fl_rect(X, Y, W, H);
        char buf[32];
        if (x_axis && static_cast<size_t>(C) < x_axis->values.size()) {
            std::snprintf(buf, sizeof(buf), "%.0f%%", x_axis->values[C]);
        } else {
            std::snprintf(buf, sizeof(buf), "C%d", C);
        }
        fl_font(FL_HELVETICA_BOLD, 11);
        fl_color(C == live_c ? kAccentCyan : kTextPrimary);
        fl_draw(buf, X, Y, W, H, FL_ALIGN_CENTER);
        fl_pop_clip();
        return;
    }

    case CONTEXT_ROW_HEADER: {
        fl_push_clip(X, Y, W, H);
        Fl_Color bg = (R == live_r) ? rgb(26, 62, 82) : kBgElevated;
        fl_draw_box(FL_FLAT_BOX, X, Y, W, H, bg);
        fl_color(kBorder);
        fl_rect(X, Y, W, H);
        char buf[32];
        if (y_axis && static_cast<size_t>(R) < y_axis->values.size()) {
            std::snprintf(buf, sizeof(buf), "%.0f", y_axis->values[R]);
        } else {
            std::snprintf(buf, sizeof(buf), "R%d", R);
        }
        fl_font(FL_COURIER_BOLD, 11);
        fl_color(R == live_r ? kAccentCyan : kTextMuted);
        fl_draw(buf, X + 2, Y, W - 6, H, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
        fl_pop_clip();
        return;
    }

    case CONTEXT_CELL: {
        if (R == edit_r_ && C == edit_c_ && edit_input_->visible()) {
            return;
        }
        fl_push_clip(X, Y, W, H);
        size_t idx = static_cast<size_t>(R) * tbl.nx + static_cast<size_t>(C);
        float val = idx < tbl.values.size() ? tbl.values[idx] : 0.0f;
        float disp = val;
        bool using_diff = false;
        if (show_diff_ && cmp_dev_) {
            bool ok = false;
            float base = get_compare_value(static_cast<size_t>(R), static_cast<size_t>(C), ok);
            if (ok) {
                disp = val - base;
                using_diff = true;
            }
        } else if (show_total_) {
            bool ok = false;
            float base = get_base_value(static_cast<size_t>(R), static_cast<size_t>(C), ok);
            bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            if (ok) {
                disp = combine_pc6_base_and_user(base, val, is_ign);
            }
        }

        int rr = 34, gg = 40, bb = 53;
        heatmap_rgb(disp, table_max_abs(), using_diff, rr, gg, bb);

        int r1, c1, r2, c2;
        get_selection_bounds(r1, c1, r2, c2);
        bool selected = (R >= r1 && R <= r2 && C >= c1 && C <= c2);

        if (selected) {
            rr = std::min(255, rr + 24);
            gg = std::min(255, gg + 32);
            bb = std::min(255, bb + 56);
        }

        fl_color(rgb(rr, gg, bb));
        fl_rectf(X, Y, W, H);

        // Subtle grid line
        fl_color(rgb(20, 24, 32));
        fl_rect(X, Y, W, H);

        // Selection frame
        if (selected) {
            fl_color(kAccentBlue);
            if (R == r1) fl_xyline(X, Y, X + W - 1);
            if (R == r2) fl_xyline(X, Y + H - 1, X + W - 1);
            if (C == c1) fl_yxline(X, Y, Y + H - 1);
            if (C == c2) fl_yxline(X + W - 1, Y, Y + H - 1);
            if (R == anchor_r_ && C == anchor_c_) {
                fl_color(kTextPrimary);
                fl_rect(X + 1, Y + 1, W - 2, H - 2);
            }
        }

        // Live operating point highlight
        if (R == live_r && C == live_c) {
            fl_color(kAccentCyan);
            fl_rect(X + 1, Y + 1, W - 2, H - 2);
            fl_rect(X + 2, Y + 2, W - 4, H - 4);
            fl_color(kAccentAmber);
            fl_pie(X + W - 9, Y + 3, 6, 6, 0, 360);
        }

        char buf[32];
        if (using_diff) {
            if (std::fabs(disp) < 0.05f) std::snprintf(buf, sizeof(buf), "0");
            else std::snprintf(buf, sizeof(buf), "%+.1f", disp);
        } else if (std::fabs(disp - std::round(disp)) < 0.05f) {
            int iv = static_cast<int>(std::round(disp));
            if (iv == 0) std::snprintf(buf, sizeof(buf), "0");
            else std::snprintf(buf, sizeof(buf), "%+d", iv);
        } else {
            std::snprintf(buf, sizeof(buf), "%+.1f", disp);
        }

        fl_font(selected || (R == live_r && C == live_c) ? FL_COURIER_BOLD : FL_COURIER, 12);
        fl_color(contrast_text_for_rgb(rr, gg, bb));
        fl_draw(buf, X, Y, W, H, FL_ALIGN_CENTER);
        fl_pop_clip();
        return;
    }

    default:
        return;
    }
}

int MapTableWidget::handle(int event) {
    if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE) {
        if (edit_input_->visible()) {
            // Check if click is inside edit_input_
            if (Fl::event_inside(edit_input_)) {
                return Fl_Table::handle(event);
            }
            commit_edit();
        }
        int R = 0, C = 0;
        ResizeFlag rf;
        TableContext ctx = cursor2rowcol(R, C, rf);
        if (ctx == CONTEXT_CELL && R >= 0 && C >= 0 && R < rows() && C < cols()) {
            take_focus();
            if (Fl::event_clicks() > 0) {
                set_selection_bounds(R, C, R, C);
                begin_edit_cell(R, C);
                return 1;
            }
            if (Fl::event_state() & FL_SHIFT) {
                sel_r2_ = R;
                sel_c2_ = C;
            } else {
                sel_r1_ = sel_r2_ = anchor_r_ = R;
                sel_c1_ = sel_c2_ = anchor_c_ = C;
            }
            dragging_ = true;
            redraw();
            if (on_selection_changed) on_selection_changed();
            return 1;
        }
    }

    if (event == FL_DRAG && dragging_) {
        int R = 0, C = 0;
        ResizeFlag rf;
        TableContext ctx = cursor2rowcol(R, C, rf);
        if (ctx == CONTEXT_CELL && R >= 0 && C >= 0 && R < rows() && C < cols()) {
            if (sel_r2_ != R || sel_c2_ != C) {
                sel_r2_ = R;
                sel_c2_ = C;
                redraw();
                if (on_selection_changed) on_selection_changed();
            }
        }
        return 1;
    }

    if (event == FL_RELEASE && dragging_) {
        dragging_ = false;
        return 1;
    }

    if (event == FL_KEYDOWN) {
        int key = Fl::event_key();
        bool ctrl = (Fl::event_state() & FL_CTRL) != 0;

        if (edit_input_->visible()) {
            if (key == FL_Escape) {
                cancel_edit();
                take_focus();
                redraw();
                return 1;
            }
            return Fl_Table::handle(event);
        }

        if (ctrl && (key == 'z' || key == 'Z')) {
            if (on_undo) on_undo();
            return 1;
        }
        if (ctrl && (key == 'y' || key == 'Y')) {
            if (on_redo) on_redo();
            return 1;
        }
        if (ctrl && (key == 'c' || key == 'C')) {
            std::string tsv = selection_to_tsv();
            Fl::copy(tsv.c_str(), static_cast<int>(tsv.size()), 1);
            return 1;
        }
        if (ctrl && (key == 'v' || key == 'V')) {
            Fl::paste(*this, 1);
            return 1;
        }

        bool shift = (Fl::event_state() & FL_SHIFT) != 0;
        int dr = 0, dc = 0;
        if (key == FL_Up) dr = -1;
        else if (key == FL_Down) dr = 1;
        else if (key == FL_Left) dc = -1;
        else if (key == FL_Right) dc = 1;
        if (dr != 0 || dc != 0) {
            if (shift) {
                sel_r2_ = std::max(0, std::min(rows() - 1, sel_r2_ + dr));
                sel_c2_ = std::max(0, std::min(cols() - 1, sel_c2_ + dc));
            } else {
                int nr = std::max(0, std::min(rows() - 1, anchor_r_ + dr));
                int nc = std::max(0, std::min(cols() - 1, anchor_c_ + dc));
                sel_r1_ = sel_r2_ = anchor_r_ = nr;
                sel_c1_ = sel_c2_ = anchor_c_ = nc;
            }
            redraw();
            if (on_selection_changed) on_selection_changed();
            return 1;
        }

        if (key == FL_Enter || key == FL_KP_Enter) {
            begin_edit_cell(anchor_r_, anchor_c_);
            return 1;
        }

        const char* txt = Fl::event_text();
        if (txt && txt[0] && ((txt[0] >= '0' && txt[0] <= '9') || txt[0] == '-' || txt[0] == '.' || txt[0] == '+')) {
            char init[2] = {txt[0], '\0'};
            begin_edit_cell(anchor_r_, anchor_c_, init);
            return 1;
        }
    }

    if (event == FL_PASTE) {
        const char* txt = Fl::event_text();
        if (txt) paste_tsv(txt);
        return 1;
    }

    return Fl_Table::handle(event);
}

// ============================================================================
// Surface3DWidget (Pure vector 3D shaded mesh — zero OpenGL dependency)
// ============================================================================

Surface3DWidget::Surface3DWidget(int X, int Y, int W, int H, const char* L)
    : Fl_Widget(X, Y, W, H, L) {
    box(FL_BORDER_BOX);
}

void Surface3DWidget::set_map_data(const PvmDeviceMap* dev, size_t table_idx) {
    dev_ = dev;
    table_idx_ = table_idx;
    redraw();
}

void Surface3DWidget::set_compare_map(const PvmDeviceMap* cmp, bool show_diff) {
    cmp_dev_ = cmp;
    show_diff_ = show_diff;
    redraw();
}

void Surface3DWidget::set_show_total(bool show_total) {
    show_total_ = show_total;
    redraw();
}

void Surface3DWidget::set_live_point(bool active, float rpm, float tps, float value) {
    bool changed = (live_active_ != active) ||
                   (std::fabs(live_rpm_ - rpm) > 15.0f) ||
                   (std::fabs(live_tps_ - tps) > 0.3f);
    live_active_ = active;
    live_rpm_ = rpm;
    live_tps_ = tps;
    live_val_ = value;
    if (changed) redraw();
}

void Surface3DWidget::reset_view() {
    yaw_deg_ = -42.0f;
    pitch_deg_ = 28.0f;
    zoom_ = 1.0f;
    redraw();
}

float Surface3DWidget::sample_value(size_t r, size_t c) const {
    if (!dev_ || table_idx_ >= dev_->tables.size()) return 0.0f;
    const auto& tbl = dev_->tables[table_idx_];
    float v = tbl.values[r * tbl.nx + c];
    if (show_diff_ && cmp_dev_ && table_idx_ < cmp_dev_->tables.size()) {
        const auto& ct = cmp_dev_->tables[table_idx_];
        if (r < ct.ny && c < ct.nx) {
            v -= ct.values[r * ct.nx + c];
        }
    } else if (show_total_) {
        const PvmTable* bt = find_matching_base_table(dev_, tbl);
        if (bt && r < bt->ny && c < bt->nx && r * bt->nx + c < bt->values.size()) {
            bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            v = combine_pc6_base_and_user(bt->values[r * bt->nx + c], v, is_ign);
        }
    }
    return v;
}

Surface3DWidget::ScreenPt Surface3DWidget::project(float nx, float ny, float nz,
                                                   float cx, float cy, float scale) const {
    // nx, ny in [-1, 1], nz in [-0.55, 0.55]
    float yaw = yaw_deg_ * kPi / 180.0f;
    float pitch = pitch_deg_ * kPi / 180.0f;

    float cyaw = std::cos(yaw), syaw = std::sin(yaw);
    float cp = std::cos(pitch), sp = std::sin(pitch);

    float x1 = nx * cyaw - ny * syaw;
    float y1 = nx * syaw + ny * cyaw;
    float z1 = nz;

    float y2 = y1 * cp - z1 * sp;
    float z2 = y1 * sp + z1 * cp;

    float cam = 3.4f;
    float persp = cam / std::max(0.8f, cam + y2);
    ScreenPt p;
    p.sx = cx + x1 * scale * zoom_ * persp;
    p.sy = cy - z2 * scale * zoom_ * persp;
    p.depth = y2;
    return p;
}

void Surface3DWidget::draw() {
    fl_push_clip(x(), y(), w(), h());

    // Deep dark canvas background
    fl_color(kBgInput);
    fl_rectf(x(), y(), w(), h());
    fl_color(kBorder);
    fl_rect(x(), y(), w(), h());

    // Header bar
    fl_color(kBgElevated);
    fl_rectf(x() + 1, y() + 1, w() - 2, 26);
    fl_color(kBorder);
    fl_xyline(x() + 1, y() + 26, x() + w() - 2);

    fl_font(FL_HELVETICA_BOLD, 12);
    fl_color(kTextPrimary);
    std::string title = "3D Surface Plot";
    if (dev_ && table_idx_ < dev_->tables.size()) {
        title += " - " + dev_->tables[table_idx_].display_name();
        if (show_diff_ && cmp_dev_) title += " (DIFF)";
        else if (show_total_ && find_matching_base_table(dev_, dev_->tables[table_idx_])) {
            bool is_ign = (dev_->tables[table_idx_].table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            title += is_ign ? " [TOTAL: Base + User]" : " [TOTAL: (1+Base)*(1+User)-1]";
        }
    }
    fl_draw(title.c_str(), x() + 10, y() + 1, w() - 160, 26, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    fl_font(FL_HELVETICA, 10);
    fl_color(kTextMuted);
    fl_draw("Drag: Rotate  Wheel: Zoom  Dbl-Click: Reset",
            x() + 10, y() + 1, w() - 18, 26, FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);

    if (!dev_ || table_idx_ >= dev_->tables.size()) {
        fl_font(FL_HELVETICA, 13);
        fl_color(kTextMuted);
        fl_draw("No table loaded", x(), y() + 26, w(), h() - 26, FL_ALIGN_CENTER);
        fl_pop_clip();
        return;
    }

    const auto& tbl = dev_->tables[table_idx_];
    if (tbl.nx < 2 || tbl.ny < 2) {
        fl_font(FL_HELVETICA, 13);
        fl_color(kTextMuted);
        fl_draw("3D view requires a 2D table", x(), y() + 26, w(), h() - 26, FL_ALIGN_CENTER);
        fl_pop_clip();
        return;
    }

    float max_abs = show_diff_ ? 10.0f : 15.0f;
    for (size_t r = 0; r < tbl.ny; ++r) {
        for (size_t c = 0; c < tbl.nx; ++c) {
            max_abs = std::max(max_abs, std::fabs(sample_value(r, c)));
        }
    }

    float cx = x() + w() * 0.50f;
    float cy = y() + 26 + (h() - 56) * 0.52f;
    float scale = std::min(w() * 0.34f, (h() - 56) * 0.44f);

    // Draw reference floor grid (z = -0.45) and bounding box edges
    float z_base = -0.45f;
    float z_top = 0.48f;
    fl_color(rgb(34, 42, 56));
    for (int i = 0; i <= 4; ++i) {
        float t = -1.0f + 2.0f * (i / 4.0f);
        auto a = project(t, -1.0f, z_base, cx, cy, scale);
        auto b = project(t,  1.0f, z_base, cx, cy, scale);
        fl_line(static_cast<int>(a.sx), static_cast<int>(a.sy),
                static_cast<int>(b.sx), static_cast<int>(b.sy));
        auto c = project(-1.0f, t, z_base, cx, cy, scale);
        auto d = project( 1.0f, t, z_base, cx, cy, scale);
        fl_line(static_cast<int>(c.sx), static_cast<int>(c.sy),
                static_cast<int>(d.sx), static_cast<int>(d.sy));
    }

    // Zero plane reference outline
    fl_color(rgb(48, 58, 76));
    {
        auto p0 = project(-1, -1, 0, cx, cy, scale);
        auto p1 = project( 1, -1, 0, cx, cy, scale);
        auto p2 = project( 1,  1, 0, cx, cy, scale);
        auto p3 = project(-1,  1, 0, cx, cy, scale);
        fl_line(int(p0.sx), int(p0.sy), int(p1.sx), int(p1.sy));
        fl_line(int(p1.sx), int(p1.sy), int(p2.sx), int(p2.sy));
        fl_line(int(p2.sx), int(p2.sy), int(p3.sx), int(p3.sy));
        fl_line(int(p3.sx), int(p3.sy), int(p0.sx), int(p0.sy));
    }

    // Vertical Z axis at corner (-1, -1)
    {
        auto zb = project(-1, -1, z_base, cx, cy, scale);
        auto zt = project(-1, -1, z_top, cx, cy, scale);
        fl_color(kBorderLight);
        fl_line(int(zb.sx), int(zb.sy), int(zt.sx), int(zt.sy));
        fl_font(FL_COURIER, 10);
        fl_color(kTextMuted);
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "+%.0f", max_abs);
        fl_draw(lbl, int(zt.sx) - 26, int(zt.sy) + 4);
        std::snprintf(lbl, sizeof(lbl), "-%.0f", max_abs);
        fl_draw(lbl, int(zb.sx) - 26, int(zb.sy) + 4);
    }

    // Build and painter-sort all surface quads
    struct Quad {
        ScreenPt p[4];
        float depth;
        float avg_val;
    };

    // Subsample RPM axis slightly only if huge (keeps >25fps smooth drag)
    size_t step_r = tbl.ny > 36 ? 2 : 1;
    std::vector<Quad> quads;
    quads.reserve((tbl.ny / step_r) * tbl.nx);

    auto z_of = [&](float v) -> float {
        return std::max(-0.45f, std::min(0.48f, (v / max_abs) * 0.45f));
    };

    for (size_t r = 0; r + step_r < tbl.ny; r += step_r) {
        size_t r2 = std::min(tbl.ny - 1, r + step_r);
        float ny0 = -1.0f + 2.0f * (static_cast<float>(r)  / static_cast<float>(tbl.ny - 1));
        float ny1 = -1.0f + 2.0f * (static_cast<float>(r2) / static_cast<float>(tbl.ny - 1));
        for (size_t c = 0; c + 1 < tbl.nx; ++c) {
            float nx0 = -1.0f + 2.0f * (static_cast<float>(c)     / static_cast<float>(tbl.nx - 1));
            float nx1 = -1.0f + 2.0f * (static_cast<float>(c + 1) / static_cast<float>(tbl.nx - 1));
            float v00 = sample_value(r,  c);
            float v10 = sample_value(r,  c + 1);
            float v11 = sample_value(r2, c + 1);
            float v01 = sample_value(r2, c);

            Quad q;
            q.p[0] = project(nx0, ny0, z_of(v00), cx, cy, scale);
            q.p[1] = project(nx1, ny0, z_of(v10), cx, cy, scale);
            q.p[2] = project(nx1, ny1, z_of(v11), cx, cy, scale);
            q.p[3] = project(nx0, ny1, z_of(v01), cx, cy, scale);
            q.depth = 0.25f * (q.p[0].depth + q.p[1].depth + q.p[2].depth + q.p[3].depth);
            q.avg_val = 0.25f * (v00 + v10 + v11 + v01);
            quads.push_back(q);
        }
    }

    // Painter's algorithm: farthest (largest depth) first
    std::sort(quads.begin(), quads.end(), [](const Quad& a, const Quad& b) {
        return a.depth > b.depth;
    });

    for (const auto& q : quads) {
        int rr, gg, bb;
        heatmap_rgb(q.avg_val, max_abs, show_diff_ && cmp_dev_ != nullptr, rr, gg, bb);
        fl_color(rgb(rr, gg, bb));
        fl_polygon(int(q.p[0].sx), int(q.p[0].sy),
                   int(q.p[1].sx), int(q.p[1].sy),
                   int(q.p[2].sx), int(q.p[2].sy),
                   int(q.p[3].sx), int(q.p[3].sy));

        fl_color(rgb(18, 22, 30));
        fl_loop(int(q.p[0].sx), int(q.p[0].sy),
                int(q.p[1].sx), int(q.p[1].sy),
                int(q.p[2].sx), int(q.p[2].sy),
                int(q.p[3].sx), int(q.p[3].sy));
    }

    // Axis captions
    fl_font(FL_HELVETICA_BOLD, 11);
    fl_color(kAccentCyan);
    auto lbl_tps = project(0.0f, -1.16f, z_base, cx, cy, scale);
    fl_draw("TPS %  -->", int(lbl_tps.sx) - 34, int(lbl_tps.sy) + 6);

    fl_color(kAccentAmber);
    auto lbl_rpm = project(1.18f, 0.0f, z_base, cx, cy, scale);
    fl_draw("RPM -->", int(lbl_rpm.sx) - 24, int(lbl_rpm.sy) + 6);

    // Live operating point pin on 3D surface
    if (live_active_) {
        const PvmAxis* x_axis = (tbl.x_axis_index >= 0 && static_cast<size_t>(tbl.x_axis_index) < dev_->axes.size())
                                    ? &dev_->axes[tbl.x_axis_index] : nullptr;
        const PvmAxis* y_axis = (tbl.y_axis_index >= 0 && static_cast<size_t>(tbl.y_axis_index) < dev_->axes.size())
                                    ? &dev_->axes[tbl.y_axis_index] : nullptr;
        if (x_axis && y_axis && x_axis->values.size() >= 2 && y_axis->values.size() >= 2) {
            float tx = (live_tps_ - x_axis->values.front()) /
                       std::max(1.0f, x_axis->values.back() - x_axis->values.front());
            float ty = (live_rpm_ - y_axis->values.front()) /
                       std::max(1.0f, y_axis->values.back() - y_axis->values.front());
            tx = std::max(0.0f, std::min(1.0f, tx));
            ty = std::max(0.0f, std::min(1.0f, ty));
            float nx = -1.0f + 2.0f * tx;
            float ny = -1.0f + 2.0f * ty;
            float nz = z_of(live_val_);

            auto floor_pt = project(nx, ny, z_base, cx, cy, scale);
            auto surf_pt  = project(nx, ny, nz, cx, cy, scale);

            fl_color(kAccentCyan);
            fl_line_style(FL_DASH, 2);
            fl_line(int(floor_pt.sx), int(floor_pt.sy), int(surf_pt.sx), int(surf_pt.sy));
            fl_line_style(0);

            fl_color(kAccentCyan);
            fl_pie(int(surf_pt.sx) - 7, int(surf_pt.sy) - 7, 14, 14, 0, 360);
            fl_color(kAccentAmber);
            fl_pie(int(surf_pt.sx) - 4, int(surf_pt.sy) - 4, 8, 8, 0, 360);

            char badge[64];
            std::snprintf(badge, sizeof(badge), "%.0f RPM | %.0f%% TPS | %+.1f",
                          live_rpm_, live_tps_, live_val_);
            fl_font(FL_COURIER_BOLD, 11);
            int bw = 0, bh = 0;
            fl_measure(badge, bw, bh);
            int bx = std::min(x() + w() - bw - 14, std::max(x() + 6, int(surf_pt.sx) + 10));
            int by = std::max(y() + 32, int(surf_pt.sy) - 22);
            fl_color(rgb(16, 22, 32));
            fl_rectf(bx - 4, by - 2, bw + 8, bh + 4);
            fl_color(kAccentCyan);
            fl_rect(bx - 4, by - 2, bw + 8, bh + 4);
            fl_color(kTextPrimary);
            fl_draw(badge, bx, by + bh - 3);
        }
    }

    // Bottom color scale legend
    int lx = x() + 14;
    int ly = y() + h() - 22;
    int lw = std::min(220, w() - 28);
    for (int i = 0; i < lw; ++i) {
        float v = -max_abs + 2.0f * max_abs * (static_cast<float>(i) / static_cast<float>(std::max(1, lw - 1)));
        fl_color(heatmap_color(v, max_abs, show_diff_ && cmp_dev_ != nullptr));
        fl_yxline(lx + i, ly, ly + 8);
    }
    fl_color(kBorder);
    fl_rect(lx, ly, lw, 9);
    fl_font(FL_COURIER, 10);
    fl_color(kTextMuted);
    char leg[64];
    std::snprintf(leg, sizeof(leg), "-%.0f  ..  0  ..  +%.0f", max_abs, max_abs);
    fl_draw(leg, lx + lw + 10, ly + 8);

    fl_pop_clip();
}

int Surface3DWidget::handle(int event) {
    if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE) {
        if (Fl::event_clicks() > 0) {
            reset_view();
            return 1;
        }
        dragging_ = true;
        last_x_ = Fl::event_x();
        last_y_ = Fl::event_y();
        return 1;
    }
    if (event == FL_DRAG && dragging_) {
        int dx = Fl::event_x() - last_x_;
        int dy = Fl::event_y() - last_y_;
        last_x_ = Fl::event_x();
        last_y_ = Fl::event_y();
        yaw_deg_ += dx * 0.65f;
        pitch_deg_ = std::max(5.0f, std::min(82.0f, pitch_deg_ + dy * 0.55f));
        redraw();
        return 1;
    }
    if (event == FL_RELEASE && dragging_) {
        dragging_ = false;
        return 1;
    }
    if (event == FL_MOUSEWHEEL) {
        zoom_ = std::max(0.55f, std::min(2.2f, zoom_ - Fl::event_dy() * 0.1f));
        redraw();
        return 1;
    }
    return Fl_Widget::handle(event);
}

} // namespace openpc6::ui
