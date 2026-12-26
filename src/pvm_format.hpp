#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openpc6 {

// Exact Dynojet DJ.Maps.PVM enums (verified from DJ.Maps.dll).
enum class PvmDeviceType : uint32_t {
    None = 0,
    PC5  = 1,
    SFM  = 2,
    IGN  = 3,
    DFC  = 6,
};

enum class PvmAxisChannel : uint8_t {
    EngineRPM        = 28,  // 0x1C, U16 precision 0
    Pressure         = 119, // 0x77, S16 precision 2
    ThrottlePosition = 197, // 0xC5, U16 precision 1
};

enum class PvmTableClass : uint8_t {
    None                    = 0,
    FuelAdjustment          = 64, // 0x40 DS8 prec 0
    IgnitionAdjustment      = 65, // 0x41 S8  prec 0
    SecondaryFuelAdjustment = 66, // 0x42
    BaseFuelAdjustment      = 69, // 0x45 DS8 prec 0 (PC6 base fuel)
    BaseIgnitionAdjustment  = 70, // 0x46 S8  prec 0 (PC6 base ign)
    AutoTuneTargetAFR       = 74, // 0x4A U8  prec 1
    AutoTuneIntegrator      = 75, // 0x4B S8  prec 0
    AutoTuneTrim            = 76, // 0x4C S8  prec 0
};

enum class PvmTableChannel : uint8_t {
    None                  = 0,
    LearnedShortTermTrim0 = 122, // 0x7A
    LearnedShortTermTrim1 = 123, // 0x7B
    TargetAFR0            = 124, // 0x7C
    TargetAFR1            = 125, // 0x7D
    LearnedLongTermTrim0  = 126, // 0x7E
    LearnedLongTermTrim1  = 127, // 0x7F
    FuelAdjustment0       = 208, // 0xD0
    FuelAdjustment1       = 209, // 0xD1
    FuelAdjustment2       = 210, // 0xD2
    FuelAdjustment3       = 211, // 0xD3
    IgnitionAdjustment0   = 212, // 0xD4
    IgnitionAdjustment1   = 213, // 0xD5
    IgnitionAdjustment2   = 214, // 0xD6
    IgnitionAdjustment3   = 215, // 0xD7
};

enum class PvmTableChannelType : uint8_t {
    None = 0,
    U8   = 1,
    S8   = 2,
    DS8  = 3, // Dual-slope fuel % byte
    U16  = 4,
    S16  = 5,
    U32  = 6,
    S32  = 7,
};

struct PvmSystemInfo {
    uint8_t num_channels = 4;
    uint8_t num_cylinders = 4;
    uint8_t num_gears = 6;
    std::array<uint8_t, 4> associated_cylinders = {0, 1, 2, 3};
    std::array<uint8_t, 4> channel_types = {1, 1, 1, 1}; // 1=Fuel, 2=Ignition

    std::array<uint8_t, 11> serialize() const;
    static PvmSystemInfo deserialize(const uint8_t* data);
};

struct PvmWidebandInfo {
    uint8_t num_modules = 0;
    std::array<uint8_t, 2> module_cylinder_flags = {0, 0};

    std::array<uint8_t, 15> serialize() const;
    static PvmWidebandInfo deserialize(const uint8_t* data);
};

struct PvmAxis {
    uint32_t address = 0;
    uint8_t channel = static_cast<uint8_t>(PvmAxisChannel::ThrottlePosition);
    std::vector<float> values;

    size_t binary_size() const;
    std::vector<uint8_t> serialize() const;
    static bool deserialize(const uint8_t* data, size_t len, PvmAxis& out, size_t* bytes_consumed, std::string& err);
};

struct PvmTableHeader {
    uint8_t position = 1;     // bits 0..5 (1-based map position)
    bool valid = true;        // bit 6
    uint8_t dimension = 1;    // bit 7 (0=1D, 1=2D)
    uint8_t table_class = 64; // byte 1
    uint8_t table_id = 0x3F;  // byte 2 (gear bitmask: bits 0..5 = gears 1..6)
    uint8_t channel = 208;    // byte 3 (PvmTableChannel)
    uint32_t x_axis_address = 0;
    uint32_t y_axis_address = 0;
    uint32_t data_address = 0;

    std::array<uint8_t, 16> serialize() const;
    static PvmTableHeader deserialize(const uint8_t* data);
};

struct PvmTable {
    uint32_t address = 0;
    uint8_t position = 1;
    uint8_t table_class = 64;
    uint8_t dimension = 1;     // 0=1D, 1=2D
    uint8_t channel = 208;
    uint8_t device_channels_mask = 0x0F; // bitmask of hw channels 0..3 (1,2,4,8)
    uint8_t gears_mask = 0x3F;           // bitmask of gears 1..6 (1..32)
    int x_axis_index = -1;
    int y_axis_index = -1;
    // Row-major: values[y * nx + x], matching PVM binary order (outer loop y, inner loop x).
    size_t nx = 0;
    size_t ny = 1;
    std::vector<float> values;

    std::string display_name() const;
    size_t binary_size() const;
    std::vector<uint8_t> serialize(int ds_threshold = 60, int ds_slope = 2) const;
};

struct PvmDeviceNotes {
    int position = 1;
    std::string text;
};

struct PvmDeviceMap {
    PvmDeviceType type = PvmDeviceType::PC5;
    int32_t map_type = 22014; // e.g., FZ6 PC6-22014
    int32_t ds_threshold = 60;
    int32_t ds_slope = 2;
    bool map_locked = false;

    // Optional device limits (populated when read from hardware)
    float max_fuel_enrichment = 15.0f;
    float max_fuel_enleanment = -15.0f;
    float max_ign_advance = 8.0f;
    float max_ign_retard = -8.0f;
    bool has_ex_limits = false;
    float min_ex_tps = 0.0f;
    float max_ex_tps = 100.0f;
    uint32_t min_ex_rpm = 0;
    uint32_t max_ex_rpm = 16000;

    PvmSystemInfo system_info;
    PvmWidebandInfo wideband_info;
    std::vector<PvmAxis> axes;
    std::vector<PvmTable> tables;
    std::vector<PvmDeviceNotes> notes;
};

struct PvmFile {
    int32_t version = 5; // 2=.pvm single, 3=.pvm multi, 4=.p6m multi, 5=.p6m single
    std::array<uint8_t, 8> sfm_mode{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    std::vector<PvmDeviceMap> devices;
};

// Channel metadata helpers (exact match to DJ.Maps.PVM.PVMTable & PVMAxis).
void get_table_channel_info(uint8_t channel, PvmTableChannelType& type, int& precision);
void get_table_class_info(uint8_t table_class, PvmTableChannelType& type, int& precision);
uint8_t get_header_channel(uint8_t table_class, uint8_t single_channel_bit);
uint8_t get_device_channel_bit(uint8_t channel);
float decode_ds8(uint8_t raw, int precision, int ds_threshold, int ds_slope);
uint8_t encode_ds8(float val, int precision, int ds_threshold, int ds_slope);

// Read/write .p6m (v4/v5) and .pvm (v2/v3) files.
bool parse_pvm_bytes(const std::vector<uint8_t>& bytes, PvmFile& out, std::string& err);
bool load_pvm_file(const std::string& path, PvmFile& out, std::string& err);
std::vector<uint8_t> serialize_pvm_bytes(const PvmFile& file, bool force_p6m = true);
bool save_pvm_file(const std::string& path, const PvmFile& file, std::string& err);

// Build FRAM binary blobs (exact match to PVMWriter::PopulateMapBinaries).
struct FramMapBlobs {
    std::vector<uint8_t> header_and_axes; // Written at DefaultAddressTable.TableListAddress
    std::vector<uint8_t> table_data;      // Written at 0x80000000
    std::vector<uint8_t> notes_data;      // Written at 0x80007800
};
bool build_fram_map_blobs(const PvmDeviceMap& dev, uint32_t table_list_addr,
                          FramMapBlobs& out, std::string& err);

// Export / Import a single table as CSV.
std::string export_table_csv(const PvmDeviceMap& dev, size_t table_idx);
bool import_table_csv(PvmDeviceMap& dev, size_t table_idx, const std::string& csv, std::string& err);

// Non-destructive table import helpers (preserves target device metadata & other tables).
// Resample source table values onto target table's exact RPM/TPS axes via 2D bilinear interpolation.
bool resample_table_onto(const PvmDeviceMap& src_dev, size_t src_table_idx,
                         PvmDeviceMap& dst_dev, size_t dst_table_idx,
                         bool enforce_ex_limits, std::string& err);

// Copy source table's exact axes and cell values into target table slot (preserving other tables & map_type).
bool replace_table_with_source(const PvmDeviceMap& src_dev, size_t src_table_idx,
                               PvmDeviceMap& dst_dev, size_t dst_table_idx,
                               bool enforce_ex_limits, std::string& err);

// Combined table math for fuel (multiplicative) and ignition (additive):
//   - Fuel (%):     Total = ((1 + Base/100) * (1 + User/100) - 1) * 100
//                   User  = ((1 + Target/100) / (1 + Base/100) - 1) * 100
//   - Ignition (°): Total = Base + User, User = Target - Base
inline float combine_pc6_base_and_user(float base_val, float user_val, bool is_ignition) {
    if (is_ignition) return base_val + user_val;
    return ((1.0f + base_val * 0.01f) * (1.0f + user_val * 0.01f) - 1.0f) * 100.0f;
}

inline float uncombine_pc6_target_from_base(float target_val, float base_val, bool is_ignition) {
    if (is_ignition) return target_val - base_val;
    float denom = 1.0f + base_val * 0.01f;
    if (denom <= 0.01f) return target_val - base_val;
    return ((1.0f + target_val * 0.01f) / denom - 1.0f) * 100.0f;
}

// Batch-apply a source table across ALL matching Fuel/Ignition tables (e.g. G1..G6) in dst_dev,
// bilinearly resampling onto each table's native axes and optionally factoring out matching PC6
// BaseFuel (multiplicative) / BaseIgn (additive) so combined output matches the source target.
bool apply_table_to_all_matching(const PvmDeviceMap& src_dev, size_t src_table_idx,
                                 PvmDeviceMap& dst_dev,
                                 bool subtract_base_table,
                                 bool enforce_ex_limits,
                                 float fuel_lo, float fuel_hi,
                                 float ign_lo, float ign_hi,
                                 size_t* out_updated_count,
                                 std::string& err);

// Create a realistic Yamaha FZ6 (2004-2009) PC6-22014 starter map (Fuel + Ignition + Base tables).
PvmFile create_fz6_default_map();

// Load user's local/embedded FZ6 base map (M410-001 / default.p6m / default.djm) or fallback starter map.
PvmFile load_fz6_base_map(std::string* out_source_label = nullptr);

} // namespace openpc6
