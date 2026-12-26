#pragma once
#include "pvm_format.hpp"
#include "usbv3.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace openpc6 {

// Exact Dynojet MainUsbCommand opcodes (verified from DJ.Devices.PC5.dll).
enum class MainUsbCommand : uint16_t {
    ReadFram         = 0x0003,
    WriteFram        = 0x0004,
    GetChannelStatus = 0x0005,
    ReadFlash        = 0x0006,
    SetStreamCfg     = 0x000B,
    StartStream      = 0x000C,
    SuspendStream    = 0x000D,
    GetStreamCfg     = 0x000E,
    GetStreamIdList  = 0x000F,
    Stream0          = 0x0010,
    Stream1          = 0x0011,
    RunBoot          = 0x0027,
    GetErrorStatus   = 0x00E8,
    GetBootInfo      = 0x00EA,
    GetFirmwareInfo  = 0x00EB,
    UpdateDevice     = 0x5000,
    ClearErrors      = 0x5001,
    EnterEditMode    = 0x5002,
    ExitEditMode     = 0x5003,
};

// Exact Dynojet BootUsbCommand opcodes (verified from DJ.Devices.PC5.dll).
enum class BootUsbCommand : uint16_t {
    RunMain             = 0x0021,
    WriteFlash          = 0x0022,
    EraseSector         = 0x0023,
    ResetHash           = 0x0100,
    WriteFlashEncrypted = 0x0101,
};

struct FlashSector {
    uint8_t index = 0;
    uint32_t address = 0;
    uint32_t size = 0;
    uint8_t access = 0; // 1=ReadOnly/Bootloader (<0x6000), 0=RW (RMW), 2=App/WriteOnly (>=0x28000)
};

struct FirmwareRegion {
    uint32_t address = 0;
    std::vector<uint8_t> data;
};

// Exact 27-sector Flash layout from BaseDevice::GetAvailableMemory (0x000000..0x07CFFF).
const std::vector<FlashSector>& get_pc6_flash_sectors();
int flash_sector_for_address(uint32_t addr);

// Load a firmware file: auto-detects Motorola S-Record (.s19/.srec/.rec) or raw binary (.bin).
bool load_firmware_file(const std::string& path, uint32_t raw_base_addr,
                        std::vector<FirmwareRegion>& out_regions, std::string& err);

struct SystemBootInfo {
    uint32_t board_id = 0; // 61 (0x3D) = PC6, 1 = PC5
    uint32_t hardware_version = 0;
    std::string bootloader_version;
    uint32_t flash_size = 0;
    uint32_t fram_size = 0;
    uint32_t config_address = 0;
    uint32_t main_app_start = 0;
    uint32_t main_app_end = 0;
};

struct FirmwareInfo {
    std::string firmware_version;
    int32_t software_compatibility = 0;
};

struct ManufacturingInfo {
    std::string part_number;   // e.g., "PC6-22014"
    int32_t map_type = 0;      // e.g., 22014
    std::string guid_hex;
    std::string serial_number;
};

struct DefaultAddressTable {
    uint32_t size = 24;
    uint32_t table_list_addr = 0;
    uint32_t exempt_table_list_addr = 0;
    uint32_t fram_addr_table_addr = 0;
    uint32_t rw_flash_addr_table_addr = 0;
    uint32_t ro_flash_addr_table_addr = 0;
};

struct FramAddressTable {
    uint32_t size = 68;
    uint32_t feature_addr_table = 0;
    uint32_t tps_config = 0;
    uint32_t speed_gear_config = 0;
    uint32_t j1850_config = 0;
    uint32_t engine_temp_config = 0;
    uint32_t pressure_config = 0;
    uint32_t system_voltage_config = 0;
    uint32_t wideband_config = 0;
    uint32_t o2_config = 0;
    uint32_t trim_pot_config = 0;
    uint32_t pw_tuning_config = 0;
    uint32_t network_config = 0;
    uint32_t can_rx_config = 0;
    uint32_t can_tx_config = 0;
    uint32_t multi_map_config = 0;
    uint32_t global_trim_config = 0;
};

// FeatureAddressTable::Flags bitmask (verified from DJ.Devices.PC5.Configs.FeatureFlags)
inline constexpr uint32_t kFeatureMapSwitch      = (1u << 0);  // 0x001
inline constexpr uint32_t kFeatureRevLimiter     = (1u << 1);  // 0x002
inline constexpr uint32_t kFeatureQuickShift     = (1u << 2);  // 0x004
inline constexpr uint32_t kFeatureRevXtend       = (1u << 3);  // 0x008
inline constexpr uint32_t kFeatureAccelPump      = (1u << 4);  // 0x010
inline constexpr uint32_t kFeatureStartFuel      = (1u << 5);  // 0x020
inline constexpr uint32_t kFeatureAutoTune       = (1u << 6);  // 0x040
inline constexpr uint32_t kFeatureO2ColdOverride = (1u << 7);  // 0x080
inline constexpr uint32_t kFeatureLaunchControl  = (1u << 8);  // 0x100
inline constexpr uint32_t kFeatureSpeedLimiter   = (1u << 9);  // 0x200
inline constexpr uint32_t kFeatureDirectPressure = (1u << 10); // 0x400

struct FeatureAddressTable {
    uint32_t address = 0; // FRAM address of this table (flags live at address + 4)
    uint32_t size = 44;
    uint32_t flags = 0;
    uint32_t map_switch = 0;
    uint32_t quick_shifter = 0;
    uint32_t rev_limiter = 0;
    uint32_t rev_xtend = 0;
    uint32_t start_fuel = 0;
    uint32_t accel_pump = 0;
    uint32_t auto_tune = 0;
    uint32_t launch_control = 0;
    uint32_t speed_limiter = 0;
};

struct DeviceConfig {
    uint8_t rpm_source = 0;
    uint8_t default_map_position = 1;
    uint8_t dual_slope_threshold = 60;
    uint8_t dual_slope_step_size = 2;
    float max_fuel_enrichment = 15.0f;
    float max_fuel_enleanment = -15.0f;
    float max_ign_advance = 8.0f;
    float max_ign_retard = -8.0f;
};

struct ExConfig {
    bool present = false;
    bool has_limits = false;
    float min_tps = 0.0f;
    float max_tps = 100.0f;
    uint32_t min_rpm = 0;
    uint32_t max_rpm = 16000;
    uint16_t flags = 0;
    int32_t max_fuel_change = 1500; // Real PC6 hardware stores x100 (1500 = +15.00%)
    int32_t min_fuel_change = -1500;
    int32_t max_ign_change = 800;
    int32_t min_ign_change = -800;

    static float scale_ex_val(int32_t raw) {
        return (raw > 100 || raw < -100) ? (raw / 100.0f) : static_cast<float>(raw);
    }
    float max_fuel_pct() const { return scale_ex_val(max_fuel_change); }
    float min_fuel_pct() const { return scale_ex_val(min_fuel_change); }
    float max_ign_deg() const  { return scale_ex_val(max_ign_change); }
    float min_ign_deg() const  {
        float v = scale_ex_val(min_ign_change);
        return (v > 0.0f && max_ign_change > 0) ? -v : v;
    }
};

struct TpsConfig {
    bool present = false;
    uint32_t address = 0;
    uint32_t size = 52;
    uint8_t mode = 0;
    uint8_t analog_channel = 0;
    uint16_t sample_interval = 10;
    uint8_t average_count = 4;
    uint16_t roc_interval = 50;
    uint8_t num_translations = 2;
    std::array<uint16_t, 10> voltages_mv{}; // raw ticks/mV
    std::array<uint16_t, 10> tps_x10{};     // TPS % * 10
};

struct AccelPumpConfig {
    bool present = false;
    uint32_t address = 0;
    uint32_t size = 10;
    uint8_t mode = 0;        // AccelPumpMode::Simple = 0 (enable bit is kFeatureAccelPump in FeatureAddressTable::flags)
    float roc_trigger = 0.0f;// %/sec (stored as int16 * 10)
    uint16_t duration = 0;   // engine revolutions
    int8_t adjustment = 0;   // fuel %
};

struct QuickShiftConfig {
    bool present = false;
    uint32_t address = 0;
    uint32_t size = 35;
    uint8_t input_channel = 0;
    uint8_t trigger_edge = 0;
    uint8_t mode = 0;
    uint16_t min_rpm = 3000;
    uint16_t filter_time = 20;
    std::array<float, 5> kill_times_ms{65, 60, 55, 50, 50};
    std::array<uint8_t, 4> channel_modes{0, 0, 0, 0};
};

struct LaunchControlDigitalInput {
    uint8_t input_channel = 0;
    uint8_t trigger_state = 0;
    uint16_t filter_time = 0;
};

struct LaunchControlConfig {
    bool present = false;
    uint32_t address = 0;
    uint32_t size = 33;
    uint16_t rpm = 6500;
    std::array<bool, 4> ch_enabled{false, false, false, false};
    std::array<uint16_t, 4> ch_rpm_offset{0, 0, 0, 0};
    uint8_t enable_map_pos = 0;
    uint8_t arm_mode = 0;
    uint8_t can_mode = 0;
    float activate_timer_s = 0.0f;
    LaunchControlDigitalInput arm_switch{};       // bytes 25..28
    LaunchControlDigitalInput activate_switch{};  // bytes 29..32
};

struct DeviceSummary {
    SystemBootInfo boot;
    FirmwareInfo firmware;
    ManufacturingInfo mfg;
    DefaultAddressTable default_addrs;
    FramAddressTable fram_addrs;
    FeatureAddressTable feature_addrs;
    PvmSystemInfo sys_info;
    DeviceConfig dev_cfg;
    ExConfig ex_cfg;
    TpsConfig tps_cfg;
    AccelPumpConfig accel_pump;
    QuickShiftConfig quick_shift;
    LaunchControlConfig launch_ctrl;
    std::string board_name;
};

struct LiveTelemetry {
    float rpm = 0.0f;
    float tps = 0.0f;
    float tps_volts = 0.0f;
    float speed = 0.0f;
    int gear = 0;
    int map_position = 1;
    float duty_in = 0.0f;
    float duty_out = 0.0f;
    float fuel_adj = 0.0f;
    float engine_temp = 0.0f;
    float battery_volts = 0.0f;
    float afr0 = 0.0f;
    float lambda0 = 0.0f;
    float target_afr0 = 0.0f;
    float cpu_load = 0.0f;
    int error_count = 0;
};

struct ChannelReading {
    uint8_t id = 0;
    float value = 0.0f;
};

std::string board_name_from_id(uint32_t board_id);
uint8_t channel_value_type(uint8_t ch_id);
int channel_value_precision(uint8_t ch_id);
int channel_value_size(uint8_t ch_id);

class Pc6Client {
public:
    explicit Pc6Client(UsbV3Session& session) : session_(session) {}

    bool get_boot_info(SystemBootInfo& out, std::string& err);
    bool get_firmware_info(FirmwareInfo& out, std::string& err);
    bool read_memory(uint32_t addr, size_t len, std::vector<uint8_t>& out, std::string& err);
    bool write_fram(uint32_t addr, const std::vector<uint8_t>& data, std::string& err);

    bool enter_edit_mode(std::string& err);
    bool exit_edit_mode(std::string& err);
    bool update_device(std::string& err);
    bool get_error_status(std::vector<uint8_t>& raw_errors, std::string& err);
    bool clear_errors(std::string& err);

    bool read_device_summary(DeviceSummary& out, std::string& err);
    bool read_map(const DeviceSummary& summary, PvmFile& out, std::string& err);
    bool write_map(const DeviceSummary& summary, const PvmDeviceMap& map, bool enforce_pc6_limits, std::string& err);

    bool read_channels(const std::vector<uint8_t>& ids, std::vector<ChannelReading>& out, std::string& err);
    bool read_live_telemetry(LiveTelemetry& out, std::string& err);

    bool write_feature_flags(uint32_t feature_table_addr, uint32_t flags, std::string& err);
    bool write_tps_calibration(const TpsConfig& cfg, std::string& err);
    bool write_accel_pump(const AccelPumpConfig& cfg, std::string& err);
    bool write_quick_shift(const QuickShiftConfig& cfg, std::string& err);
    bool write_launch_control(const LaunchControlConfig& cfg, std::string& err);

    // Dynamically allocate a FRAM config slot (0x6800..0x7700) when a stock PC6 has pointer == 0
    // for AccelPump, QuickShift, or LaunchControl (mirrors Dynojet DataFileWriter behavior).
    bool allocate_feature_fram_slot(DeviceSummary& summary,
                                    uint32_t feature_ptr_offset,
                                    uint32_t struct_size,
                                    const std::vector<uint8_t>& initial_struct_bytes,
                                    uint32_t& out_fram_addr,
                                    std::string& err);

    // High-level writers that auto-allocate FRAM space if the feature was unconfigured (pointer == 0)
    // and update FeatureAddressTable::Flags + ClearErrors + UpdateDevice.
    bool write_or_allocate_accel_pump(DeviceSummary& summary, AccelPumpConfig& cfg, bool enabled, std::string& err);
    bool write_or_allocate_quick_shift(DeviceSummary& summary, QuickShiftConfig& cfg, std::string& err);
    bool write_or_allocate_launch_control(DeviceSummary& summary, LaunchControlConfig& cfg, std::string& err);

    // Firmware dump & bootloader flashing (verified from BaseBootUsbDriver / BaseDevice).
    using ProgressCallback = std::function<void(int pct, const std::string& stage)>;
    struct FlashDumpReport {
        uint32_t bytes_read = 0;
        uint32_t bytes_protected = 0;
        std::vector<std::pair<uint32_t, uint32_t>> readable_ranges;  // [start, end)
        std::vector<std::pair<uint32_t, uint32_t>> protected_ranges; // [start, end)
        std::string summary() const;
    };
    bool dump_flash(uint32_t start_addr, uint32_t length, std::vector<uint8_t>& out,
                    std::string& err, ProgressCallback progress = nullptr,
                    FlashDumpReport* out_report = nullptr);
    bool run_boot_mode(std::string& err);
    bool run_main_app(std::string& err);
    bool erase_flash_sector(uint8_t sector_index, std::string& err);
    bool reset_flash_hash(uint8_t encryption_type, std::string& err);
    bool write_flash_memory(uint32_t addr, const std::vector<uint8_t>& data,
                            bool encrypted, std::string& err, ProgressCallback progress = nullptr);

    // Prepared sector-aligned flash plan (protects <0x6000; RMWs RW sectors 6..11).
    struct PreparedFlashSector {
        uint8_t sector_index = 0;
        uint32_t address = 0;
        std::vector<uint8_t> data; // Full sector image (4KB or 32KB)
    };
    bool prepare_flash_plan(const std::vector<FirmwareRegion>& regions,
                            bool can_read_existing_rw,
                            std::vector<PreparedFlashSector>& out_sectors,
                            std::string& err,
                            ProgressCallback progress = nullptr);

    // Execute erase + write + optional RunMain on an active bootloader session (PID 0x0503 or simulator).
    bool execute_flash_plan(const std::vector<PreparedFlashSector>& sectors,
                            int encryption_mode, // -1=plain 0x0022, 0=Generic, 1=Specific
                            bool reboot_to_main,
                            std::string& err,
                            ProgressCallback progress = nullptr);

private:
    UsbV3Session& session_;
};

} // namespace openpc6
