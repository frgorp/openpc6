#include "firmware_inspector.hpp"
#include "gui_theme.hpp"
#include <FL/Fl.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Tile.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace openpc6::ui {

namespace {

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
int32_t rdi32(const uint8_t* p) { return static_cast<int32_t>(rd32(p)); }

std::string hex32(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "0x%06X", v);
    return b;
}

std::string trim_ascii(const uint8_t* p, size_t n) {
    size_t len = 0;
    while (len < n && p[len] != 0 && p[len] != 0xFF) ++len;
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\r' || p[len - 1] == '\n')) --len;
    return std::string(reinterpret_cast<const char*>(p), len);
}

std::string escape_browser_text(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '@') out += "@@";
        else out += c;
    }
    return out;
}

void style_btn(Fl_Button* b, Fl_Color bg = kBgElevated, Fl_Color fg = kTextPrimary) {
    b->box(FL_ROUND_UP_BOX);
    b->down_box(FL_ROUND_DOWN_BOX);
    b->color(bg);
    b->labelcolor(fg);
    b->labelfont(FL_HELVETICA_BOLD);
    b->labelsize(11);
}

} // namespace

// ============================================================================
// HexDissectorWidget
// ============================================================================

HexDissectorWidget::HexDissectorWidget(int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H) {
    box(FL_BORDER_BOX);
    color(kBgInput);

    vscroll_ = new Fl_Scrollbar(X + W - 16, Y + 26, 15, std::max(20, H - 27));
    vscroll_->type(FL_VERTICAL);
    vscroll_->color(kBgSurface);
    vscroll_->selection_color(kBgElevated);
    vscroll_->callback(scroll_cb, this);

    end();
}

void HexDissectorWidget::set_data(const std::vector<uint8_t>* bytes, const std::vector<ColorSpan>* spans) {
    bytes_ = bytes;
    spans_ = spans;
    top_row_ = 0;
    sel_start_ = 0;
    sel_len_ = 0;
    update_scrollbar();
    redraw();
}

void HexDissectorWidget::set_selection(uint32_t offset, uint32_t length) {
    sel_start_ = offset;
    sel_len_ = length;
    scroll_to_offset(offset);
    redraw();
}

void HexDissectorWidget::scroll_to_offset(uint32_t offset) {
    if (!bytes_ || bytes_->empty()) return;
    int total_rows = static_cast<int>((bytes_->size() + 15) / 16);
    int vis_rows = std::max(1, (h() - 32) / 17);
    int target_row = static_cast<int>(offset / 16);
    top_row_ = std::max(0, std::min(std::max(0, total_rows - vis_rows), target_row - 3));
    vscroll_->value(top_row_, vis_rows, 0, total_rows);
}

void HexDissectorWidget::update_scrollbar() {
    int total_rows = (bytes_ && !bytes_->empty()) ? static_cast<int>((bytes_->size() + 15) / 16) : 1;
    int vis_rows = std::max(1, (h() - 32) / 17);
    top_row_ = std::max(0, std::min(std::max(0, total_rows - vis_rows), top_row_));
    vscroll_->value(top_row_, vis_rows, 0, total_rows);
    vscroll_->linesize(3);
}

void HexDissectorWidget::resize(int X, int Y, int W, int H) {
    Fl_Group::resize(X, Y, W, H);
    vscroll_->resize(X + W - 16, Y + 26, 15, std::max(20, H - 27));
    update_scrollbar();
}

void HexDissectorWidget::scroll_cb(Fl_Widget*, void* u) {
    auto* self = static_cast<HexDissectorWidget*>(u);
    self->top_row_ = self->vscroll_->value();
    self->redraw();
}

Fl_Color HexDissectorWidget::region_bg_for(uint32_t addr) const {
    if (!spans_) return 0;
    // Last matching span wins (more specific structs override broader sector tints)
    Fl_Color found = 0;
    for (const auto& sp : *spans_) {
        if (addr >= sp.start && addr < sp.end) found = sp.bg;
    }
    return found;
}

void HexDissectorWidget::draw() {
    fl_push_clip(x(), y(), w(), h());

    // Background & border
    fl_color(kBgInput);
    fl_rectf(x(), y(), w(), h());
    fl_color(kBorder);
    fl_rect(x(), y(), w(), h());

    // Header strip
    fl_color(kBgElevated);
    fl_rectf(x() + 1, y() + 1, w() - 2, 24);
    fl_color(kBorder);
    fl_xyline(x() + 1, y() + 25, x() + w() - 2);

    fl_font(FL_COURIER_BOLD, 11);
    fl_color(kTextMuted);
    fl_draw("OFFSET    00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F   ASCII",
            x() + 8, y() + 1, w() - 24, 24, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    if (!bytes_ || bytes_->empty()) {
        fl_font(FL_HELVETICA, 12);
        fl_color(kTextMuted);
        fl_draw("Open a dumped PC6 .bin file or click 'Read Live Flash' to inspect Flash layout (Read-Only).",
                x() + 12, y() + 28, w() - 36, h() - 32, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
        draw_children();
        fl_pop_clip();
        return;
    }

    const int row_h = 17;
    const int vis_rows = std::max(1, (h() - 30) / row_h);
    const int total_rows = static_cast<int>((bytes_->size() + 15) / 16);

    fl_font(FL_COURIER, 12);
    const int cw = static_cast<int>(fl_width("0"));
    const int x_addr = x() + 8;
    const int x_hex = x_addr + cw * 10;
    const int x_asc = x_hex + cw * 51;

    for (int i = 0; i < vis_rows; ++i) {
        int row = top_row_ + i;
        if (row >= total_rows) break;
        uint32_t base = static_cast<uint32_t>(row) * 16u;
        int ry = y() + 28 + i * row_h;

        // Subtle alternating row stripe
        if (row % 2 == 1) {
            fl_color(rgb(18, 22, 29));
            fl_rectf(x() + 1, ry, w() - 18, row_h);
        }

        // Offset column
        char abuf[16];
        std::snprintf(abuf, sizeof(abuf), "%08X:", base);
        fl_font(FL_COURIER_BOLD, 12);
        fl_color(kTextDim);
        fl_draw(abuf, x_addr, ry + 13);

        // 16 bytes hex + ASCII
        fl_font(FL_COURIER, 12);
        for (int b = 0; b < 16; ++b) {
            uint32_t addr = base + static_cast<uint32_t>(b);
            if (addr >= bytes_->size()) break;
            uint8_t val = (*bytes_)[addr];

            int bx = x_hex + b * (cw * 3) + (b >= 8 ? cw : 0);
            int ax = x_asc + b * cw;

            bool is_sel = (sel_len_ > 0 && addr >= sel_start_ && addr < sel_start_ + sel_len_);
            Fl_Color reg_bg = region_bg_for(addr);

            if (is_sel) {
                fl_color(kAccentBlue);
                fl_rectf(bx - 1, ry + 1, cw * 2 + 2, row_h - 1);
                fl_rectf(ax, ry + 1, cw, row_h - 1);
            } else if (reg_bg != 0) {
                fl_color(reg_bg);
                fl_rectf(bx - 1, ry + 1, cw * 2 + 2, row_h - 1);
                fl_rectf(ax, ry + 1, cw, row_h - 1);
            }

            char hbuf[4];
            std::snprintf(hbuf, sizeof(hbuf), "%02X", val);
            fl_color(is_sel ? rgb(255, 255, 255) : (val == 0xFF ? kTextDim : kTextPrimary));
            fl_draw(hbuf, bx, ry + 13);

            char ch[2] = {(val >= 32 && val <= 126) ? static_cast<char>(val) : '.', '\0'};
            fl_color(is_sel ? rgb(255, 255, 255) : (val >= 32 && val <= 126 ? kAccentGreen : kTextDim));
            fl_draw(ch, ax, ry + 13);
        }
    }

    draw_children();
    fl_pop_clip();
}

int HexDissectorWidget::handle(int event) {
    if (event == FL_MOUSEWHEEL && bytes_ && !bytes_->empty()) {
        int dy = Fl::event_dy();
        int total_rows = static_cast<int>((bytes_->size() + 15) / 16);
        int vis_rows = std::max(1, (h() - 32) / 17);
        top_row_ = std::max(0, std::min(std::max(0, total_rows - vis_rows), top_row_ + dy * 4));
        vscroll_->value(top_row_, vis_rows, 0, total_rows);
        redraw();
        return 1;
    }
    if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE && bytes_ && !bytes_->empty()) {
        int mx = Fl::event_x();
        int my = Fl::event_y();
        if (mx < x() + w() - 16 && my >= y() + 28) {
            const int row_h = 17;
            int row = top_row_ + (my - (y() + 28)) / row_h;
            if (row >= 0) {
                fl_font(FL_COURIER, 12);
                const int cw = std::max(1, static_cast<int>(fl_width("0")));
                const int x_addr = x() + 8;
                const int x_hex = x_addr + cw * 10;
                const int x_asc = x_hex + cw * 51;
                int col = -1;
                if (mx >= x_hex && mx < x_asc - cw) {
                    int rel = mx - x_hex;
                    for (int b = 0; b < 16; ++b) {
                        int bx = b * (cw * 3) + (b >= 8 ? cw : 0);
                        if (rel >= bx - 2 && rel < bx + cw * 3) { col = b; break; }
                    }
                } else if (mx >= x_asc && mx < x_asc + cw * 16) {
                    col = (mx - x_asc) / cw;
                }
                if (col >= 0 && col < 16) {
                    uint32_t addr = static_cast<uint32_t>(row) * 16u + static_cast<uint32_t>(col);
                    if (addr < bytes_->size() && on_byte_clicked) {
                        on_byte_clicked(addr);
                        return 1;
                    }
                }
            }
        }
    }
    return Fl_Group::handle(event);
}

// ============================================================================
// FirmwareInspectorPanel (Read-Only Wireshark-Style Dissector)
// ============================================================================

FirmwareInspectorPanel::FirmwareInspectorPanel(int X, int Y, int W, int H, const char* L)
    : Fl_Group(X, Y, W, H, L) {
    color(kBgWindow);
    labelcolor(kTextPrimary);

    const int pad = 8;

    // Top control bar
    auto* bar = new Fl_Group(X + pad, Y + pad, W - pad * 2, 30);
    bar->box(FL_FLAT_BOX);
    bar->color(kBgSurface);

    auto* btn_open = new Fl_Button(X + pad + 6, Y + pad + 3, 146, 24, "Open Flash .bin...");
    style_btn(btn_open);
    btn_open->callback([](Fl_Widget*, void* u) {
        static_cast<FirmwareInspectorPanel*>(u)->open_bin_dialog();
    }, this);

    auto* btn_live = new Fl_Button(X + pad + 158, Y + pad + 3, 152, 24, "Read Live Flash");
    style_btn(btn_live, rgb(30, 74, 52));
    btn_live->callback([](Fl_Widget*, void* u) {
        auto* self = static_cast<FirmwareInspectorPanel*>(u);
        if (self->on_read_live_flash) self->on_read_live_flash();
    }, this);

    lbl_summary_ = new Fl_Box(X + pad + 320, Y + pad + 3, W - pad * 2 - 328, 24,
                              "Read-Only Wireshark-Style Firmware Dissector | Load a Flash dump or read from PC6");
    lbl_summary_->labelcolor(kAccentCyan);
    lbl_summary_->labelfont(FL_COURIER_BOLD);
    lbl_summary_->labelsize(11);
    lbl_summary_->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);

    bar->resizable(lbl_summary_);
    bar->end();

    // Split view: Dissected Structure Tree (left) + Highlighted Hex View (right)
    int body_y = Y + pad * 2 + 30;
    int body_h = std::max(200, H - pad * 4 - 58);
    int left_w = static_cast<int>((W - pad * 2) * 0.44f);
    int right_w = (W - pad * 2) - left_w;

    auto* tile = new Fl_Tile(X + pad, body_y, W - pad * 2, body_h);

    tree_browser_ = new Fl_Hold_Browser(X + pad, body_y, left_w, body_h);
    tree_browser_->box(FL_BORDER_BOX);
    tree_browser_->color(kBgSurface);
    tree_browser_->textcolor(kTextPrimary);
    tree_browser_->selection_color(kAccentBlue);
    tree_browser_->textfont(FL_COURIER);
    tree_browser_->textsize(11);
    tree_browser_->callback([](Fl_Widget*, void* u) {
        static_cast<FirmwareInspectorPanel*>(u)->on_field_selected();
    }, this);

    hex_view_ = new HexDissectorWidget(X + pad + left_w, body_y, right_w, body_h);
    hex_view_->on_byte_clicked = [this](uint32_t addr) { on_hex_byte_clicked(addr); };

    tile->end();

    // Bottom selected-field detail strip
    int det_y = body_y + body_h + pad;
    lbl_field_detail_ = new Fl_Box(X + pad, det_y, W - pad * 2, 26,
                                   "Select any structure or field on the left to highlight its exact bytes in the Flash dump (Read-Only).");
    lbl_field_detail_->box(FL_BORDER_BOX);
    lbl_field_detail_->color(kBgSurface);
    lbl_field_detail_->labelcolor(kAccentAmber);
    lbl_field_detail_->labelfont(FL_COURIER_BOLD);
    lbl_field_detail_->labelsize(11);
    lbl_field_detail_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    resizable(tile);
    end();
}

void FirmwareInspectorPanel::open_bin_dialog() {
    Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
    fc.title("Open Dumped PC6 Flash Binary (.bin)");
    fc.filter("Flash Binary\t*.bin");
    if (fc.show() != 0) return;

    std::ifstream ifs(fc.filename(), std::ios::binary);
    if (!ifs) {
        fl_alert("Failed to open %s", fc.filename());
        return;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        fl_alert("File is empty.");
        return;
    }
    load_image(std::move(bytes), fc.filename());
}

void FirmwareInspectorPanel::load_image(std::vector<uint8_t> image, const std::string& source_label) {
    image_ = std::move(image);
    dissect_image();
    hex_view_->set_data(&image_, &spans_);

    std::ostringstream sum;
    sum << source_label << " | " << (image_.size() / 1024) << " KB | "
        << fields_.size() << " dissected fields (Read-Only)";
    lbl_summary_->copy_label(sum.str().c_str());

    if (!fields_.empty()) {
        // Default selection: highlight DefaultAddressTable (or first field) so hex view starts on structured data
        size_t def_idx = 0;
        for (size_t i = 0; i < fields_.size(); ++i) {
            if (fields_[i].region_name.find("EX Compliance") != std::string::npos ||
                fields_[i].region_name.find("DefaultAddressTable") != std::string::npos) {
                def_idx = i;
                if (fields_[i].region_name.find("DefaultAddressTable") != std::string::npos) break;
            }
        }
        select_field_index(def_idx);
    }
}

void FirmwareInspectorPanel::select_field_index(size_t idx) {
    if (idx >= fields_.size()) return;
    tree_browser_->select(static_cast<int>(idx + 1));
    tree_browser_->make_visible(static_cast<int>(idx + 1));
    on_field_selected();
}

void FirmwareInspectorPanel::dissect_image() {
    fields_.clear();
    spans_.clear();
    tree_browser_->clear();

    const size_t sz = image_.size();
    auto has = [&](uint32_t off, uint32_t len) -> bool {
        return static_cast<uint64_t>(off) + len <= sz;
    };

    // Subtle background tints per Flash region
    const Fl_Color kTintBoot = rgb(58, 26, 30);
    const Fl_Color kTintDdat = rgb(20, 56, 72);
    const Fl_Color kTintMfg  = rgb(56, 32, 72);
    const Fl_Color kTintRO   = rgb(68, 48, 20);
    const Fl_Color kTintRW   = rgb(22, 60, 42);
    const Fl_Color kTintApp  = rgb(22, 34, 56);

    auto add_hdr = [&](const std::string& name, uint32_t off, uint32_t len, Fl_Color tint) {
        if (len > 0 && has(off, len)) spans_.push_back({off, off + len, tint});
        DissectedField f;
        f.label = "[" + hex32(off) + "] " + name + " (" + std::to_string(len) + " B)";
        f.region_name = name;
        f.type_desc = "Struct / Region";
        f.value_str = hex32(off) + " .. " + hex32(off + (len > 0 ? len - 1 : 0));
        f.offset = off;
        f.length = len;
        f.tint = tint;
        f.is_header = true;
        fields_.push_back(f);
        tree_browser_->add(("@b" + escape_browser_text(f.label)).c_str());
    };

    auto add_field = [&](const std::string& reg, const std::string& name, const std::string& type,
                         const std::string& val, uint32_t off, uint32_t len, Fl_Color tint) {
        DissectedField f;
        f.label = "   |- " + name + " = " + val;
        f.region_name = reg;
        f.type_desc = type;
        f.value_str = val;
        f.offset = off;
        f.length = len;
        f.tint = tint;
        fields_.push_back(f);
        tree_browser_->add(escape_browser_text(f.label).c_str());
    };

    // 1. Bootloader region (Sectors 0..5, < 0x6000)
    if (sz >= 0x5000) {
        add_hdr("Bootloader Code (Protected RO Sectors 0..4)", 0x00000, 0x5000, kTintBoot);
    }

    // 2. DefaultAddressTable @ 0x005000 (24B)
    uint32_t rw_tbl = 0, ro_tbl = 0;
    if (has(0x5000, 24)) {
        const uint8_t* p = &image_[0x5000];
        uint32_t tbl_list = rd32(p + 4);
        uint32_t ex_list  = rd32(p + 8);
        uint32_t fram_tbl = rd32(p + 12);
        rw_tbl = rd32(p + 16);
        ro_tbl = rd32(p + 20);

        add_hdr("DefaultAddressTable (Sector 5)", 0x5000, 24, kTintDdat);
        add_field("DefaultAddressTable", "Size",                   "uint32 LE", std::to_string(rd32(p + 0)), 0x5000, 4, kTintDdat);
        add_field("DefaultAddressTable", "TableListAddress",       "uint32 LE", hex32(tbl_list), 0x5004, 4, kTintDdat);
        add_field("DefaultAddressTable", "ExemptTableListAddress", "uint32 LE", hex32(ex_list),  0x5008, 4, kTintDdat);
        add_field("DefaultAddressTable", "FramAddressTable",       "uint32 LE", hex32(fram_tbl), 0x500C, 4, kTintDdat);
        add_field("DefaultAddressTable", "RWFlashAddressTable",    "uint32 LE", hex32(rw_tbl),   0x5010, 4, kTintDdat);
        add_field("DefaultAddressTable", "ROFlashAddressTable",    "uint32 LE", hex32(ro_tbl),   0x5014, 4, kTintDdat);
    }

    // 3. Manufacturing GUID + Serial @ 0x006100 (32B)
    if (has(0x6100, 32)) {
        const uint8_t* p = &image_[0x6100];
        std::ostringstream gs;
        gs << std::hex << std::setfill('0');
        for (int i = 0; i < 16; ++i) gs << std::setw(2) << static_cast<int>(p[i]);
        add_hdr("Manufacturing (GUID & Serial)", 0x6100, 32, kTintMfg);
        add_field("Manufacturing", "Device GUID",   "byte[16]",  gs.str(),             0x6100, 16, kTintMfg);
        add_field("Manufacturing", "Serial Number", "ASCII[16]", trim_ascii(p + 16, 16), 0x6110, 16, kTintMfg);
    }

    // 4. ROFlashAddressTable -> SystemInfo + EX
    if (ro_tbl > 0 && has(ro_tbl, 20)) {
        const uint8_t* p = &image_[ro_tbl];
        uint32_t ro_sz = rd32(p);
        if (ro_sz == 0 || ro_sz > 20) ro_sz = 20;
        uint32_t sys_addr = ro_sz >= 8  ? rd32(p + 4)  : 0;
        uint32_t ex_addr  = ro_sz >= 20 ? rd32(p + 16) : 0;

        add_hdr("ROFlashAddressTable", ro_tbl, ro_sz, kTintRO);
        add_field("ROFlashAddressTable", "Size",              "uint32 LE", std::to_string(ro_sz), ro_tbl, 4, kTintRO);
        if (ro_sz >= 8)  add_field("ROFlashAddressTable", "SystemInfoAddr",    "uint32 LE", hex32(sys_addr), ro_tbl + 4, 4, kTintRO);
        if (ro_sz >= 20) add_field("ROFlashAddressTable", "EXConfigAddr",      "uint32 LE", hex32(ex_addr),  ro_tbl + 16, 4, kTintRO);

        if (sys_addr > 0 && has(sys_addr, 23)) {
            const uint8_t* s = &image_[sys_addr];
            add_hdr("ROFlash: SystemInfo", sys_addr, 23, kTintRO);
            add_field("SystemInfo", "NumChannels",  "uint8", std::to_string(s[4]), sys_addr + 4, 1, kTintRO);
            add_field("SystemInfo", "NumCylinders", "uint8", std::to_string(s[5]), sys_addr + 5, 1, kTintRO);
            add_field("SystemInfo", "NumGears",     "uint8", std::to_string(s[6]), sys_addr + 6, 1, kTintRO);
            char cbuf[64];
            std::snprintf(cbuf, sizeof(cbuf), "[%u,%u,%u,%u]", s[7], s[8], s[9], s[10]);
            add_field("SystemInfo", "AssocCylinders", "uint8[4]", cbuf, sys_addr + 7, 4, kTintRO);
            std::snprintf(cbuf, sizeof(cbuf), "[%u,%u,%u,%u]", s[11], s[12], s[13], s[14]);
            add_field("SystemInfo", "ChannelTypes",   "uint8[4]", cbuf, sys_addr + 11, 4, kTintRO);
        }

        if (ex_addr > 0 && has(ex_addr, 38)) {
            const uint8_t* e = &image_[ex_addr];
            uint32_t esz = rd32(e);
            if (esz == 0 || esz > 38) esz = 38;
            add_hdr("ROFlash: EX Compliance Config (Read-Only)", ex_addr, esz, kTintRO);
            char fbuf[32];
            add_field("EX Config", "Size", "uint32 LE", std::to_string(esz), ex_addr, 4, kTintRO);
            if (esz >= 8)  { std::snprintf(fbuf, sizeof(fbuf), "%.1f%%", rd32(e + 4) / 10.0f); add_field("EX Config", "MinTPS", "uint32 / 10", fbuf, ex_addr + 4, 4, kTintRO); }
            if (esz >= 12) { std::snprintf(fbuf, sizeof(fbuf), "%.1f%%", rd32(e + 8) / 10.0f); add_field("EX Config", "MaxTPS", "uint32 / 10", fbuf, ex_addr + 8, 4, kTintRO); }
            if (esz >= 16) add_field("EX Config", "MinRPM", "uint32 LE", std::to_string(rd32(e + 12)), ex_addr + 12, 4, kTintRO);
            if (esz >= 20) add_field("EX Config", "MaxRPM", "uint32 LE", std::to_string(rd32(e + 16)), ex_addr + 16, 4, kTintRO);
            if (esz >= 22) { std::snprintf(fbuf, sizeof(fbuf), "0x%04X", rd16(e + 20)); add_field("EX Config", "Flags", "uint16 LE", fbuf, ex_addr + 20, 2, kTintRO); }
            auto fmt_ex = [](int32_t raw, const char* unit) {
                char b[64];
                if (raw > 100 || raw < -100) {
                    std::snprintf(b, sizeof(b), "%+.2f%s (raw %d)", raw / 100.0f, unit, raw);
                } else {
                    std::snprintf(b, sizeof(b), "%+d%s", raw, unit);
                }
                return std::string(b);
            };
            if (esz >= 26) add_field("EX Config", "MaxFuelChange", "int32 / 100", fmt_ex(rdi32(e + 22), "%"),    ex_addr + 22, 4, kTintRO);
            if (esz >= 30) add_field("EX Config", "MinFuelChange", "int32 / 100", fmt_ex(rdi32(e + 26), "%"),    ex_addr + 26, 4, kTintRO);
            if (esz >= 34) add_field("EX Config", "MaxIgnChange",  "int32 / 100", fmt_ex(rdi32(e + 30), " deg"), ex_addr + 30, 4, kTintRO);
            if (esz >= 38) add_field("EX Config", "MinIgnChange",  "int32 / 100", fmt_ex(rdi32(e + 34), " deg"), ex_addr + 34, 4, kTintRO);
        }
    }

    // 5. RWFlashAddressTable -> Device Config
    if (rw_tbl > 0 && has(rw_tbl, 20)) {
        const uint8_t* p = &image_[rw_tbl];
        uint32_t rwsz = rd32(p);
        if (rwsz == 0 || rwsz > 20) rwsz = 20;
        uint32_t dev_addr = rwsz >= 8 ? rd32(p + 4) : 0;

        add_hdr("RWFlashAddressTable", rw_tbl, rwsz, kTintRW);
        add_field("RWFlashAddressTable", "Size",             "uint32 LE", std::to_string(rwsz), rw_tbl, 4, kTintRW);
        if (rwsz >= 8) add_field("RWFlashAddressTable", "DeviceConfigAddr", "uint32 LE", hex32(dev_addr), rw_tbl + 4, 4, kTintRW);

        if (dev_addr > 0 && has(dev_addr, 24)) {
            const uint8_t* d = &image_[dev_addr];
            add_hdr("RWFlash: Device Config", dev_addr, 24, kTintRW);
            char fbuf[32];
            add_field("Device Config", "RpmSource",          "uint8", std::to_string(d[4]), dev_addr + 4, 1, kTintRW);
            add_field("Device Config", "DefaultMapPosition", "uint8", std::to_string(d[5]), dev_addr + 5, 1, kTintRW);
            add_field("Device Config", "DualSlopeThreshold", "uint8", std::to_string(d[6]), dev_addr + 6, 1, kTintRW);
            add_field("Device Config", "DualSlopeStepSize",  "uint8", std::to_string(d[7]), dev_addr + 7, 1, kTintRW);
            std::snprintf(fbuf, sizeof(fbuf), "%+.2f%%", rdi32(d + 8) / 100.0f);
            add_field("Device Config", "MaxFuelEnrichment",  "int32 / 100", fbuf, dev_addr + 8, 4, kTintRW);
            std::snprintf(fbuf, sizeof(fbuf), "%+.2f%%", rdi32(d + 12) / -100.0f);
            add_field("Device Config", "MaxFuelEnleanment",  "int32 / -100", fbuf, dev_addr + 12, 4, kTintRW);
            std::snprintf(fbuf, sizeof(fbuf), "%+.2f deg", rdi32(d + 16) / 100.0f);
            add_field("Device Config", "MaxIgnAdvance",      "int32 / 100", fbuf, dev_addr + 16, 4, kTintRW);
            std::snprintf(fbuf, sizeof(fbuf), "%+.2f deg", rdi32(d + 20) / -100.0f);
            add_field("Device Config", "MaxIgnRetard",       "int32 / -100", fbuf, dev_addr + 20, 4, kTintRW);
        }
    }

    // 6. Manufacturing Part Number & MapType @ 0x020000 (24B)
    if (has(0x20000, 24)) {
        const uint8_t* p = &image_[0x20000];
        add_hdr("Manufacturing (Part Number & MapType)", 0x20000, 24, kTintMfg);
        add_field("Manufacturing", "Size",        "uint32 LE", std::to_string(rd32(p)), 0x20000, 4, kTintMfg);
        add_field("Manufacturing", "Part Number", "ASCII[16]", trim_ascii(p + 4, 16),   0x20004, 16, kTintMfg);
        add_field("Manufacturing", "MapType",     "int32 LE",  std::to_string(rdi32(p + 20)), 0x20014, 4, kTintMfg);
    }

    // 7. Main Application Code Region (Sectors 12..26, >= 0x28000)
    if (sz > 0x28000) {
        uint32_t app_len = static_cast<uint32_t>(std::min<size_t>(sz - 0x28000, 0x55000));
        add_hdr("Main Application Firmware (Sectors 12..26)", 0x28000, app_len, kTintApp);
    }
}

void FirmwareInspectorPanel::on_field_selected() {
    int line = tree_browser_->value();
    if (line <= 0 || static_cast<size_t>(line) > fields_.size()) return;
    const auto& f = fields_[static_cast<size_t>(line - 1)];
    hex_view_->set_selection(f.offset, f.length);

    std::ostringstream oss;
    oss << "  Region: " << f.region_name
        << "  |  Offset: " << hex32(f.offset)
        << "  |  Size: " << f.length << " B"
        << "  |  Type: " << f.type_desc
        << "  |  Value: " << f.value_str << "  [Read-Only]";
    lbl_field_detail_->copy_label(oss.str().c_str());
}

void FirmwareInspectorPanel::on_hex_byte_clicked(uint32_t addr) {
    // Find the most specific (smallest length) dissected field covering this byte
    int best = -1;
    uint32_t best_len = UINT32_MAX;
    for (size_t i = 0; i < fields_.size(); ++i) {
        const auto& f = fields_[i];
        if (f.length > 0 && addr >= f.offset && addr < f.offset + f.length) {
            if (f.length < best_len || (f.length == best_len && !f.is_header)) {
                best = static_cast<int>(i);
                best_len = f.length;
            }
        }
    }
    if (best >= 0) {
        tree_browser_->select(best + 1);
        tree_browser_->make_visible(best + 1);
        const auto& f = fields_[static_cast<size_t>(best)];
        hex_view_->set_selection(f.offset, f.length);
        std::ostringstream oss;
        oss << "  Region: " << f.region_name
            << "  |  Offset: " << hex32(f.offset)
            << "  |  Size: " << f.length << " B"
            << "  |  Type: " << f.type_desc
            << "  |  Value: " << f.value_str << "  [Read-Only]";
        lbl_field_detail_->copy_label(oss.str().c_str());
    } else if (addr < image_.size()) {
        hex_view_->set_selection(addr, 1);
        char buf[128];
        std::snprintf(buf, sizeof(buf),
                      "  Unmapped / Padding Byte  |  Offset: 0x%06X  |  Value: 0x%02X (%u)  [Read-Only]",
                      addr, image_[addr], static_cast<unsigned>(image_[addr]));
        lbl_field_detail_->copy_label(buf);
    }
}

} // namespace openpc6::ui
