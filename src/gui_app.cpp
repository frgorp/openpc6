#include "gui_app.hpp"
#include "firmware_inspector.hpp"
#include "gui_theme.hpp"
#include "hid_transport.hpp"
#include "map_widgets.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "telemetry_widgets.hpp"
#include "usbv3.hpp"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Tile.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace openpc6 {

using namespace openpc6::ui;

namespace {

static void style_button(Fl_Button* b, Fl_Color bg = kBgElevated, Fl_Color fg = kTextPrimary) {
    b->box(FL_ROUND_UP_BOX);
    b->down_box(FL_ROUND_DOWN_BOX);
    b->color(bg);
    b->labelcolor(fg);
    b->labelfont(FL_HELVETICA_BOLD);
    b->labelsize(11);
}

static void style_input(Fl_Input* inp) {
    inp->box(FL_BORDER_BOX);
    inp->color(kBgInput);
    inp->textcolor(kTextPrimary);
    inp->cursor_color(kAccentCyan);
    inp->textfont(FL_COURIER);
    inp->textsize(12);
    inp->labelcolor(kTextMuted);
    inp->labelsize(11);
}

static void style_choice(Fl_Choice* ch) {
    ch->box(FL_BORDER_BOX);
    ch->color(kBgInput);
    ch->textcolor(kTextPrimary);
    ch->textfont(FL_HELVETICA);
    ch->textsize(11);
    ch->labelcolor(kTextMuted);
    ch->labelsize(11);
}

// Add a literal menu item to an Fl_Choice without FLTK parsing '/', '|', '_', or '\\' as
// submenus/dividers (which would otherwise shift item indices!). Escapes '&' -> '&&' for display.
static int add_choice_literal(Fl_Choice* ch, const std::string& label) {
    std::string placeholder = "item" + std::to_string(ch->size());
    int idx = ch->add(placeholder.c_str());
    std::string safe;
    safe.reserve(label.size() + 4);
    for (char c : label) {
        if (c == '&') safe += "&&";
        else safe += c;
    }
    ch->replace(idx, safe.c_str());
    return idx;
}

static std::string cmd_name(uint16_t cmd) {
    switch (cmd) {
    case 0x0003: return "ReadFram";
    case 0x0004: return "WriteFram";
    case 0x0005: return "GetChannels";
    case 0x0006: return "ReadFlash";
    case 0x00E8: return "GetErrors";
    case 0x00EA: return "GetBootInfo";
    case 0x00EB: return "GetFwInfo";
    case 0x5000: return "UpdateDev";
    case 0x5001: return "ClearErrors";
    case 0x5002: return "EnterEdit";
    case 0x5003: return "ExitEdit";
    default: {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "0x%04X", cmd);
        return buf;
    }
    }
}

class StudioWindow : public Fl_Double_Window {
public:
    explicit StudioWindow(const GuiLaunchOptions& opts)
        : Fl_Double_Window(opts.width, opts.height, "OpenPC6 Studio - Power Commander 6 / V Tuning Suite (FLTK 1.4)") {
        color(kBgWindow);
        size_range(960, 640);

        current_map_ = load_local_default_or_starter();
        if (!opts.initial_map_path.empty()) {
            PvmFile loaded;
            std::string err;
            if (load_pvm_file(opts.initial_map_path, loaded, err) && !loaded.devices.empty()) {
                current_map_ = std::move(loaded);
                current_file_path_ = opts.initial_map_path;
            }
        }

        build_ui();
        end();
        resizable(tabs_);

        refresh_devices();
        sync_map_views();

        if (opts.auto_sim) {
            device_choice_->value(0); // Simulator is always entry 0
            connect_selected_device();
        }

        // Select initial tab if requested
        if (opts.initial_tab >= 0 && opts.initial_tab < 5) {
            Fl_Widget* tab_widgets[5] = {tab_map_, tab_telemetry_, tab_device_, tab_debug_, tab_firmware_};
            tabs_->value(tab_widgets[opts.initial_tab]);
            if (opts.initial_tab == 4 && connected_ && !tab_firmware_->has_image()) {
                read_live_flash_for_inspector();
            }
        }

        Fl::add_timeout(0.10, poll_timer_cb, this);
    }

    ~StudioWindow() override {
        Fl::remove_timeout(poll_timer_cb, this);
        stop_csv_log();
        disconnect_device();
    }

private:
    // ---- Core State ----
    std::vector<HidDeviceInfo> devices_;
    std::unique_ptr<UsbV3Session> session_;
    std::unique_ptr<Pc6Client> client_;
    DeviceSummary summary_;
    bool connected_ = false;
    bool modified_ = false;

    PvmFile current_map_;
    std::string current_file_path_;
    size_t current_table_idx_ = 0;

    PvmFile compare_map_;
    bool has_compare_map_ = false;
    bool show_diff_ = false;
    bool show_total_ = false;
    bool enforce_limits_ = false;

    struct TableSnapshot {
        std::vector<PvmTable> tables;
        std::vector<PvmAxis> axes;
    };
    std::vector<TableSnapshot> undo_stack_;
    std::vector<TableSnapshot> redo_stack_;

    LiveTelemetry last_telem_{};
    bool telem_paused_ = false;
    std::ofstream csv_log_;
    bool csv_logging_ = false;
    uint64_t csv_samples_ = 0;

    // ---- Top Bar Widgets ----
    Fl_Choice* device_choice_ = nullptr;
    Fl_Button* btn_connect_ = nullptr;
    Fl_Box* status_pill_ = nullptr;

    // ---- Tabs ----
    Fl_Tabs* tabs_ = nullptr;
    Fl_Group* tab_map_ = nullptr;
    Fl_Group* tab_telemetry_ = nullptr;
    Fl_Group* tab_device_ = nullptr;
    Fl_Group* tab_debug_ = nullptr;
    FirmwareInspectorPanel* tab_firmware_ = nullptr;

    // ---- Map Editor Widgets ----
    Fl_Choice* table_choice_ = nullptr;
    Fl_Input* edit_val_input_ = nullptr;
    Fl_Check_Button* chk_diff_ = nullptr;
    Fl_Check_Button* chk_total_ = nullptr;
    Fl_Check_Button* chk_limits_ = nullptr;
    Fl_Input* notes_input_ = nullptr;
    MapTableWidget* map_table_ = nullptr;
    Surface3DWidget* surface_3d_ = nullptr;

    // ---- Telemetry Widgets ----
    GaugeCardWidget* g_rpm_ = nullptr;
    GaugeCardWidget* g_tps_ = nullptr;
    GaugeCardWidget* g_fuel_ = nullptr;
    GaugeCardWidget* g_afr_ = nullptr;
    GaugeCardWidget* g_duty_ = nullptr;
    GaugeCardWidget* g_gear_ = nullptr;
    GaugeCardWidget* g_temp_ = nullptr;
    GaugeCardWidget* g_batt_ = nullptr;
    Fl_Button* btn_pause_telem_ = nullptr;
    Fl_Button* btn_csv_log_ = nullptr;
    Fl_Box* lbl_telem_count_ = nullptr;
    StripChartWidget* strip_chart_ = nullptr;

    // ---- Device & Features Widgets ----
    Fl_Text_Buffer* hw_info_buf_ = nullptr;
    Fl_Text_Display* hw_info_disp_ = nullptr;

    Fl_Box* lbl_tps_live_ = nullptr;
    Fl_Input* inp_tps_min_ = nullptr;
    Fl_Input* inp_tps_max_ = nullptr;

    Fl_Check_Button* chk_ap_en_ = nullptr;
    Fl_Input* inp_ap_roc_ = nullptr;
    Fl_Input* inp_ap_fuel_ = nullptr;
    Fl_Input* inp_ap_dur_ = nullptr;

    Fl_Choice* ch_qs_mode_ = nullptr;
    Fl_Input* inp_qs_rpm_ = nullptr;
    Fl_Input* inp_qs_filt_ = nullptr;
    Fl_Input* inp_qs_kill_[5]{};

    Fl_Choice* ch_lc_arm_ = nullptr;
    Fl_Input* inp_lc_rpm_ = nullptr;
    Fl_Input* inp_lc_timer_ = nullptr;
    Fl_Input* inp_lc_mappos_ = nullptr;

    // ---- Debug Widgets ----
    Fl_Text_Buffer* wire_buf_ = nullptr;
    Fl_Text_Display* wire_disp_ = nullptr;
    Fl_Input* inp_mem_addr_ = nullptr;
    Fl_Input* inp_mem_len_ = nullptr;
    Fl_Text_Buffer* mem_buf_ = nullptr;
    Fl_Text_Display* mem_disp_ = nullptr;

    // ---- Bottom Status Bar ----
    Fl_Box* status_left_ = nullptr;
    Fl_Box* status_right_ = nullptr;

    // ========================================================================
    // UI Construction
    // ========================================================================

    void build_ui() {
        const int W = w();
        const int H = h();

        // ---- Top Header / Action Bar (y = 0..46) ----
        auto* top = new Fl_Group(0, 0, W, 46);
        top->box(FL_FLAT_BOX);
        top->color(kBgSurface);

        auto* brand = new Fl_Box(10, 8, 128, 30, "OpenPC6");
        brand->box(FL_ROUND_UP_BOX);
        brand->color(kAccentBlue);
        brand->labelcolor(kTextPrimary);
        brand->labelfont(FL_HELVETICA_BOLD);
        brand->labelsize(14);

        device_choice_ = new Fl_Choice(146, 10, 238, 26);
        style_choice(device_choice_);

        auto* btn_refresh = new Fl_Button(390, 10, 62, 26, "Refresh");
        style_button(btn_refresh);
        btn_refresh->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->refresh_devices(); }, this);

        btn_connect_ = new Fl_Button(458, 10, 82, 26, "Connect");
        style_button(btn_connect_, kAccentGreen, rgb(12, 20, 14));
        btn_connect_->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->toggle_connect(); }, this);

        auto* btn_read = new Fl_Button(548, 10, 74, 26, "Read PC6");
        style_button(btn_read, rgb(35, 58, 92));
        btn_read->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->read_map_from_device(); }, this);

        auto* btn_write = new Fl_Button(626, 10, 76, 26, "Write PC6");
        style_button(btn_write, rgb(146, 64, 14));
        btn_write->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->write_map_to_device(); }, this);

        auto* btn_open = new Fl_Button(710, 10, 68, 26, "Open...");
        style_button(btn_open);
        btn_open->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->open_map_dialog(); }, this);

        auto* btn_save = new Fl_Button(782, 10, 68, 26, "Save...");
        style_button(btn_save);
        btn_save->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->save_map_dialog(); }, this);

        auto* btn_fz6 = new Fl_Button(854, 10, 88, 26, "Base Map");
        style_button(btn_fz6, rgb(30, 74, 52));
        btn_fz6->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->open_base_map_dialog(); }, this);

        status_pill_ = new Fl_Box(950, 10, W - 960, 26, "DISCONNECTED (Offline FZ6 Map)");
        status_pill_->box(FL_BORDER_BOX);
        status_pill_->color(kBgInput);
        status_pill_->labelcolor(kTextMuted);
        status_pill_->labelfont(FL_COURIER_BOLD);
        status_pill_->labelsize(11);
        status_pill_->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);

        top->resizable(status_pill_);
        top->end();

        // Divider line
        auto* div1 = new Fl_Box(0, 46, W, 1);
        div1->box(FL_FLAT_BOX);
        div1->color(kBorder);

        // ---- Main Tabs (y = 52 .. H - 28) ----
        const int tab_y = 52;
        const int tab_h = H - 80;
        tabs_ = new Fl_Tabs(8, tab_y, W - 16, tab_h);
        tabs_->box(FL_BORDER_BOX);
        tabs_->color(kBgSurface);
        tabs_->selection_color(kAccentBlue);
        tabs_->labelcolor(kTextPrimary);
        tabs_->labelfont(FL_HELVETICA_BOLD);
        tabs_->labelsize(12);
        tabs_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            if (self->tabs_->value() == self->tab_debug_) {
                self->refresh_wire_log();
            } else if (self->tabs_->value() == self->tab_firmware_) {
                if (self->connected_ && !self->tab_firmware_->has_image() &&
                    self->session_ && self->session_->is_simulator()) {
                    self->read_live_flash_for_inspector();
                }
            }
        }, this);

        build_map_tab(8, tab_y + 28, W - 16, tab_h - 28);
        build_telemetry_tab(8, tab_y + 28, W - 16, tab_h - 28);
        build_device_tab(8, tab_y + 28, W - 16, tab_h - 28);
        build_debug_tab(8, tab_y + 28, W - 16, tab_h - 28);

        tab_firmware_ = new FirmwareInspectorPanel(8, tab_y + 28, W - 16, tab_h - 28, "  Firmware Inspector  ");
        tab_firmware_->on_read_live_flash = [this] { read_live_flash_for_inspector(); };

        tabs_->end();

        // ---- Bottom Status Bar (y = H - 26 .. H) ----
        auto* bot = new Fl_Group(0, H - 26, W, 26);
        bot->box(FL_FLAT_BOX);
        bot->color(kBgSurface);

        status_left_ = new Fl_Box(10, H - 25, W - 430, 24, "Ready. Double-click or type in any cell to edit.");
        status_left_->labelcolor(kTextMuted);
        status_left_->labelfont(FL_HELVETICA);
        status_left_->labelsize(11);
        status_left_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        status_right_ = new Fl_Box(W - 416, H - 25, 406, 24, "Offline | Connect PC6 or Simulator for live trace");
        status_right_->labelcolor(kAccentCyan);
        status_right_->labelfont(FL_COURIER_BOLD);
        status_right_->labelsize(11);
        status_right_->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);

        bot->resizable(status_left_);
        bot->end();
    }

    void build_map_tab(int X, int Y, int W, int H) {
        tab_map_ = new Fl_Group(X, Y, W, H, "  Map Editor && 3D Surface  ");
        tab_map_->color(kBgWindow);
        tab_map_->labelcolor(kTextPrimary);

        // Toolbar Row 1
        auto* bar1 = new Fl_Group(X + 6, Y + 6, W - 12, 30);
        bar1->box(FL_FLAT_BOX);
        bar1->color(kBgSurface);

        auto* lbl_tbl = new Fl_Box(X + 12, Y + 9, 42, 24, "Table:");
        lbl_tbl->labelcolor(kTextMuted);
        lbl_tbl->labelsize(11);
        lbl_tbl->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        table_choice_ = new Fl_Choice(X + 56, Y + 9, 250, 24);
        style_choice(table_choice_);
        table_choice_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            self->select_table(static_cast<size_t>(std::max(0, self->table_choice_->value())));
        }, this);

        edit_val_input_ = new Fl_Input(X + 316, Y + 9, 54, 24);
        style_input(edit_val_input_);
        edit_val_input_->value("0");

        int bx = X + 374;
        auto add_btn = [&](const char* lbl, int bw, Fl_Color bg, auto fn) {
            auto* b = new Fl_Button(bx, Y + 9, bw, 24, lbl);
            style_button(b, bg);
            b->callback([](Fl_Widget*, void* u) {
                auto* cb = static_cast<std::function<void()>*>(u);
                (*cb)();
            }, new std::function<void()>(fn));
            bx += bw + 4;
            return b;
        };

        add_btn("Set",      40, rgb(37, 74, 128), [this] { apply_selection_op(OpKind::Set); });
        add_btn("-1",       32, kBgElevated,      [this] { apply_selection_op(OpKind::Delta, -1.0f); });
        add_btn("+1",       32, kBgElevated,      [this] { apply_selection_op(OpKind::Delta,  1.0f); });
        add_btn("-5%",      38, kBgElevated,      [this] { apply_selection_op(OpKind::Scale,  0.95f); });
        add_btn("+5%",      38, kBgElevated,      [this] { apply_selection_op(OpKind::Scale,  1.05f); });
        add_btn("Interp H", 64, kBgElevated,      [this] { interpolate_selection(true, false); });
        add_btn("Interp V", 64, kBgElevated,      [this] { interpolate_selection(false, true); });
        add_btn("Bilinear", 60, kBgElevated,      [this] { interpolate_selection(true, true); });
        add_btn("Smooth",   58, kBgElevated,      [this] { smooth_selection(); });
        add_btn("Undo",     48, kBgElevated,      [this] { undo(); });
        add_btn("Redo",     48, kBgElevated,      [this] { redo(); });

        auto* bar1_spacer = new Fl_Box(bx, Y + 9, std::max(4, X + W - 12 - bx), 24);
        bar1->resizable(bar1_spacer);
        bar1->end();

        // Toolbar Row 2
        auto* bar2 = new Fl_Group(X + 6, Y + 38, W - 12, 30);
        bar2->box(FL_FLAT_BOX);
        bar2->color(kBgSurface);

        int bx2 = X + 12;
        auto add_btn2 = [&](const char* lbl, int bw, Fl_Color bg, auto fn) {
            auto* b = new Fl_Button(bx2, Y + 41, bw, 24, lbl);
            style_button(b, bg);
            b->callback([](Fl_Widget*, void* u) {
                auto* cb = static_cast<std::function<void()>*>(u);
                (*cb)();
            }, new std::function<void()>(fn));
            bx2 += bw + 5;
            return b;
        };

        add_btn2("Copy TSV",      64, kBgElevated,     [this] { copy_selection(); });
        add_btn2("Paste TSV",     68, kBgElevated,     [this] { paste_selection(); });
        add_btn2("Import...",     70, rgb(37, 74, 128),[this] { import_map_dialog(); });
        add_btn2("Export .p6m...",92, rgb(30, 74, 52), [this] { export_p6m_dialog(); });
        add_btn2("Export CSV",    74, kBgElevated,     [this] { export_csv_dialog(); });
        add_btn2("Compare...",    76, kBgElevated,     [this] { load_compare_dialog(); });

        chk_diff_ = new Fl_Check_Button(bx2 + 2, Y + 41, 78, 24, "Show Diff");
        chk_diff_->labelcolor(kTextPrimary);
        chk_diff_->labelsize(11);
        chk_diff_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            self->show_diff_ = (self->chk_diff_->value() != 0);
            if (self->show_diff_ && self->show_total_) {
                self->show_total_ = false;
                self->chk_total_->value(0);
            }
            self->sync_map_views();
        }, this);
        bx2 += 82;

        chk_total_ = new Fl_Check_Button(bx2, Y + 41, 130, 24, "Total (Base+User)");
        chk_total_->value(0);
        chk_total_->labelcolor(kAccentCyan);
        chk_total_->labelsize(11);
        chk_total_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            self->show_total_ = (self->chk_total_->value() != 0);
            if (self->show_total_ && self->show_diff_) {
                self->show_diff_ = false;
                self->chk_diff_->value(0);
            }
            self->sync_map_views();
        }, this);
        bx2 += 134;

        chk_limits_ = new Fl_Check_Button(bx2, Y + 41, 126, 24, "Clamp EX (+-15%)");
        chk_limits_->value(0);
        chk_limits_->labelcolor(kAccentAmber);
        chk_limits_->labelsize(11);
        chk_limits_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            self->enforce_limits_ = (self->chk_limits_->value() != 0);
            self->map_table_->set_limits(self->enforce_limits_);
        }, this);
        bx2 += 130;

        auto* lbl_notes = new Fl_Box(bx2, Y + 41, 44, 24, "Notes:");
        lbl_notes->labelcolor(kTextMuted);
        lbl_notes->labelsize(11);
        lbl_notes->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
        bx2 += 48;

        notes_input_ = new Fl_Input(bx2, Y + 41, std::max(120, X + W - 18 - bx2), 24);
        style_input(notes_input_);
        notes_input_->textfont(FL_HELVETICA);
        notes_input_->when(FL_WHEN_CHANGED);
        notes_input_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            if (!self->current_map_.devices.empty()) {
                auto& dev = self->current_map_.devices[0];
                if (dev.notes.empty()) dev.notes.push_back({1, ""});
                dev.notes[0].text = self->notes_input_->value();
                self->modified_ = true;
            }
        }, this);

        bar2->resizable(notes_input_);
        bar2->end();

        // Resizable Split Pane: 2D Heatmap Table (left) + 3D Surface Plot (right)
        int tile_y = Y + 74;
        int tile_h = H - 80;
        int left_w = static_cast<int>((W - 12) * 0.59f);
        int right_w = (W - 12) - left_w;

        auto* tile = new Fl_Tile(X + 6, tile_y, W - 12, tile_h);
        map_table_ = new MapTableWidget(X + 6, tile_y, left_w, tile_h);
        map_table_->on_before_mutate = [this] { push_undo(); };
        map_table_->on_data_changed = [this] {
            modified_ = true;
            surface_3d_->redraw();
            update_selection_status();
        };
        map_table_->on_selection_changed = [this] { update_selection_status(); };
        map_table_->on_undo = [this] { undo(); };
        map_table_->on_redo = [this] { redo(); };

        surface_3d_ = new Surface3DWidget(X + 6 + left_w, tile_y, right_w, tile_h);
        tile->end();

        tab_map_->resizable(tile);
        tab_map_->end();
    }

    void build_telemetry_tab(int X, int Y, int W, int H) {
        tab_telemetry_ = new Fl_Group(X, Y, W, H, "  Live Telemetry  ");
        tab_telemetry_->color(kBgWindow);
        tab_telemetry_->labelcolor(kTextPrimary);

        const int pad = 10;
        const int card_h = 92;
        const int card_w = (W - pad * 5) / 4;

        auto* grid = new Fl_Group(X + pad, Y + pad, W - pad * 2, card_h * 2 + pad);

        int r1y = Y + pad;
        int r2y = Y + pad * 2 + card_h;
        auto cx = [&](int col) { return X + pad + col * (card_w + pad); };

        g_rpm_  = new GaugeCardWidget(cx(0), r1y, card_w, card_h, "ENGINE RPM");
        g_rpm_->set_config("RPM", 0, 15000, kAccentCyan, 11500, 13500);
        g_rpm_->set_value(0, "0", "Yamaha FZ6 Redline: 14,000");

        g_tps_  = new GaugeCardWidget(cx(1), r1y, card_w, card_h, "THROTTLE (TPS)");
        g_tps_->set_config("%", 0, 100, kAccentAmber);
        g_tps_->set_value(0, "0.0%", "Sensor: 0.65 V");

        g_fuel_ = new GaugeCardWidget(cx(2), r1y, card_w, card_h, "FUEL ADJUSTMENT");
        g_fuel_->set_config("%", -15, 15, kAccentPurple);
        g_fuel_->set_value(0, "+0.0%", "PC6 Active Trim");

        g_afr_  = new GaugeCardWidget(cx(3), r1y, card_w, card_h, "WIDEBAND AFR");
        g_afr_->set_config("AFR", 10.0f, 17.0f, kAccentGreen, 15.2f, 16.0f);
        g_afr_->set_value(14.7f, "14.7", "Lambda: 1.00");

        g_duty_ = new GaugeCardWidget(cx(0), r2y, card_w, card_h, "INJECTOR DUTY");
        g_duty_->set_config("%", 0, 100, kAccentBlue, 80, 90);
        g_duty_->set_value(0, "0.0%", "In: 0.0% -> Out: 0.0%");

        g_gear_ = new GaugeCardWidget(cx(1), r2y, card_w, card_h, "GEAR / MAP POS");
        g_gear_->set_config("GEAR", 0, 6, kAccentCyan);
        g_gear_->set_value(0, "N", "Active Map Slot: #1");

        g_temp_ = new GaugeCardWidget(cx(2), r2y, card_w, card_h, "ENGINE TEMP");
        g_temp_->set_config("deg C", 20, 120, kAccentGreen, 102, 110);
        g_temp_->set_value(82, "82 C", "Coolant / Head");

        g_batt_ = new GaugeCardWidget(cx(3), r2y, card_w, card_h, "BATTERY VOLTAGE");
        g_batt_->set_config("V", 10.0f, 15.5f, kAccentGreen);
        g_batt_->set_value(13.8f, "13.8 V", "PC6 CPU: 12%");

        grid->end();

        // Controls row
        int ctrl_y = r2y + card_h + 10;
        auto* ctrl = new Fl_Group(X + pad, ctrl_y, W - pad * 2, 30);
        ctrl->box(FL_FLAT_BOX);
        ctrl->color(kBgSurface);

        btn_pause_telem_ = new Fl_Button(X + pad + 8, ctrl_y + 3, 110, 24, "Pause Stream");
        style_button(btn_pause_telem_);
        btn_pause_telem_->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            self->telem_paused_ = !self->telem_paused_;
            self->btn_pause_telem_->label(self->telem_paused_ ? "Resume Stream" : "Pause Stream");
        }, this);

        auto* btn_clear_chart = new Fl_Button(X + pad + 124, ctrl_y + 3, 96, 24, "Clear Chart");
        style_button(btn_clear_chart);
        btn_clear_chart->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->strip_chart_->clear();
        }, this);

        btn_csv_log_ = new Fl_Button(X + pad + 226, ctrl_y + 3, 132, 24, "Start CSV Log...");
        style_button(btn_csv_log_, rgb(30, 74, 52));
        btn_csv_log_->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->toggle_csv_log();
        }, this);

        lbl_telem_count_ = new Fl_Box(X + pad + 370, ctrl_y + 3, W - pad * 2 - 380, 24,
                                      "Poll Rate: 10 Hz | Samples: 0");
        lbl_telem_count_->labelcolor(kTextMuted);
        lbl_telem_count_->labelfont(FL_COURIER);
        lbl_telem_count_->labelsize(11);
        lbl_telem_count_->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);

        ctrl->resizable(lbl_telem_count_);
        ctrl->end();

        // Strip chart fills remaining vertical space
        int chart_y = ctrl_y + 38;
        int chart_h = std::max(140, (Y + H) - chart_y - pad);
        strip_chart_ = new StripChartWidget(X + pad, chart_y, W - pad * 2, chart_h);

        tab_telemetry_->resizable(strip_chart_);
        tab_telemetry_->end();
    }

    void build_device_tab(int X, int Y, int W, int H) {
        tab_device_ = new Fl_Group(X, Y, W, H, "  Device && Features  ");
        tab_device_->color(kBgWindow);
        tab_device_->labelcolor(kTextPrimary);

        const int pad = 10;

        // Top: Hardware Summary Card
        int hw_h = 132;
        auto* hw_grp = new Fl_Group(X + pad, Y + pad, W - pad * 2, hw_h);
        hw_grp->box(FL_BORDER_BOX);
        hw_grp->color(kBgSurface);

        auto* hw_hdr = new Fl_Box(X + pad + 10, Y + pad + 6, 300, 22, "CONNECTED POWER COMMANDER HARDWARE");
        hw_hdr->labelcolor(kAccentCyan);
        hw_hdr->labelfont(FL_HELVETICA_BOLD);
        hw_hdr->labelsize(11);
        hw_hdr->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        auto* btn_dump_flash = new Fl_Button(X + W - pad - 486, Y + pad + 5, 112, 24, "Dump Flash...");
        style_button(btn_dump_flash, rgb(30, 74, 52));
        btn_dump_flash->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->dump_flash_dialog();
        }, this);

        auto* btn_flash_fw = new Fl_Button(X + W - pad - 368, Y + pad + 5, 132, 24, "Flash Firmware...");
        style_button(btn_flash_fw, rgb(146, 64, 14));
        btn_flash_fw->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->flash_firmware_dialog();
        }, this);

        auto* btn_reload_info = new Fl_Button(X + W - pad - 230, Y + pad + 5, 108, 24, "Reload Info");
        style_button(btn_reload_info);
        btn_reload_info->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->reload_device_summary();
        }, this);

        auto* btn_clear_err = new Fl_Button(X + W - pad - 116, Y + pad + 5, 106, 24, "Clear Errors");
        style_button(btn_clear_err, rgb(120, 38, 38));
        btn_clear_err->callback([](Fl_Widget*, void* u) {
            static_cast<StudioWindow*>(u)->clear_device_errors();
        }, this);

        hw_info_buf_ = new Fl_Text_Buffer();
        hw_info_buf_->text("Not connected. Connect a Power Commander 6 / V or the FZ6 Simulator to read hardware details.");
        hw_info_disp_ = new Fl_Text_Display(X + pad + 10, Y + pad + 34, W - pad * 2 - 20, hw_h - 42);
        hw_info_disp_->buffer(hw_info_buf_);
        hw_info_disp_->box(FL_BORDER_BOX);
        hw_info_disp_->color(kBgInput);
        hw_info_disp_->textcolor(kTextPrimary);
        hw_info_disp_->textfont(FL_COURIER);
        hw_info_disp_->textsize(12);

        hw_grp->resizable(hw_info_disp_);
        hw_grp->end();

        // 2x2 Feature Cards Grid
        int fy = Y + pad * 2 + hw_h;
        int fh = (Y + H - fy - pad * 2) / 2;
        int fw = (W - pad * 3) / 2;
        int c1x = X + pad;
        int c2x = X + pad * 2 + fw;
        int r1y = fy;
        int r2y = fy + fh + pad;

        auto make_card = [&](int cx, int cy, int cw, int ch, const char* title) {
            auto* g = new Fl_Group(cx, cy, cw, ch);
            g->box(FL_BORDER_BOX);
            g->color(kBgSurface);
            auto* hdr = new Fl_Box(cx + 10, cy + 6, cw - 20, 22, title);
            hdr->labelcolor(kAccentAmber);
            hdr->labelfont(FL_HELVETICA_BOLD);
            hdr->labelsize(12);
            hdr->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
            return g;
        };

        // ---- Card 1: TPS Calibration ----
        {
            auto* g = make_card(c1x, r1y, fw, fh, "TPS Calibration (Closed 0% / WOT 100%)");
            lbl_tps_live_ = new Fl_Box(c1x + 12, r1y + 34, fw - 24, 24, "Live TPS: -- V  (-- %)");
            lbl_tps_live_->box(FL_BORDER_BOX);
            lbl_tps_live_->color(kBgInput);
            lbl_tps_live_->labelcolor(kAccentCyan);
            lbl_tps_live_->labelfont(FL_COURIER_BOLD);
            lbl_tps_live_->labelsize(12);

            inp_tps_min_ = new Fl_Input(c1x + 125, r1y + 70, 90, 24, "Closed (0%) mV:");
            style_input(inp_tps_min_);
            inp_tps_min_->value("650");

            auto* btn_cap_min = new Fl_Button(c1x + 225, r1y + 70, 120, 24, "Capture Closed");
            style_button(btn_cap_min);
            btn_cap_min->callback([](Fl_Widget*, void* u) {
                auto* self = static_cast<StudioWindow*>(u);
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.0f", self->last_telem_.tps_volts * 1000.0f);
                self->inp_tps_min_->value(buf);
            }, this);

            inp_tps_max_ = new Fl_Input(c1x + 125, r1y + 104, 90, 24, "WOT (100%) mV:");
            style_input(inp_tps_max_);
            inp_tps_max_->value("4320");

            auto* btn_cap_max = new Fl_Button(c1x + 225, r1y + 104, 120, 24, "Capture WOT");
            style_button(btn_cap_max);
            btn_cap_max->callback([](Fl_Widget*, void* u) {
                auto* self = static_cast<StudioWindow*>(u);
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.0f", self->last_telem_.tps_volts * 1000.0f);
                self->inp_tps_max_->value(buf);
            }, this);

            auto* btn_save_tps = new Fl_Button(c1x + 12, r1y + fh - 36, 150, 26, "Write TPS to PC6");
            style_button(btn_save_tps, rgb(37, 74, 128));
            btn_save_tps->callback([](Fl_Widget*, void* u) {
                static_cast<StudioWindow*>(u)->write_tps_cfg();
            }, this);
            g->end();
        }

        // ---- Card 2: Accelerator Pump ----
        {
            auto* g = make_card(c2x, r1y, fw, fh, "Accelerator Pump (Transient Enrichment)");
            chk_ap_en_ = new Fl_Check_Button(c2x + 14, r1y + 36, 200, 24, "Enable Accelerator Pump");
            chk_ap_en_->value(1);
            chk_ap_en_->labelcolor(kTextPrimary);
            chk_ap_en_->labelsize(11);

            inp_ap_roc_ = new Fl_Input(c2x + 165, r1y + 68, 90, 24, "Trigger Sensitivity:");
            style_input(inp_ap_roc_);
            inp_ap_roc_->value("50.0");

            inp_ap_fuel_ = new Fl_Input(c2x + 165, r1y + 100, 90, 24, "Fuel Enrichment (%):");
            style_input(inp_ap_fuel_);
            inp_ap_fuel_->value("15");

            inp_ap_dur_ = new Fl_Input(c2x + 165, r1y + 132, 90, 24, "Duration (Revs):");
            style_input(inp_ap_dur_);
            inp_ap_dur_->value("20");

            auto* btn_save_ap = new Fl_Button(c2x + 12, r1y + fh - 36, 155, 26, "Write Accel Pump");
            style_button(btn_save_ap, rgb(37, 74, 128));
            btn_save_ap->callback([](Fl_Widget*, void* u) {
                static_cast<StudioWindow*>(u)->write_accel_pump_cfg();
            }, this);

            auto* btn_preset_ap = new Fl_Button(c2x + 175, r1y + fh - 36, 195, 26, "FZ6 Smooth Preset");
            style_button(btn_preset_ap, rgb(30, 74, 52));
            btn_preset_ap->callback([](Fl_Widget*, void* u) {
                auto* self = static_cast<StudioWindow*>(u);
                self->chk_ap_en_->value(1);
                self->inp_ap_roc_->value("50.0");
                self->inp_ap_fuel_->value("15");
                self->inp_ap_dur_->value("20");
                self->set_status("Loaded FZ6 smooth-throttle Accel Pump preset (Trigger 50, +15% fuel, 20 revs). Click Write Accel Pump to flash.");
            }, this);
            g->end();
        }

        // ---- Card 3: Quick Shifter ----
        {
            auto* g = make_card(c1x, r2y, fw, fh, "Quick Shifter (Per-Gear Kill Times)");
            ch_qs_mode_ = new Fl_Choice(c1x + 110, r2y + 36, 150, 24, "Mode:");
            style_choice(ch_qs_mode_);
            ch_qs_mode_->add("0 - Disabled|1 - Kill Fuel|2 - Kill Ign|3 - Kill Both");
            ch_qs_mode_->value(0);

            inp_qs_rpm_ = new Fl_Input(c1x + 345, r2y + 36, 80, 24, "Min RPM:");
            style_input(inp_qs_rpm_);
            inp_qs_rpm_->value("3500");

            inp_qs_filt_ = new Fl_Input(c1x + 110, r2y + 68, 80, 24, "Filter (ms):");
            style_input(inp_qs_filt_);
            inp_qs_filt_->value("20");

            static const char* kGearLabels[5] = {"1->2", "2->3", "3->4", "4->5", "5->6"};
            static const char* kDefaults[5]   = {"65", "60", "55", "50", "50"};
            auto* lbl_kt = new Fl_Box(c1x + 12, r2y + 100, fw - 24, 18, "Kill Time per Shift (ms):");
            lbl_kt->labelcolor(kTextMuted);
            lbl_kt->labelsize(11);
            lbl_kt->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

            for (int i = 0; i < 5; ++i) {
                int gx = c1x + 12 + i * 94;
                inp_qs_kill_[i] = new Fl_Input(gx + 34, r2y + 122, 52, 24, kGearLabels[i]);
                style_input(inp_qs_kill_[i]);
                inp_qs_kill_[i]->value(kDefaults[i]);
            }

            auto* btn_save_qs = new Fl_Button(c1x + 12, r2y + fh - 36, 180, 26, "Write Quick Shifter");
            style_button(btn_save_qs, rgb(37, 74, 128));
            btn_save_qs->callback([](Fl_Widget*, void* u) {
                static_cast<StudioWindow*>(u)->write_quick_shift_cfg();
            }, this);
            g->end();
        }

        // ---- Card 4: Launch Control ----
        {
            auto* g = make_card(c2x, r2y, fw, fh, "Launch Control");
            ch_lc_arm_ = new Fl_Choice(c2x + 150, r2y + 36, 160, 24, "Arm Mode:");
            style_choice(ch_lc_arm_);
            ch_lc_arm_->add("0 - Disabled|1 - Input Switch|2 - Auto");
            ch_lc_arm_->value(0);

            inp_lc_rpm_ = new Fl_Input(c2x + 150, r2y + 70, 90, 24, "Target Launch RPM:");
            style_input(inp_lc_rpm_);
            inp_lc_rpm_->value("6500");

            inp_lc_timer_ = new Fl_Input(c2x + 150, r2y + 104, 90, 24, "Activate Hold (s):");
            style_input(inp_lc_timer_);
            inp_lc_timer_->value("1.5");

            inp_lc_mappos_ = new Fl_Input(c2x + 150, r2y + 138, 90, 24, "Enable Map Slot:");
            style_input(inp_lc_mappos_);
            inp_lc_mappos_->value("1");

            auto* btn_save_lc = new Fl_Button(c2x + 12, r2y + fh - 36, 180, 26, "Write Launch Ctrl");
            style_button(btn_save_lc, rgb(37, 74, 128));
            btn_save_lc->callback([](Fl_Widget*, void* u) {
                static_cast<StudioWindow*>(u)->write_launch_ctrl_cfg();
            }, this);
            g->end();
        }

        tab_device_->end();
    }

    void build_debug_tab(int X, int Y, int W, int H) {
        tab_debug_ = new Fl_Group(X, Y, W, H, "  Wire Trace && Memory  ");
        tab_debug_->color(kBgWindow);
        tab_debug_->labelcolor(kTextPrimary);

        const int pad = 10;
        const int half_h = (H - pad * 3) / 2;

        // Top half: UsbV3 Wire Trace
        auto* wire_grp = new Fl_Group(X + pad, Y + pad, W - pad * 2, half_h);
        wire_grp->box(FL_BORDER_BOX);
        wire_grp->color(kBgSurface);

        auto* wire_hdr = new Fl_Box(X + pad + 10, Y + pad + 6, 360, 22, "USB V3 HID WIRE TRACE (64-BYTE REPORTS)");
        wire_hdr->labelcolor(kAccentCyan);
        wire_hdr->labelfont(FL_HELVETICA_BOLD);
        wire_hdr->labelsize(11);
        wire_hdr->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        auto* btn_wref = new Fl_Button(X + W - pad - 178, Y + pad + 5, 80, 24, "Refresh");
        style_button(btn_wref);
        btn_wref->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->refresh_wire_log(); }, this);

        auto* btn_wclr = new Fl_Button(X + W - pad - 92, Y + pad + 5, 82, 24, "Clear Log");
        style_button(btn_wclr);
        btn_wclr->callback([](Fl_Widget*, void* u) {
            auto* self = static_cast<StudioWindow*>(u);
            if (self->session_) self->session_->clear_wire_log();
            self->refresh_wire_log();
        }, this);

        wire_buf_ = new Fl_Text_Buffer();
        wire_disp_ = new Fl_Text_Display(X + pad + 10, Y + pad + 34, W - pad * 2 - 20, half_h - 44);
        wire_disp_->buffer(wire_buf_);
        wire_disp_->box(FL_BORDER_BOX);
        wire_disp_->color(kBgInput);
        wire_disp_->textcolor(kTextPrimary);
        wire_disp_->textfont(FL_COURIER);
        wire_disp_->textsize(11);
        wire_grp->resizable(wire_disp_);
        wire_grp->end();

        // Bottom half: Raw Flash / FRAM Hex Inspector
        int my = Y + pad * 2 + half_h;
        int mh = (Y + H) - my - pad;
        auto* mem_grp = new Fl_Group(X + pad, my, W - pad * 2, mh);
        mem_grp->box(FL_BORDER_BOX);
        mem_grp->color(kBgSurface);

        auto* mem_hdr = new Fl_Box(X + pad + 10, my + 6, 230, 24, "RAW FLASH / FRAM HEX INSPECTOR");
        mem_hdr->labelcolor(kAccentAmber);
        mem_hdr->labelfont(FL_HELVETICA_BOLD);
        mem_hdr->labelsize(11);
        mem_hdr->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        inp_mem_addr_ = new Fl_Input(X + pad + 290, my + 6, 108, 24, "Addr:");
        style_input(inp_mem_addr_);
        inp_mem_addr_->value("0x005000");

        inp_mem_len_ = new Fl_Input(X + pad + 440, my + 6, 62, 24, "Len:");
        style_input(inp_mem_len_);
        inp_mem_len_->value("128");

        auto* btn_mread = new Fl_Button(X + pad + 510, my + 6, 72, 24, "Read");
        style_button(btn_mread, rgb(37, 74, 128));
        btn_mread->callback([](Fl_Widget*, void* u) { static_cast<StudioWindow*>(u)->read_raw_memory(); }, this);

        int px = X + pad + 592;
        auto add_preset = [&](const char* lbl, const char* addr, const char* len) {
            auto* b = new Fl_Button(px, my + 6, 108, 24, lbl);
            style_button(b);
            struct Preset { StudioWindow* self; const char* a; const char* l; };
            b->callback([](Fl_Widget*, void* u) {
                auto* p = static_cast<Preset*>(u);
                p->self->inp_mem_addr_->value(p->a);
                p->self->inp_mem_len_->value(p->l);
                p->self->read_raw_memory();
            }, new Preset{this, addr, len});
            px += 112;
        };
        add_preset("0x005000 Addr",  "0x005000", "64");
        add_preset("0x020000 Mfg",   "0x020000", "64");
        add_preset("0x80000000 Map", "0x80000000", "256");
        add_preset("0x80006800 Cfg", "0x80006800", "128");

        mem_buf_ = new Fl_Text_Buffer();
        mem_buf_->text("Connect to a PC6 or Simulator and click Read to inspect Flash / FRAM memory.");
        mem_disp_ = new Fl_Text_Display(X + pad + 10, my + 36, W - pad * 2 - 20, mh - 46);
        mem_disp_->buffer(mem_buf_);
        mem_disp_->box(FL_BORDER_BOX);
        mem_disp_->color(kBgInput);
        mem_disp_->textcolor(kAccentGreen);
        mem_disp_->textfont(FL_COURIER);
        mem_disp_->textsize(11);
        mem_grp->resizable(mem_disp_);
        mem_grp->end();

        tab_debug_->resizable(mem_grp);
        tab_debug_->end();
    }

    // ========================================================================
    // Device Connection & Protocol Operations
    // ========================================================================

    void set_status(const std::string& msg) {
        status_left_->copy_label(msg.c_str());
        status_left_->redraw();
    }

    void refresh_devices() {
        devices_.clear();
        HidDeviceInfo sim;
        sim.path = "sim://fz6-pc6-22014";
        sim.vid = DYNOJET_VID;
        sim.pid = PID_PC6;
        sim.product_name = "[SIM] Yamaha FZ6 (PC6-22014)";
        sim.serial = "FZ6-SIM-0001";
        sim.is_simulator = true;
        devices_.push_back(sim);

        auto real = enumerate_dynojet_devices();
        for (auto& d : real) devices_.push_back(std::move(d));

        device_choice_->clear();
        for (const auto& d : devices_) {
            std::string label = d.product_name;
            if (!d.is_simulator) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), " (0x%04X:%04X)", d.vid, d.pid);
                label += buf;
            }
            add_choice_literal(device_choice_, label);
        }
        device_choice_->value(devices_.size() > 1 ? 1 : 0);
        set_status(devices_.size() > 1
            ? "Detected Dynojet USB HID device. Click Connect."
            : "No physical PC6 detected. Select [SIM] Yamaha FZ6 to test offline.");
    }

    void toggle_connect() {
        if (connected_) disconnect_device();
        else connect_selected_device();
    }

    void connect_selected_device() {
        int idx = device_choice_->value();
        if (idx < 0 || static_cast<size_t>(idx) >= devices_.size()) return;

        disconnect_device();
        const auto& dev = devices_[static_cast<size_t>(idx)];
        std::string err;
        std::unique_ptr<IHidTransport> tr;
        if (dev.is_simulator) {
            tr = create_fz6_simulator();
        } else {
            tr = open_hid_device(dev, err);
        }
        if (!tr) {
            fl_alert("Failed to open device:\n%s", err.c_str());
            return;
        }

        session_ = std::make_unique<UsbV3Session>(std::move(tr));
        client_ = std::make_unique<Pc6Client>(*session_);

        if (dev.pid == PID_BOOT) {
            // Connected directly to Dynojet Bootloader (0x0503) for recovery flashing
            summary_ = DeviceSummary{};
            if (!client_->get_boot_info(summary_.boot, err)) {
                fl_alert("Connected to Bootloader endpoint, but GetBootInfo failed:\n%s", err.c_str());
                disconnect_device();
                return;
            }
            summary_.board_name = board_name_from_id(summary_.boot.board_id) + " [BOOTLOADER]";
            connected_ = true;
            btn_connect_->label("Disconnect");
            btn_connect_->color(kAccentRed);
            btn_connect_->labelcolor(kTextPrimary);
            status_pill_->copy_label(("BOOTLOADER: " + summary_.board_name).c_str());
            status_pill_->color(rgb(120, 62, 16));
            status_pill_->labelcolor(kAccentAmber);
            status_pill_->redraw();
            populate_device_panel();
            set_status("Connected in Bootloader mode (PID 0x0503). Use Flash Firmware... to program or recover.");
            return;
        }

        if (!client_->read_device_summary(summary_, err)) {
            fl_alert("Connected to HID endpoint, but handshake failed:\n%s", err.c_str());
            disconnect_device();
            return;
        }

        connected_ = true;
        btn_connect_->label("Disconnect");
        btn_connect_->color(kAccentRed);
        btn_connect_->labelcolor(kTextPrimary);

        std::ostringstream pill;
        pill << (dev.is_simulator ? "SIM: " : "USB: ")
             << summary_.mfg.part_number << " | FW " << summary_.firmware.firmware_version;
        status_pill_->copy_label(pill.str().c_str());
        status_pill_->color(rgb(20, 56, 36));
        status_pill_->labelcolor(kAccentGreen);
        status_pill_->redraw();

        populate_device_panel();
        if (modified_ || !current_file_path_.empty()) {
            int r = fl_choice(
                "Connected to %s (%s).\n\n"
                "You currently have a map loaded/edited in the editor.\n"
                "Do you want to read the live map from the device (overwriting the editor table), or keep your current table?",
                "Keep Current Table", "Read Map from PC6", nullptr,
                summary_.board_name.c_str(), summary_.mfg.part_number.c_str());
            if (r == 1) {
                read_map_from_device(true);
            }
        } else {
            read_map_from_device(true);
        }
        read_raw_memory();
        refresh_wire_log();
        set_status("Connected to " + summary_.board_name + " (" + summary_.mfg.part_number + ")");
    }

    void disconnect_device() {
        connected_ = false;
        client_.reset();
        if (session_) {
            session_->close();
            session_.reset();
        }
        if (btn_connect_) {
            btn_connect_->label("Connect");
            btn_connect_->color(kAccentGreen);
            btn_connect_->labelcolor(rgb(12, 20, 14));
            btn_connect_->redraw();
        }
        if (status_pill_) {
            status_pill_->label("DISCONNECTED (Offline FZ6 Map)");
            status_pill_->color(kBgInput);
            status_pill_->labelcolor(kTextMuted);
            status_pill_->redraw();
        }
        if (map_table_) map_table_->set_live_point(false, 0, 0);
        if (surface_3d_) surface_3d_->set_live_point(false, 0, 0, 0);
        if (status_right_) {
            status_right_->label("Offline | Connect PC6 or Simulator for live trace");
            status_right_->redraw();
        }
    }

    void reload_device_summary() {
        if (!connected_ || !client_) {
            fl_message("Connect to a Power Commander or Simulator first.");
            return;
        }
        std::string err;
        if (!client_->read_device_summary(summary_, err)) {
            fl_alert("Failed to read device info:\n%s", err.c_str());
            return;
        }
        populate_device_panel();
        refresh_wire_log();
        set_status("Reloaded hardware summary & FRAM feature configs.");
    }

    void populate_device_panel() {
        std::ostringstream oss;
        oss << "Board:        " << summary_.board_name << " (BoardID " << summary_.boot.board_id
            << ", HW v" << summary_.boot.hardware_version << ")"
            << "   |   Part Num: " << summary_.mfg.part_number
            << "   |   MapType: " << summary_.mfg.map_type
            << "   |   Serial: " << summary_.mfg.serial_number << "\n"
            << "Firmware:     " << summary_.firmware.firmware_version
            << "   |   Bootloader: " << summary_.boot.bootloader_version
            << "   |   Flash: " << (summary_.boot.flash_size / 1024) << " KB"
            << "   |   FRAM: " << (summary_.boot.fram_size / 1024) << " KB\n"
            << "Device Range: Fuel [" << summary_.dev_cfg.max_fuel_enleanment << "%, +"
            << summary_.dev_cfg.max_fuel_enrichment << "%]   Ignition ["
            << summary_.dev_cfg.max_ign_retard << " deg, +"
            << summary_.dev_cfg.max_ign_advance << " deg]"
            << "   |   GUID: " << summary_.mfg.guid_hex << "\n"
            << "EX Limits:    ";
        if (summary_.ex_cfg.present && summary_.ex_cfg.has_limits) {
            oss << "Fuel [" << summary_.ex_cfg.min_fuel_pct() << "%, +"
                << summary_.ex_cfg.max_fuel_pct() << "%]   Ignition ["
                << summary_.ex_cfg.min_ign_deg() << " deg, +"
                << summary_.ex_cfg.max_ign_deg() << " deg]";
        } else {
            oss << "None (no ROFlash EX clamp fields)";
        }
        hw_info_buf_->text(oss.str().c_str());

        char buf[32];
        if (summary_.tps_cfg.present) {
            std::snprintf(buf, sizeof(buf), "%u", summary_.tps_cfg.voltages_mv[0]);
            inp_tps_min_->value(buf);
            size_t hi = summary_.tps_cfg.num_translations >= 2 ? summary_.tps_cfg.num_translations - 1 : 1;
            std::snprintf(buf, sizeof(buf), "%u", summary_.tps_cfg.voltages_mv[hi]);
            inp_tps_max_->value(buf);
        }
        if (summary_.accel_pump.present) {
            chk_ap_en_->value((summary_.feature_addrs.flags & kFeatureAccelPump) != 0 ? 1 : 0);
            std::snprintf(buf, sizeof(buf), "%.1f", summary_.accel_pump.roc_trigger);
            inp_ap_roc_->value(buf);
            std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(summary_.accel_pump.adjustment));
            inp_ap_fuel_->value(buf);
            std::snprintf(buf, sizeof(buf), "%u", summary_.accel_pump.duration);
            inp_ap_dur_->value(buf);
        } else {
            chk_ap_en_->value(0); // Not yet allocated on stock PC6; auto-allocates FRAM slot on Write
        }
        if (summary_.quick_shift.present) {
            ch_qs_mode_->value(std::min(3, static_cast<int>(summary_.quick_shift.mode)));
            std::snprintf(buf, sizeof(buf), "%u", summary_.quick_shift.min_rpm);
            inp_qs_rpm_->value(buf);
            std::snprintf(buf, sizeof(buf), "%u", summary_.quick_shift.filter_time);
            inp_qs_filt_->value(buf);
            for (int i = 0; i < 5; ++i) {
                std::snprintf(buf, sizeof(buf), "%.0f", summary_.quick_shift.kill_times_ms[i]);
                inp_qs_kill_[i]->value(buf);
            }
        }
        if (summary_.launch_ctrl.present) {
            ch_lc_arm_->value(std::min(2, static_cast<int>(summary_.launch_ctrl.arm_mode)));
            std::snprintf(buf, sizeof(buf), "%u", summary_.launch_ctrl.rpm);
            inp_lc_rpm_->value(buf);
            std::snprintf(buf, sizeof(buf), "%.1f", summary_.launch_ctrl.activate_timer_s);
            inp_lc_timer_->value(buf);
            std::snprintf(buf, sizeof(buf), "%u", summary_.launch_ctrl.enable_map_pos);
            inp_lc_mappos_->value(buf);
        }
    }

    static size_t find_default_fuel_table_idx(const PvmDeviceMap& dev) {
        for (size_t i = 0; i < dev.tables.size(); ++i) {
            if (dev.tables[i].table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment)) {
                return i;
            }
        }
        return 0;
    }

    void read_map_from_device(bool skip_confirm = false) {
        if (!connected_ || !client_) {
            fl_message("Connect to a Power Commander or Simulator first.");
            return;
        }
        if (!skip_confirm && modified_) {
            int ok = fl_choice(
                "You have unsaved changes in the current map table.\n"
                "Overwrite the editor with the live map from %s?",
                "Cancel", "Overwrite from PC6", nullptr, summary_.mfg.part_number.c_str());
            if (ok != 1) return;
        }
        PvmFile fetched;
        std::string err;
        if (!client_->read_map(summary_, fetched, err) || fetched.devices.empty()) {
            fl_alert("Failed to read map from device:\n%s", err.c_str());
            return;
        }
        current_map_ = std::move(fetched);
        current_file_path_.clear();
        current_table_idx_ = find_default_fuel_table_idx(current_map_.devices[0]);
        undo_stack_.clear();
        redo_stack_.clear();
        modified_ = false;
        sync_map_views();
        refresh_wire_log();
        set_status("Read live map from " + summary_.mfg.part_number + " (" +
                   std::to_string(current_map_.devices[0].tables.size()) + " tables).");
    }

    void write_map_to_device() {
        if (!connected_ || !client_) {
            fl_message("Connect to a Power Commander or Simulator first.");
            return;
        }
        if (current_map_.devices.empty()) return;

        if (!session_->is_simulator()) {
            int ok = fl_choice(
                "Flash current map to connected Power Commander (%s)?\n"
                "Make sure the engine is OFF and you have saved a backup.",
                "Cancel", "Flash Map", nullptr, summary_.mfg.part_number.c_str());
            if (ok != 1) return;
        }

        std::string err;
        if (!client_->write_map(summary_, current_map_.devices[0], enforce_limits_, err)) {
            fl_alert("Failed to write map to device:\n%s", err.c_str());
            return;
        }
        modified_ = false;
        refresh_wire_log();
        set_status("Successfully flashed map to " + summary_.mfg.part_number + " FRAM.");
    }

    // ---- Feature Config Writes ----
    void write_tps_cfg() {
        if (!connected_ || !client_) { fl_message("Connect to a device first."); return; }
        TpsConfig cfg = summary_.tps_cfg;
        cfg.voltages_mv[0] = static_cast<uint16_t>(std::max(0, std::atoi(inp_tps_min_->value())));
        size_t hi = cfg.num_translations >= 2 ? cfg.num_translations - 1 : 1;
        cfg.voltages_mv[hi] = static_cast<uint16_t>(std::max(0, std::atoi(inp_tps_max_->value())));
        std::string err;
        if (!client_->write_tps_calibration(cfg, err)) {
            fl_alert("Write TPS failed:\n%s", err.c_str());
            return;
        }
        summary_.tps_cfg = cfg;
        refresh_wire_log();
        set_status("TPS calibration written to PC6 FRAM.");
    }

    void write_accel_pump_cfg() {
        if (!connected_ || !client_) { fl_message("Connect to a device first."); return; }
        AccelPumpConfig cfg = summary_.accel_pump;
        bool was_allocated = cfg.present && cfg.address != 0;
        cfg.mode = 0; // AccelPumpMode::Simple (enable is controlled by FeatureAddressTable::Flags bit 0x10)
        cfg.roc_trigger = std::strtof(inp_ap_roc_->value(), nullptr);
        cfg.adjustment = static_cast<int8_t>(std::max(-50, std::min(50, std::atoi(inp_ap_fuel_->value()))));
        cfg.duration = static_cast<uint16_t>(std::max(0, std::atoi(inp_ap_dur_->value())));
        std::string err;
        if (!client_->write_or_allocate_accel_pump(summary_, cfg, chk_ap_en_->value() != 0, err)) {
            fl_alert("Write Accelerator Pump failed:\n%s", err.c_str());
            return;
        }
        refresh_wire_log();
        char abuf[16];
        std::snprintf(abuf, sizeof(abuf), "0x%08X", cfg.address);
        set_status(std::string(was_allocated ? "Accelerator Pump written to PC6 FRAM (" : "Allocated FRAM slot ") +
                   abuf + ") & updated FeatureFlags.");
    }

    void write_quick_shift_cfg() {
        if (!connected_ || !client_) { fl_message("Connect to a device first."); return; }
        QuickShiftConfig cfg = summary_.quick_shift;
        cfg.mode = static_cast<uint8_t>(std::max(0, ch_qs_mode_->value()));
        cfg.min_rpm = static_cast<uint16_t>(std::max(0, std::atoi(inp_qs_rpm_->value())));
        cfg.filter_time = static_cast<uint16_t>(std::max(0, std::atoi(inp_qs_filt_->value())));
        for (int i = 0; i < 5; ++i) {
            cfg.kill_times_ms[i] = std::strtof(inp_qs_kill_[i]->value(), nullptr);
        }
        std::string err;
        if (!client_->write_or_allocate_quick_shift(summary_, cfg, err)) {
            fl_alert("Write Quick Shifter failed:\n%s", err.c_str());
            return;
        }
        refresh_wire_log();
        set_status("Quick Shifter configuration written to PC6 FRAM.");
    }

    void write_launch_ctrl_cfg() {
        if (!connected_ || !client_) { fl_message("Connect to a device first."); return; }
        LaunchControlConfig cfg = summary_.launch_ctrl;
        cfg.arm_mode = static_cast<uint8_t>(std::max(0, ch_lc_arm_->value()));
        cfg.rpm = static_cast<uint16_t>(std::max(0, std::atoi(inp_lc_rpm_->value())));
        cfg.activate_timer_s = std::strtof(inp_lc_timer_->value(), nullptr);
        cfg.enable_map_pos = static_cast<uint8_t>(std::max(0, std::atoi(inp_lc_mappos_->value())));
        std::string err;
        if (!client_->write_or_allocate_launch_control(summary_, cfg, err)) {
            fl_alert("Write Launch Control failed:\n%s", err.c_str());
            return;
        }
        refresh_wire_log();
        set_status("Launch Control configuration written to PC6 FRAM.");
    }

    void clear_device_errors() {
        if (!connected_ || !client_) { fl_message("Connect to a device first."); return; }
        std::string err;
        if (!client_->clear_errors(err)) {
            fl_alert("Clear Errors failed:\n%s", err.c_str());
            return;
        }
        refresh_wire_log();
        set_status("Cleared active device error flags.");
    }

    void dump_flash_dialog() {
        if (!connected_ || !client_) { fl_message("Connect to a PC6 or Simulator first."); return; }
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        fc.title("Dump PC6 Flash Firmware Backup (.bin)");
        fc.filter("Raw Flash Binary\t*.bin");
        std::string preset = summary_.mfg.part_number.empty() ? "pc6_flash_backup.bin"
                                                              : (summary_.mfg.part_number + "_flash_backup.bin");
        fc.preset_file(preset.c_str());
        if (fc.show() != 0) return;

        uint32_t dump_len = summary_.boot.flash_size;
        if (dump_len == 0 || dump_len > 0x200000u) dump_len = 0x80000u; // Default 512 KB

        bool prev_paused = telem_paused_;
        telem_paused_ = true;
        std::vector<uint8_t> flash_bytes;
        Pc6Client::FlashDumpReport rep;
        std::string err;
        bool ok = client_->dump_flash(0, dump_len, flash_bytes, err, [this](int pct, const std::string& st) {
            set_status(st + " (" + std::to_string(pct) + "%)");
            Fl::check();
        }, &rep);
        telem_paused_ = prev_paused;

        if (!ok) {
            fl_alert("Flash dump failed:\n%s", err.c_str());
            return;
        }
        std::ofstream ofs(fc.filename(), std::ios::binary);
        if (!ofs) {
            fl_alert("Failed to open %s for writing.", fc.filename());
            return;
        }
        ofs.write(reinterpret_cast<const char*>(flash_bytes.data()), static_cast<std::streamsize>(flash_bytes.size()));
        if (tab_firmware_) {
            tab_firmware_->load_image(flash_bytes, std::string(fc.filename()));
        }
        refresh_wire_log();
        set_status("Dumped " + std::to_string(flash_bytes.size() / 1024) + " KB Flash (" + rep.summary() + ") to " + std::string(fc.filename()));
        if (rep.bytes_protected > 0) {
            fl_message("Flash dump saved to:\n%s\n\n%s\n\n(Protected/WriteOnly sectors are filled with 0xFF; all readable config/address tables are preserved.)",
                       fc.filename(), rep.summary().c_str());
        }
    }

    void read_live_flash_for_inspector() {
        if (!connected_ || !client_) {
            fl_message("Connect to a PC6 or Simulator first, or click 'Open Flash .bin...' to inspect a saved dump.");
            return;
        }
        uint32_t dump_len = summary_.boot.flash_size;
        if (dump_len == 0 || dump_len > 0x200000u) dump_len = 0x80000u;

        bool prev_paused = telem_paused_;
        telem_paused_ = true;
        std::vector<uint8_t> flash_bytes;
        Pc6Client::FlashDumpReport rep;
        std::string err;
        bool ok = client_->dump_flash(0, dump_len, flash_bytes, err, [this](int pct, const std::string& st) {
            set_status(st + " (" + std::to_string(pct) + "%)");
            Fl::check();
        }, &rep);
        telem_paused_ = prev_paused;

        if (!ok) {
            fl_alert("Live Flash read failed:\n%s", err.c_str());
            return;
        }
        std::string src = (summary_.mfg.part_number.empty() ? "PC6" : summary_.mfg.part_number) +
                          (session_ && session_->is_simulator() ? " (Simulator Flash)" : " (Live USB Flash)");
        tab_firmware_->load_image(std::move(flash_bytes), src);
        refresh_wire_log();
        set_status("Dissected Flash in Firmware Inspector: " + rep.summary());
    }

    void flash_firmware_dialog() {
        if (!connected_ || !client_ || !session_) { fl_message("Connect to a PC6, Bootloader, or Simulator first."); return; }

        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
        fc.title("Select Custom Firmware Image (.bin / .s19 / .srec / .rec)");
        fc.filter("Firmware Images\t*.{bin,s19,srec,rec}");
        if (fc.show() != 0) return;

        std::string path = fc.filename();
        std::vector<FirmwareRegion> regions;
        std::string err;
        // Raw .bin files default to base address 0x0 (sectors <0x6000 are automatically skipped/protected)
        if (!load_firmware_file(path, 0x000000u, regions, err)) {
            fl_alert("Failed to load firmware file:\n%s", err.c_str());
            return;
        }

        bool prev_paused = telem_paused_;
        telem_paused_ = true;
        bool already_boot = (!session_->is_simulator() && session_->device_pid() == PID_BOOT);
        std::vector<Pc6Client::PreparedFlashSector> plan;
        if (!client_->prepare_flash_plan(regions, !already_boot, plan, err, [this](int pct, const std::string& st) {
                set_status(st + " (" + std::to_string(pct) + "%)");
                Fl::check();
            })) {
            telem_paused_ = prev_paused;
            fl_alert("Failed to prepare Flash plan:\n%s", err.c_str());
            return;
        }

        uint32_t min_addr = plan.front().address;
        uint32_t max_end = plan.back().address + static_cast<uint32_t>(plan.back().data.size()) - 1;
        char warn_msg[512];
        std::snprintf(warn_msg, sizeof(warn_msg),
                      "WARNING: Flash custom firmware to %s?\n\n"
                      "File: %s\n"
                      "Sectors to erase & write: %zu (0x%05X .. 0x%05X)\n"
                      "Bootloader sectors 0..5 (< 0x6000) are PROTECTED and will NOT be touched.\n\n"
                      "Make sure you saved a Dump Flash backup first, engine is OFF, and USB stays connected!",
                      summary_.board_name.c_str(), path.c_str(), plan.size(), min_addr, max_end);

        int confirm = fl_choice("%s", "Cancel", "Flash Firmware", nullptr, warn_msg);
        if (confirm != 1) {
            telem_paused_ = prev_paused;
            set_status("Firmware flash cancelled.");
            return;
        }

        bool is_sim = session_->is_simulator();
        if (!already_boot) {
            set_status("Requesting Bootloader mode (0x0027)...");
            Fl::check();
            client_->run_boot_mode(err);
        }

        if (!is_sim && !already_boot) {
            // Real hardware disconnects Main App and re-enumerates as PID 0x0503 (Dynojet Bootloader)
            client_.reset();
            session_->close();
            session_.reset();
            connected_ = false;

            std::unique_ptr<IHidTransport> boot_tr;
            for (int attempt = 0; attempt < 50; ++attempt) {
                set_status("Waiting for Dynojet Bootloader (PID 0x0503)... " + std::to_string(attempt + 1) + "/50");
                Fl::check();
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                auto devs = enumerate_dynojet_devices();
                for (const auto& d : devs) {
                    if (d.pid == PID_BOOT) {
                        boot_tr = open_hid_device(d, err);
                        if (boot_tr) break;
                    }
                }
                if (boot_tr) break;
            }
            if (!boot_tr) {
                telem_paused_ = prev_paused;
                disconnect_device();
                fl_alert("Timed out waiting for Dynojet Bootloader (PID 0x0503).\n"
                         "Refresh devices and reconnect to Bootloader if needed.");
                return;
            }
            session_ = std::make_unique<UsbV3Session>(std::move(boot_tr));
            client_ = std::make_unique<Pc6Client>(*session_);
            connected_ = true;
        }

        bool ok = client_->execute_flash_plan(plan, -1, true, err, [this](int pct, const std::string& st) {
            set_status(st + " (" + std::to_string(pct) + "%)");
            Fl::check();
        });
        telem_paused_ = prev_paused;

        if (!ok) {
            fl_alert("Firmware flash failed:\n%s\n\nBootloader (<0x6000) was NOT modified — you can retry flashing.", err.c_str());
            return;
        }

        refresh_wire_log();
        if (!is_sim) {
            disconnect_device();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            refresh_devices();
            fl_message("Firmware flashed successfully and rebooted to Main Application.\nClick Connect to reconnect.");
        } else {
            reload_device_summary();
            set_status("Simulated firmware flash complete (" + std::to_string(plan.size()) + " sectors).");
        }
    }

    // ========================================================================
    // Map File Operations & Table Editing
    // ========================================================================

    void sync_map_views() {
        table_choice_->clear();
        if (current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        if (current_table_idx_ >= dev.tables.size()) current_table_idx_ = 0;

        for (size_t i = 0; i < dev.tables.size(); ++i) {
            std::string lbl = "[" + std::to_string(i + 1) + "] " + dev.tables[i].display_name();
            add_choice_literal(table_choice_, lbl);
        }
        table_choice_->value(static_cast<int>(current_table_idx_));

        if (!dev.notes.empty()) notes_input_->value(dev.notes[0].text.c_str());
        else notes_input_->value("");

        const PvmDeviceMap* cmp_ptr = (has_compare_map_ && !compare_map_.devices.empty())
                                          ? &compare_map_.devices[0] : nullptr;

        map_table_->set_limits(enforce_limits_);
        map_table_->set_map_data(&dev, current_table_idx_);
        map_table_->set_compare_map(cmp_ptr, show_diff_);
        map_table_->set_show_total(show_total_);

        surface_3d_->set_map_data(&dev, current_table_idx_);
        surface_3d_->set_compare_map(cmp_ptr, show_diff_);
        surface_3d_->set_show_total(show_total_);

        update_selection_status();
    }

    void select_table(size_t idx) {
        if (current_map_.devices.empty()) return;
        if (idx >= current_map_.devices[0].tables.size()) return;
        current_table_idx_ = idx;
        undo_stack_.clear();
        redo_stack_.clear();
        sync_map_views();
    }

    void push_undo() {
        if (current_map_.devices.empty()) return;
        const auto& dev = current_map_.devices[0];
        undo_stack_.push_back({dev.tables, dev.axes});
        if (undo_stack_.size() > 64) undo_stack_.erase(undo_stack_.begin());
        redo_stack_.clear();
    }

    void undo() {
        if (undo_stack_.empty() || current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        redo_stack_.push_back({dev.tables, dev.axes});
        auto snap = std::move(undo_stack_.back());
        undo_stack_.pop_back();
        dev.axes = std::move(snap.axes);
        dev.tables = std::move(snap.tables);
        sync_map_views();
        set_status("Undid last table edit.");
    }

    void redo() {
        if (redo_stack_.empty() || current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        undo_stack_.push_back({dev.tables, dev.axes});
        auto snap = std::move(redo_stack_.back());
        redo_stack_.pop_back();
        dev.axes = std::move(snap.axes);
        dev.tables = std::move(snap.tables);
        sync_map_views();
        set_status("Redid table edit.");
    }

    enum class OpKind { Set, Delta, Scale };

    float clamp_table_val(const PvmDeviceMap&, const PvmTable& tbl, float v) const {
        bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment) ||
                       tbl.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment));
        if (enforce_limits_) {
            float f_hi = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.max_fuel_pct() : 15.0f;
            float f_lo = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.min_fuel_pct() : -15.0f;
            float i_hi = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.max_ign_deg()  : 8.0f;
            float i_lo = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.min_ign_deg()  : -8.0f;
            if (is_ign) return std::max(i_lo, std::min(i_hi, v));
            return std::max(f_lo, std::min(f_hi, v));
        }
        return is_ign ? std::max(-25.0f, std::min(25.0f, v)) : std::max(-100.0f, std::min(250.0f, v));
    }

    void apply_selection_op(OpKind kind, float param = 0.0f) {
        if (current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        auto& tbl = dev.tables[current_table_idx_];
        int r1, c1, r2, c2;
        map_table_->get_selection_bounds(r1, c1, r2, c2);
        push_undo();

        float set_val = std::strtof(edit_val_input_->value(), nullptr);
        const PvmTable* base_tbl = nullptr;
        if (show_total_ && !show_diff_ && kind == OpKind::Set) {
            uint8_t bcls = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment))
                               ? static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment)
                               : (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)
                                      ? static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment) : 0);
            if (bcls != 0) {
                for (const auto& bt : dev.tables) {
                    if (bt.table_class == bcls && bt.position == tbl.position && bt.gears_mask == tbl.gears_mask) {
                        base_tbl = &bt;
                        break;
                    }
                    if (!base_tbl && bt.table_class == bcls && bt.position == tbl.position && (bt.gears_mask & tbl.gears_mask) != 0) {
                        base_tbl = &bt;
                    }
                }
            }
        }
        for (int r = r1; r <= r2; ++r) {
            for (int c = c1; c <= c2; ++c) {
                float& cell = tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)];
                if (kind == OpKind::Set) {
                    if (base_tbl && static_cast<size_t>(r) < base_tbl->ny && static_cast<size_t>(c) < base_tbl->nx) {
                        float bv = base_tbl->values[static_cast<size_t>(r) * base_tbl->nx + static_cast<size_t>(c)];
                        bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
                        cell = uncombine_pc6_target_from_base(set_val, bv, is_ign);
                    } else {
                        cell = set_val;
                    }
                }
                else if (kind == OpKind::Delta) cell += param;
                else if (kind == OpKind::Scale) cell *= param;
                cell = std::round(clamp_table_val(dev, tbl, cell) * 10.0f) / 10.0f;
            }
        }
        modified_ = true;
        map_table_->redraw();
        surface_3d_->redraw();
        update_selection_status();
    }

    void interpolate_selection(bool horiz, bool vert) {
        if (current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        auto& tbl = dev.tables[current_table_idx_];
        int r1, c1, r2, c2;
        map_table_->get_selection_bounds(r1, c1, r2, c2);
        if ((horiz && c2 - c1 < 2) && (vert && r2 - r1 < 2)) {
            set_status("Select at least 3 cells across/down to interpolate.");
            return;
        }
        push_undo();
        auto at = [&](int r, int c) -> float& {
            return tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)];
        };

        if (horiz && vert && r2 > r1 && c2 > c1) {
            float v00 = at(r1, c1), v01 = at(r1, c2), v10 = at(r2, c1), v11 = at(r2, c2);
            for (int r = r1; r <= r2; ++r) {
                float ty = static_cast<float>(r - r1) / static_cast<float>(r2 - r1);
                for (int c = c1; c <= c2; ++c) {
                    float tx = static_cast<float>(c - c1) / static_cast<float>(c2 - c1);
                    float top = v00 + (v01 - v00) * tx;
                    float bot = v10 + (v11 - v10) * tx;
                    float v = top + (bot - top) * ty;
                    at(r, c) = std::round(clamp_table_val(dev, tbl, v) * 10.0f) / 10.0f;
                }
            }
        } else if (horiz && c2 > c1) {
            for (int r = r1; r <= r2; ++r) {
                float a = at(r, c1), b = at(r, c2);
                for (int c = c1; c <= c2; ++c) {
                    float t = static_cast<float>(c - c1) / static_cast<float>(c2 - c1);
                    at(r, c) = std::round(clamp_table_val(dev, tbl, a + (b - a) * t) * 10.0f) / 10.0f;
                }
            }
        } else if (vert && r2 > r1) {
            for (int c = c1; c <= c2; ++c) {
                float a = at(r1, c), b = at(r2, c);
                for (int r = r1; r <= r2; ++r) {
                    float t = static_cast<float>(r - r1) / static_cast<float>(r2 - r1);
                    at(r, c) = std::round(clamp_table_val(dev, tbl, a + (b - a) * t) * 10.0f) / 10.0f;
                }
            }
        }
        modified_ = true;
        map_table_->redraw();
        surface_3d_->redraw();
        update_selection_status();
        set_status("Interpolated selected cells.");
    }

    void smooth_selection() {
        if (current_map_.devices.empty()) return;
        auto& dev = current_map_.devices[0];
        auto& tbl = dev.tables[current_table_idx_];
        int r1, c1, r2, c2;
        map_table_->get_selection_bounds(r1, c1, r2, c2);
        push_undo();
        auto src = tbl.values;
        static constexpr float kGauss[3][3] = {
            {1, 2, 1},
            {2, 4, 2},
            {1, 2, 1}
        };
        for (int r = r1; r <= r2; ++r) {
            for (int c = c1; c <= c2; ++c) {
                float sum = 0.0f, wsum = 0.0f;
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        int nr = r + dr, nc = c + dc;
                        if (nr >= 0 && nr < static_cast<int>(tbl.ny) &&
                            nc >= 0 && nc < static_cast<int>(tbl.nx)) {
                            float w = kGauss[dr + 1][dc + 1];
                            sum += src[static_cast<size_t>(nr) * tbl.nx + static_cast<size_t>(nc)] * w;
                            wsum += w;
                        }
                    }
                }
                float v = wsum > 0.0f ? (sum / wsum) : 0.0f;
                tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)] =
                    std::round(clamp_table_val(dev, tbl, v) * 10.0f) / 10.0f;
            }
        }
        modified_ = true;
        map_table_->redraw();
        surface_3d_->redraw();
        update_selection_status();
        set_status("Applied 3x3 Gaussian smoothing to selection.");
    }

    void copy_selection() {
        std::string tsv = map_table_->selection_to_tsv();
        Fl::copy(tsv.c_str(), static_cast<int>(tsv.size()), 1);
        set_status("Copied selection as TSV to clipboard.");
    }

    void paste_selection() {
        Fl::paste(*map_table_, 1);
        set_status("Pasted TSV data from clipboard.");
    }

    void update_selection_status() {
        if (current_map_.devices.empty()) return;
        const auto& dev = current_map_.devices[0];
        if (current_table_idx_ >= dev.tables.size()) return;
        const auto& tbl = dev.tables[current_table_idx_];
        int r1, c1, r2, c2;
        map_table_->get_selection_bounds(r1, c1, r2, c2);
        float v = tbl.values[static_cast<size_t>(r1) * tbl.nx + static_cast<size_t>(c1)];

        float rpm = (tbl.y_axis_index >= 0 && static_cast<size_t>(tbl.y_axis_index) < dev.axes.size() &&
                     static_cast<size_t>(r1) < dev.axes[tbl.y_axis_index].values.size())
                        ? dev.axes[tbl.y_axis_index].values[r1] : 0.0f;
        float tps = (tbl.x_axis_index >= 0 && static_cast<size_t>(tbl.x_axis_index) < dev.axes.size() &&
                     static_cast<size_t>(c1) < dev.axes[tbl.x_axis_index].values.size())
                        ? dev.axes[tbl.x_axis_index].values[c1] : 0.0f;

        const PvmTable* base_tbl = nullptr;
        uint8_t bcls = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment))
                           ? static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment)
                           : (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)
                                  ? static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment) : 0);
        if (bcls != 0) {
            for (const auto& bt : dev.tables) {
                if (bt.table_class == bcls && bt.position == tbl.position && bt.gears_mask == tbl.gears_mask) {
                    base_tbl = &bt;
                    break;
                }
                if (!base_tbl && bt.table_class == bcls && bt.position == tbl.position && (bt.gears_mask & tbl.gears_mask) != 0) {
                    base_tbl = &bt;
                }
            }
        }

        char buf[224];
        if (base_tbl && static_cast<size_t>(r1) < base_tbl->ny && static_cast<size_t>(c1) < base_tbl->nx) {
            float bv = base_tbl->values[static_cast<size_t>(r1) * base_tbl->nx + static_cast<size_t>(c1)];
            bool is_ign = (tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            float tot = combine_pc6_base_and_user(bv, v, is_ign);
            std::snprintf(buf, sizeof(buf),
                          is_ign
                              ? "Cell [%.0f RPM, %.0f%% TPS] = Total %+.1f (Base %+.1f + User %+.1f)  |  Sel: %dx%d%s"
                              : "Cell [%.0f RPM, %.0f%% TPS] = Total %+.1f%% (Base %+.1f%% x User %+.1f%%)  |  Sel: %dx%d%s",
                          rpm, tps, tot, bv, v, (r2 - r1 + 1), (c2 - c1 + 1),
                          modified_ ? "  |  [Modified]" : "");
        } else {
            std::snprintf(buf, sizeof(buf),
                          "Cell [%.0f RPM, %.0f%% TPS] = %+.1f  |  Selection: %dx%d%s",
                          rpm, tps, v, (r2 - r1 + 1), (c2 - c1 + 1),
                          modified_ ? "  |  [Modified]" : "");
        }
        set_status(buf);
    }

    static std::string table_stats_label(const PvmTable& t) {
        float mn = 0.0f, mx = 0.0f;
        if (!t.values.empty()) {
            mn = mx = t.values[0];
            for (float v : t.values) {
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf), "%s  (%zux%zu, range %+.0f .. %+.0f)",
                      t.display_name().c_str(), t.ny, t.nx, mn, mx);
        return buf;
    }

    // Non-destructive modal Import / Load dialog: never clobbers the table without explicit choice!
    void show_import_or_load_dialog(const PvmFile& src_file, const std::string& src_name,
                                    bool default_import_mode, bool allow_export_copy,
                                    const std::string& file_path_if_replaced) {
        if (src_file.devices.empty() || src_file.devices[0].tables.empty()) {
            fl_alert("Selected map contains no tables.");
            return;
        }
        const auto& sdev = src_file.devices[0];
        bool has_cur = (!current_map_.devices.empty() && current_table_idx_ < current_map_.devices[0].tables.size());

        auto has_base_fuel_tables = [](const PvmDeviceMap& d) {
            for (const auto& t : d.tables) {
                if (t.table_class == static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment)) return true;
            }
            return false;
        };
        const bool cur_has_base = has_cur && has_base_fuel_tables(current_map_.devices[0]);
        const bool src_has_base = has_base_fuel_tables(sdev);

        struct DialogState {
            int action = 0; // 0=cancel, 1=apply, 2=export_copy
            Fl_Double_Window* win = nullptr;
        } st;

        const int DW = 620;
        const int DH = 360;
        auto* dlg = new Fl_Double_Window(x() + (w() - DW) / 2, y() + (h() - DH) / 2, DW, DH,
                                         allow_export_copy ? "FZ6 Base Map - Import / Load / Export"
                                                           : "Import / Load Power Commander Map");
        dlg->color(kBgWindow);
        dlg->set_modal();
        st.win = dlg;

        // Source summary box
        std::ostringstream info;
        info << "Source: " << src_name << "\n"
             << "MapType: " << sdev.map_type
             << "  |  Tables: " << sdev.tables.size()
             << "  |  Cylinders: " << static_cast<int>(sdev.system_info.num_cylinders)
             << (src_has_base ? "  |  Includes PC6 Base Fuel" : "");
        if (!sdev.notes.empty() && !sdev.notes[0].text.empty()) {
            info << "\nNotes: " << sdev.notes[0].text;
        }
        if (has_cur) {
            const auto& ct = current_map_.devices[0].tables[current_table_idx_];
            info << "\nCurrent Active Table: " << ct.display_name() << " (" << ct.ny << "x" << ct.nx << ")"
                 << (cur_has_base ? "  [PC6 Base Fuel present]" : "");
        }

        auto* box_info = new Fl_Box(14, 14, DW - 28, 92);
        box_info->box(FL_BORDER_BOX);
        box_info->color(kBgSurface);
        box_info->labelcolor(kTextPrimary);
        box_info->labelfont(FL_COURIER);
        box_info->labelsize(11);
        box_info->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        box_info->copy_label(info.str().c_str());

        auto* ch_src_tbl = new Fl_Choice(138, 120, DW - 152, 26, "Source Table:");
        style_choice(ch_src_tbl);
        int default_src_idx = static_cast<int>(find_default_fuel_table_idx(sdev));
        for (size_t i = 0; i < sdev.tables.size(); ++i) {
            std::string lbl = "[" + std::to_string(i + 1) + "] " + table_stats_label(sdev.tables[i]);
            add_choice_literal(ch_src_tbl, lbl);
        }
        ch_src_tbl->value(default_src_idx);

        auto* ch_mode = new Fl_Choice(138, 156, DW - 152, 26, "Action:");
        style_choice(ch_mode);
        add_choice_literal(ch_mode, "Apply to ALL Fuel/Ign tables (net of base table)");
        add_choice_literal(ch_mode, "Apply to ALL Fuel/Ign tables (resample across G1..G6)");
        add_choice_literal(ch_mode, "Import into active table only (resample onto current RPM/TPS axes)");
        add_choice_literal(ch_mode, "Import into active table only (copy source axes & values)");
        add_choice_literal(ch_mode, "Replace entire map (overwrite all tables & device metadata)");

        int default_mode = 4; // Replace entire map
        if (has_cur && default_import_mode) {
            if (src_has_base && allow_export_copy) {
                default_mode = 4; // Full pre-built PC6 Base+Fuel map: load complete map ready to flash!
            } else if (cur_has_base && !src_has_base) {
                default_mode = 0; // Standalone tune onto PC6 with Base Fuel -> Net of Base across all gears!
            } else {
                default_mode = 1; // Apply across all matching Fuel/Ign tables at once
            }
        }
        ch_mode->value(default_mode);

        auto* chk_clamp_ex = new Fl_Check_Button(138, 192, 260, 24, "Clamp imported cells to EX (+-15% / +-8)");
        chk_clamp_ex->labelcolor(kAccentAmber);
        chk_clamp_ex->labelsize(11);
        chk_clamp_ex->value((enforce_limits_ || default_mode == 0) ? 1 : 0);

        auto* chk_notes = new Fl_Check_Button(410, 192, 196, 24, "Also copy map notes");
        chk_notes->labelcolor(kTextPrimary);
        chk_notes->labelsize(11);
        chk_notes->value(default_mode == 4 ? 1 : 0);

        auto* lbl_hint = new Fl_Box(14, 224, DW - 28, 52,
            "Tip: 'Net of base table' factors out the matching base table [G1..G6] multiplicatively\n"
            "for fuel ((1+Base)*(1+User)-1 = Target) across all gear tables. Full Undo (Ctrl+Z) supported.");
        lbl_hint->labelcolor(kAccentCyan);
        lbl_hint->labelfont(FL_HELVETICA);
        lbl_hint->labelsize(11);
        lbl_hint->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        if (allow_export_copy) {
            auto* btn_exp = new Fl_Button(14, DH - 42, 198, 28, "Save Base Map (.p6m)...");
            style_button(btn_exp, rgb(30, 74, 52));
            btn_exp->callback([](Fl_Widget*, void* u) {
                auto* s = static_cast<DialogState*>(u);
                s->action = 2;
                s->win->hide();
            }, &st);
        }

        auto* btn_cancel = new Fl_Button(DW - 224, DH - 42, 92, 28, "Cancel");
        style_button(btn_cancel);
        btn_cancel->callback([](Fl_Widget*, void* u) {
            auto* s = static_cast<DialogState*>(u);
            s->action = 0;
            s->win->hide();
        }, &st);

        auto* btn_apply = new Fl_Button(DW - 124, DH - 42, 110, 28, "Apply");
        style_button(btn_apply, rgb(37, 74, 128));
        btn_apply->callback([](Fl_Widget*, void* u) {
            auto* s = static_cast<DialogState*>(u);
            s->action = 1;
            s->win->hide();
        }, &st);

        dlg->end();
        dlg->show();
        while (dlg->shown()) Fl::wait();

        int chosen_src = std::max(0, ch_src_tbl->value());
        int chosen_mode = std::max(0, ch_mode->value());
        bool clamp_ex = (chk_clamp_ex->value() != 0);
        bool copy_notes = (chk_notes->value() != 0);
        delete dlg;

        if (st.action == 0) {
            set_status("Cancelled — current table unchanged.");
            return;
        }

        if (st.action == 2) {
            Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
            fc.title("Save FZ6 Base Map (.p6m / .pvm)");
            fc.filter("PC6 Map\t*.p6m\nPCV Map\t*.pvm");
            fc.preset_file("fz6_map.p6m");
            if (fc.show() != 0) return;
            std::string err;
            if (!save_pvm_file(fc.filename(), src_file, err)) {
                fl_alert("Failed to save base map:\n%s", err.c_str());
                return;
            }
            set_status(std::string("Exported FZ6 Base Map to ") + fc.filename() + " (current table unchanged).");
            return;
        }

        // Apply chosen import/replace action
        if (chosen_mode == 4 || !has_cur) {
            current_map_ = src_file;
            current_file_path_ = file_path_if_replaced;
            current_table_idx_ = find_default_fuel_table_idx(current_map_.devices[0]);
            undo_stack_.clear();
            redo_stack_.clear();
            modified_ = file_path_if_replaced.empty();
            sync_map_views();
            set_status("Loaded full map from " + src_name);
            return;
        }

        // Batch or single-table import (with full Undo!)
        push_undo();
        std::string err;
        bool ok = false;
        size_t updated_cnt = 1;
        float f_hi = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.max_fuel_pct() : 15.0f;
        float f_lo = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.min_fuel_pct() : -15.0f;
        float i_hi = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.max_ign_deg()  : 8.0f;
        float i_lo = (connected_ && summary_.ex_cfg.has_limits) ? summary_.ex_cfg.min_ign_deg()  : -8.0f;

        if (chosen_mode == 0 || chosen_mode == 1) {
            ok = apply_table_to_all_matching(sdev, static_cast<size_t>(chosen_src),
                                             current_map_.devices[0],
                                             /*subtract_base_table=*/(chosen_mode == 0),
                                             clamp_ex, f_lo, f_hi, i_lo, i_hi,
                                             &updated_cnt, err);
        } else if (chosen_mode == 2) {
            ok = resample_table_onto(sdev, static_cast<size_t>(chosen_src),
                                     current_map_.devices[0], current_table_idx_,
                                     clamp_ex, err);
        } else {
            ok = replace_table_with_source(sdev, static_cast<size_t>(chosen_src),
                                           current_map_.devices[0], current_table_idx_,
                                           clamp_ex, err);
        }
        if (!ok) {
            undo_stack_.pop_back();
            fl_alert("Import failed:\n%s", err.c_str());
            return;
        }
        if (copy_notes && !sdev.notes.empty()) {
            if (current_map_.devices[0].notes.empty()) current_map_.devices[0].notes.push_back({1, ""});
            current_map_.devices[0].notes[0].text = sdev.notes[0].text;
        }
        modified_ = true;
        if (chosen_mode == 0 || chosen_mode == 1) {
            current_table_idx_ = find_default_fuel_table_idx(current_map_.devices[0]);
        }
        sync_map_views();
        if (chosen_mode == 0) {
            set_status("Applied net-of-BaseFuel '" + sdev.tables[static_cast<size_t>(chosen_src)].display_name() +
                       "' to ALL " + std::to_string(updated_cnt) + " matching table(s) (Ctrl+Z to undo).");
        } else if (chosen_mode == 1) {
            set_status("Applied '" + sdev.tables[static_cast<size_t>(chosen_src)].display_name() +
                       "' to ALL " + std::to_string(updated_cnt) + " matching table(s) (Ctrl+Z to undo).");
        } else {
            set_status(std::string(chosen_mode == 2 ? "Imported & resampled '" : "Imported axes & values from '") +
                       sdev.tables[static_cast<size_t>(chosen_src)].display_name() + "' from " + src_name +
                       " (Ctrl+Z to undo).");
        }
    }

    void open_map_dialog() {
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
        fc.title("Open Power Commander Map (.p6m / .pvm / .djm)");
        fc.filter("Power Commander Maps\t*.{p6m,pvm,djm}");
        if (fc.show() != 0) return;

        PvmFile loaded;
        std::string err;
        if (!load_pvm_file(fc.filename(), loaded, err) || loaded.devices.empty()) {
            fl_alert("Failed to open map:\n%s", err.c_str());
            return;
        }
        // Never blindly clobber the table: let the user choose Import vs Replace!
        show_import_or_load_dialog(loaded, fc.filename(), /*default_import_mode=*/(connected_ || modified_),
                                   /*allow_export_copy=*/false, fc.filename());
    }

    void import_map_dialog() {
        if (current_map_.devices.empty()) return;
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
        fc.title("Import Table / Map (.p6m / .pvm / .djm / .csv)");
        fc.filter("Maps && CSV\t*.{p6m,pvm,djm,csv}\nPower Commander Maps\t*.{p6m,pvm,djm}\nCSV Table\t*.csv");
        if (fc.show() != 0) return;

        std::string path = fc.filename();
        auto ends_with_ci = [](const std::string& s, const std::string& suf) {
            if (s.size() < suf.size()) return false;
            for (size_t i = 0; i < suf.size(); ++i) {
                char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[s.size() - suf.size() + i])));
                char b = static_cast<char>(std::tolower(static_cast<unsigned char>(suf[i])));
                if (a != b) return false;
            }
            return true;
        };

        if (ends_with_ci(path, ".csv")) {
            std::ifstream ifs(path);
            if (!ifs) { fl_alert("Failed to open %s", path.c_str()); return; }
            std::string csv((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            push_undo();
            std::string err;
            if (!import_table_csv(current_map_.devices[0], current_table_idx_, csv, err)) {
                undo_stack_.pop_back();
                fl_alert("CSV import failed:\n%s", err.c_str());
                return;
            }
            modified_ = true;
            sync_map_views();
            set_status("Imported CSV values into active table from " + path + " (Ctrl+Z to undo).");
            return;
        }

        PvmFile loaded;
        std::string err;
        if (!load_pvm_file(path, loaded, err) || loaded.devices.empty()) {
            fl_alert("Failed to load map for import:\n%s", err.c_str());
            return;
        }
        show_import_or_load_dialog(loaded, path, /*default_import_mode=*/true,
                                   /*allow_export_copy=*/false, path);
    }

    static PvmFile load_local_default_or_starter() {
        return load_fz6_base_map();
    }

    void save_map_dialog() {
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        fc.title("Save Power Commander Map (.p6m / .pvm)");
        fc.filter("PC6 Map\t*.p6m\nPCV Map\t*.pvm");
        fc.preset_file(current_file_path_.empty() ? "fz6_tuned.p6m" : current_file_path_.c_str());
        if (fc.show() != 0) return;

        std::string out_path = fc.filename();
        if (out_path.find('.') == std::string::npos) {
            out_path += (fc.filter_value() == 1) ? ".pvm" : ".p6m";
        }
        std::string err;
        if (!save_pvm_file(out_path, current_map_, err)) {
            fl_alert("Failed to save map:\n%s", err.c_str());
            return;
        }
        current_file_path_ = out_path;
        modified_ = false;
        set_status("Saved map to " + current_file_path_);
    }

    void export_p6m_dialog() {
        if (current_map_.devices.empty()) return;
        PvmFile to_export = current_map_;
        to_export.version = (to_export.devices.size() > 1) ? 4 : 5; // Official PC6 .p6m format

        // Check if any user Fuel/Ignition cell exceeds PC6 EX limits (+-15% / +-8 deg)
        bool exceeds_ex = false;
        for (const auto& t : to_export.devices[0].tables) {
            bool is_fuel = (t.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment));
            bool is_ign  = (t.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment));
            for (float v : t.values) {
                if (is_fuel && (v < -15.0f || v > 15.0f)) { exceeds_ex = true; break; }
                if (is_ign  && (v < -8.0f  || v > 8.0f))  { exceeds_ex = true; break; }
            }
            if (exceeds_ex) break;
        }
        if (exceeds_ex) {
            int r = fl_choice(
                "Some user Fuel/Ignition cells exceed Dynojet Power Core's PC6 EX limits (+-15%% / +-8 deg).\n\n"
                "Clamp user Fuel/Ignition tables to +-15%% / +-8 deg in the exported .p6m\n"
                "(keeps other tables untouched and prevents Power Core import warnings)?",
                "Cancel", "Clamp to +-15%% / +-8", "Export Unclamped");
            if (r == 0) return;
            if (r == 1) {
                for (auto& t : to_export.devices[0].tables) {
                    if (t.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment)) {
                        for (float& v : t.values) v = std::clamp(v, -15.0f, 15.0f);
                    } else if (t.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)) {
                        for (float& v : t.values) v = std::clamp(v, -8.0f, 8.0f);
                    }
                }
            }
        }

        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        fc.title("Export PC6 .p6m for Dynojet Power Core");
        fc.filter("PC6 Map (Power Core)\t*.p6m");
        fc.preset_file("fz6_powercore.p6m");
        if (fc.show() != 0) return;

        std::string out_path = fc.filename();
        if (out_path.size() < 4 || out_path.substr(out_path.size() - 4) != ".p6m") {
            out_path += ".p6m";
        }
        std::string err;
        if (!save_pvm_file(out_path, to_export, err)) {
            fl_alert("Failed to export .p6m:\n%s", err.c_str());
            return;
        }
        set_status("Exported Power Core-compatible .p6m to " + out_path);
    }

    void open_base_map_dialog() {
        std::string src_label;
        PvmFile base_map = load_fz6_base_map(&src_label);
        show_import_or_load_dialog(base_map, src_label, /*default_import_mode=*/true,
                                   /*allow_export_copy=*/true, "");
    }

    void load_compare_dialog() {
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
        fc.title("Open Baseline Map for Diff Compare (.p6m / .pvm / .djm)");
        fc.filter("Power Commander Maps\t*.{p6m,pvm,djm}");
        if (fc.show() != 0) return;

        PvmFile loaded;
        std::string err;
        if (!load_pvm_file(fc.filename(), loaded, err) || loaded.devices.empty()) {
            fl_alert("Failed to load compare map:\n%s", err.c_str());
            return;
        }
        compare_map_ = std::move(loaded);
        has_compare_map_ = true;
        show_diff_ = true;
        chk_diff_->value(1);
        sync_map_views();
        set_status(std::string("Comparing against ") + fc.filename());
    }

    void export_csv_dialog() {
        if (current_map_.devices.empty()) return;
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        fc.title("Export Active Table as CSV");
        fc.filter("CSV File\t*.csv");
        fc.preset_file("table.csv");
        if (fc.show() != 0) return;

        std::ofstream ofs(fc.filename());
        if (!ofs) {
            fl_alert("Failed to open %s for writing.", fc.filename());
            return;
        }
        ofs << export_table_csv(current_map_.devices[0], current_table_idx_);
        set_status(std::string("Exported table CSV to ") + fc.filename());
    }

    // ========================================================================
    // Live Telemetry Polling & CSV Logging
    // ========================================================================

    void toggle_csv_log() {
        if (csv_logging_) {
            stop_csv_log();
            return;
        }
        Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        fc.title("Start Live Telemetry CSV Log");
        fc.filter("CSV Log\t*.csv");
        fc.preset_file("fz6_telemetry.csv");
        if (fc.show() != 0) return;

        csv_log_.open(fc.filename());
        if (!csv_log_) {
            fl_alert("Could not create CSV log file.");
            return;
        }
        csv_log_ << "timestamp_ms,rpm,tps_pct,tps_v,fuel_adj_pct,afr,lambda,duty_in_pct,duty_out_pct,gear,temp_c,batt_v\n";
        csv_logging_ = true;
        csv_samples_ = 0;
        btn_csv_log_->label("Stop CSV Log");
        btn_csv_log_->color(kAccentRed);
        set_status(std::string("Logging telemetry to ") + fc.filename());
    }

    void stop_csv_log() {
        if (csv_logging_) {
            csv_log_.close();
            csv_logging_ = false;
            if (btn_csv_log_) {
                btn_csv_log_->label("Start CSV Log...");
                btn_csv_log_->color(rgb(30, 74, 52));
                btn_csv_log_->redraw();
            }
        }
    }

    static void poll_timer_cb(void* data) {
        auto* self = static_cast<StudioWindow*>(data);
        self->poll_telemetry();
        Fl::repeat_timeout(0.10, poll_timer_cb, data);
    }

    void poll_telemetry() {
        if (!connected_ || !client_ || telem_paused_) return;

        LiveTelemetry t;
        std::string err;
        if (!client_->read_live_telemetry(t, err)) {
            return;
        }
        last_telem_ = t;

        // Update live operating cell on Map Table & 3D Surface
        map_table_->set_live_point(true, t.rpm, t.tps);
        surface_3d_->set_live_point(true, t.rpm, t.tps, t.fuel_adj);

        // Update bottom status bar ticker
        char tick[160];
        std::snprintf(tick, sizeof(tick),
                      "RPM: %.0f | TPS: %.1f%% | AFR: %.1f | Fuel: %+.1f%% | G%d",
                      t.rpm, t.tps, t.afr0, t.fuel_adj, t.gear);
        status_right_->copy_label(tick);

        // Update TPS live voltage readout on Device tab
        char tps_buf[80];
        std::snprintf(tps_buf, sizeof(tps_buf), "Live TPS: %.2f V  (%.1f%%)", t.tps_volts, t.tps);
        lbl_tps_live_->copy_label(tps_buf);

        // Update Telemetry Gauges & Strip Chart
        char vbuf[48], sbuf[64];

        std::snprintf(vbuf, sizeof(vbuf), "%.0f", t.rpm);
        g_rpm_->set_value(t.rpm, vbuf, "Yamaha FZ6 Redline: 14,000");

        std::snprintf(vbuf, sizeof(vbuf), "%.1f%%", t.tps);
        std::snprintf(sbuf, sizeof(sbuf), "Sensor: %.2f V", t.tps_volts);
        g_tps_->set_value(t.tps, vbuf, sbuf);

        std::snprintf(vbuf, sizeof(vbuf), "%+.1f%%", t.fuel_adj);
        g_fuel_->set_value(t.fuel_adj, vbuf, "Active PC6 Trim");

        std::snprintf(vbuf, sizeof(vbuf), "%.2f", t.afr0);
        std::snprintf(sbuf, sizeof(sbuf), "Lambda: %.2f  Target: %.1f", t.lambda0, t.target_afr0);
        g_afr_->set_value(t.afr0, vbuf, sbuf);

        std::snprintf(vbuf, sizeof(vbuf), "%.1f%%", t.duty_out);
        std::snprintf(sbuf, sizeof(sbuf), "In: %.1f%% -> Out: %.1f%%", t.duty_in, t.duty_out);
        g_duty_->set_value(t.duty_out, vbuf, sbuf);

        std::snprintf(vbuf, sizeof(vbuf), t.gear > 0 ? "%d" : "N", t.gear);
        std::snprintf(sbuf, sizeof(sbuf), "Active Map Slot: #%d", t.map_position);
        g_gear_->set_value(static_cast<float>(t.gear), vbuf, sbuf);

        std::snprintf(vbuf, sizeof(vbuf), "%.0f C", t.engine_temp);
        g_temp_->set_value(t.engine_temp, vbuf, "Engine Coolant");

        std::snprintf(vbuf, sizeof(vbuf), "%.1f V", t.battery_volts);
        std::snprintf(sbuf, sizeof(sbuf), "PC6 CPU: %.0f%% | Errors: %d", t.cpu_load, t.error_count);
        g_batt_->set_value(t.battery_volts, vbuf, sbuf);

        TelemetrySample s;
        s.rpm = t.rpm;
        s.tps = t.tps;
        s.afr = t.afr0;
        s.fuel_adj = t.fuel_adj;
        s.duty_out = t.duty_out;
        strip_chart_->push_sample(s);

        if (csv_logging_ && csv_log_.is_open()) {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
            csv_log_ << ms << "," << t.rpm << "," << t.tps << "," << t.tps_volts << ","
                     << t.fuel_adj << "," << t.afr0 << "," << t.lambda0 << ","
                     << t.duty_in << "," << t.duty_out << "," << t.gear << ","
                     << t.engine_temp << "," << t.battery_volts << "\n";
            ++csv_samples_;
        }

        char cbuf[96];
        std::snprintf(cbuf, sizeof(cbuf), "Poll Rate: 10 Hz | Buffered: %zu%s",
                      strip_chart_->sample_count(),
                      csv_logging_ ? " | CSV RECORDING" : "");
        lbl_telem_count_->copy_label(cbuf);
    }

    // ========================================================================
    // Debug: Wire Trace & Memory Inspector
    // ========================================================================

    void refresh_wire_log() {
        if (!session_) {
            wire_buf_->text("Not connected. Connect to a PC6 or Simulator to capture UsbV3 HID packets.");
            return;
        }
        auto log = session_->get_wire_log();
        std::ostringstream oss;
        oss << "DIR  ROUTE       CMD              LEN   PAYLOAD PREVIEW\n"
            << "-------------------------------------------------------------------------------------\n";
        // Show most recent 80 packets
        size_t start = log.size() > 80 ? log.size() - 80 : 0;
        for (size_t i = start; i < log.size(); ++i) {
            const auto& e = log[i];
            char line[256];
            std::snprintf(line, sizeof(line), "%-3s  0x%08X  %-15s  %4u  %s\n",
                          e.tx ? "TX" : "RX",
                          static_cast<uint32_t>(e.route),
                          cmd_name(e.command).c_str(),
                          e.length,
                          e.hex_preview.c_str());
            oss << line;
        }
        wire_buf_->text(oss.str().c_str());
        wire_disp_->scroll(wire_buf_->count_lines(0, wire_buf_->length()), 0);
    }

    void read_raw_memory() {
        if (!connected_ || !client_) {
            mem_buf_->text("Connect to a PC6 or Simulator first.");
            return;
        }
        uint32_t addr = static_cast<uint32_t>(std::strtoul(inp_mem_addr_->value(), nullptr, 0));
        size_t len = static_cast<size_t>(std::max(1, std::min(4096, std::atoi(inp_mem_len_->value()))));
        std::vector<uint8_t> data;
        std::string err;
        if (!client_->read_memory(addr, len, data, err)) {
            mem_buf_->text(("Read failed: " + err).c_str());
            return;
        }

        std::ostringstream oss;
        for (size_t off = 0; off < data.size(); off += 16) {
            char hdr[32];
            std::snprintf(hdr, sizeof(hdr), "0x%08X: ", addr + static_cast<uint32_t>(off));
            oss << hdr;
            for (size_t i = 0; i < 16; ++i) {
                if (off + i < data.size()) {
                    char hb[4];
                    std::snprintf(hb, sizeof(hb), "%02X ", data[off + i]);
                    oss << hb;
                } else {
                    oss << "   ";
                }
                if (i == 7) oss << " ";
            }
            oss << " |";
            for (size_t i = 0; i < 16 && off + i < data.size(); ++i) {
                uint8_t ch = data[off + i];
                oss << ((ch >= 32 && ch <= 126) ? static_cast<char>(ch) : '.');
            }
            oss << "|\n";
        }
        mem_buf_->text(oss.str().c_str());
        refresh_wire_log();
    }
};

} // namespace

int run_fltk_studio(const GuiLaunchOptions& opts) {
    apply_dark_theme();
    auto win = std::make_unique<StudioWindow>(opts);
    win->show();
    return Fl::run();
}

} // namespace openpc6
