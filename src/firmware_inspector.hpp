#pragma once
#include "pc6_protocol.hpp"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Widget.H>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace openpc6::ui {

struct DissectedField {
    std::string label;        // Tree-indented display label
    std::string region_name;  // Parent structure name
    std::string type_desc;    // e.g. "uint32 LE", "ASCII[16]"
    std::string value_str;    // Decoded human-readable value
    uint32_t offset = 0;      // Start byte offset in firmware image
    uint32_t length = 0;      // Byte length
    Fl_Color tint = 0;        // Region color tag
    bool is_header = false;   // Section/struct header row
};

struct ColorSpan {
    uint32_t start = 0;
    uint32_t end = 0; // exclusive
    Fl_Color bg = 0;
};

// Custom Wireshark-style read-only Hex + ASCII viewer with color-coded regions & selection highlight.
class HexDissectorWidget : public Fl_Group {
public:
    HexDissectorWidget(int X, int Y, int W, int H);

    void set_data(const std::vector<uint8_t>* bytes, const std::vector<ColorSpan>* spans);
    void set_selection(uint32_t offset, uint32_t length);
    void scroll_to_offset(uint32_t offset);

    // Reverse lookup (Wireshark-style): called when user clicks a byte in hex or ASCII pane.
    std::function<void(uint32_t addr)> on_byte_clicked;

protected:
    void draw() override;
    int handle(int event) override;
    void resize(int X, int Y, int W, int H) override;

private:
    static void scroll_cb(Fl_Widget*, void* u);
    void update_scrollbar();
    Fl_Color region_bg_for(uint32_t addr) const;

    const std::vector<uint8_t>* bytes_ = nullptr;
    const std::vector<ColorSpan>* spans_ = nullptr;
    uint32_t sel_start_ = 0;
    uint32_t sel_len_ = 0;
    int top_row_ = 0;
    Fl_Scrollbar* vscroll_ = nullptr;
};

// Complete read-only Firmware Inspector tab (Wireshark-style field tree + highlighted hex dump).
class FirmwareInspectorPanel : public Fl_Group {
public:
    FirmwareInspectorPanel(int X, int Y, int W, int H, const char* L = nullptr);

    // Load raw Flash bytes (e.g. from .bin file or live PC6 ReadFlash) and dissect all known structures.
    void load_image(std::vector<uint8_t> image, const std::string& source_label);
    bool has_image() const { return !image_.empty(); }

    // Select a dissected field by 0-based index (e.g. for default focus).
    void select_field_index(size_t idx);

    // Callback when user clicks "Read Live Flash" (implemented by StudioWindow).
    std::function<void()> on_read_live_flash;

private:
    void open_bin_dialog();
    void dissect_image();
    void on_field_selected();
    void on_hex_byte_clicked(uint32_t addr);

    std::vector<uint8_t> image_;
    std::vector<DissectedField> fields_;
    std::vector<ColorSpan> spans_;

    Fl_Box* lbl_summary_ = nullptr;
    Fl_Hold_Browser* tree_browser_ = nullptr;
    HexDissectorWidget* hex_view_ = nullptr;
    Fl_Box* lbl_field_detail_ = nullptr;
};

} // namespace openpc6::ui
