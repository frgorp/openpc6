#include "pc6_protocol.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace openpc6 {

namespace {
uint16_t rd_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
int16_t rd_i16(const uint8_t* p) { return static_cast<int16_t>(rd_u16(p)); }
uint32_t rd_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
int32_t rd_i32(const uint8_t* p) { return static_cast<int32_t>(rd_u32(p)); }
void wr_u16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void wr_u32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

// Exact tables extracted from DJ.Devices.PC5.Channels.DeviceChannelStatus
// Types: 0=U8, 1=S8, 2=U16, 3=S16, 4=U32, 5=S32, 6=F32, 7=INVALID
constexpr uint8_t kChannelTypes[250] = {
    7, 0, 0, 0, 0, 4, 4, 4, 4, 4, 7, 7, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 0, 2, 2,
    4, 0, 2, 4, 4, 2, 3, 7, 7, 4, 4, 4, 2, 3, 4, 7, 5, 4, 2, 4, 4, 2, 3, 7, 7, 4, 4, 4, 2, 3,
    4, 7, 5, 4, 2, 4, 4, 2, 3, 7, 7, 4, 4, 4, 2, 3, 4, 7, 5, 4, 2, 4, 4, 2, 3, 7, 7, 4, 4, 4,
    2, 3, 4, 7, 5, 4, 4, 4, 2, 5, 4, 4, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 4, 3, 0, 7, 7, 2, 2, 3,
    2, 7, 1, 1, 0, 0, 3, 3, 4, 4, 2, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 4, 4, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 2, 2, 2, 2, 2, 2, 0, 2, 2, 2, 0, 2, 2, 2, 2, 2, 2, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 4, 0, 7, 0, 7, 2, 3, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 2, 2, 2, 2, 2, 2, 0, 0, 2, 2, 2, 2, 2, 2, 7, 2,
    2, 2, 3, 2, 3, 2, 3, 3, 0, 0
};

constexpr uint8_t kChannelPrec[248] = {
    0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 3, 3, 3, 0, 0, 3, 3, 0, 0, 2,
    3, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 2, 2, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 2, 2,
    0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 2, 2, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0,
    2, 2, 0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 3, 0, 2,
    0, 0, 0, 0, 1, 1, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 1, 0, 2, 2, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 0, 2, 3, 0, 0, 0, 3, 3, 3, 3, 0, 0, 0, 3,
    3, 0, 1, 0, 1, 0, 1, 0
};

bool is_valid_flash_addr(uint32_t addr) { return addr > 0 && addr < 0x00200000u; }
uint32_t norm_fram_addr(uint32_t raw) { return raw == 0 ? 0u : (raw | 0x80000000u); }
bool is_valid_fram_addr(uint32_t addr) { return addr > 0x80000000u && addr < 0x80008000u; }

double pow10i(int p) {
    double r = 1.0;
    for (int i = 0; i < p; ++i) r *= 10.0;
    return r;
}

std::string trim_ascii(const uint8_t* p, size_t n) {
    size_t len = 0;
    while (len < n && p[len] != 0 && p[len] != 0xFF) ++len;
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\r' || p[len - 1] == '\n')) --len;
    return std::string(reinterpret_cast<const char*>(p), len);
}
} // namespace

std::string board_name_from_id(uint32_t id) {
    switch (id) {
        case 1: return "Power Commander V";
        case 2: return "Secondary Fuel Module (SFM)";
        case 3: return "Ignition Module V (IM5)";
        case 6: return "DFC 5";
        case 26: return "Power Commander V EX";
        case 61: return "Power Commander 6";
        case 64: return "Arctic Cat PC6";
        case 66: return "DFC 6";
        case 72: return "Fuel Moto 6";
        case 73: return "PCFC 6";
        default: return "Dynojet Board #" + std::to_string(id);
    }
}

uint8_t channel_value_type(uint8_t ch_id) {
    return (ch_id < 250) ? kChannelTypes[ch_id] : 7;
}

int channel_value_precision(uint8_t ch_id) {
    return (ch_id < 248) ? kChannelPrec[ch_id] : 0;
}

int channel_value_size(uint8_t ch_id) {
    uint8_t t = channel_value_type(ch_id);
    if (t == 0 || t == 1) return 1;
    if (t == 2 || t == 3) return 2;
    if (t == 4 || t == 5 || t == 6) return 4;
    return 0;
}

bool Pc6Client::get_boot_info(SystemBootInfo& out, std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::GetBootInfo), {}, resp, 500, err)) {
        return false;
    }
    if (resp.data.size() != 33) {
        err = "GetBootInfo invalid response length (" + std::to_string(resp.data.size()) + ")";
        return false;
    }
    if (resp.data[0] != 0) {
        err = "GetBootInfo NAK (" + std::to_string(resp.data[0]) + ")";
        return false;
    }
    const uint8_t* b = resp.data.data() + 1;
    out.board_id = rd_u32(b + 0);
    out.hardware_version = rd_u32(b + 4);
    out.bootloader_version = std::to_string(b[11]) + "." + std::to_string(b[10]) + "." +
                             std::to_string(b[9]) + "." + std::to_string(b[8]);
    out.flash_size = rd_u32(b + 12);
    out.fram_size = rd_u32(b + 16);
    out.config_address = rd_u32(b + 20);
    out.main_app_start = rd_u32(b + 24);
    out.main_app_end = rd_u32(b + 28);
    return true;
}

bool Pc6Client::get_firmware_info(FirmwareInfo& out, std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::GetFirmwareInfo), {}, resp, 500, err)) {
        return false;
    }
    if (resp.data.size() != 8) {
        err = "GetFirmwareInfo invalid response length (" + std::to_string(resp.data.size()) + ")";
        return false;
    }
    const uint8_t* b = resp.data.data();
    out.firmware_version = std::to_string(b[3]) + "." + std::to_string(b[2]) + "." +
                           std::to_string(b[1]) + "." + std::to_string(b[0]);
    out.software_compatibility = rd_i32(b + 4);
    return true;
}

bool Pc6Client::read_memory(uint32_t addr, size_t len, std::vector<uint8_t>& out, std::string& err) {
    bool is_fram = false;
    uint32_t wire_base = addr;
    if (addr >= 0x80000000u && addr < 0x80008000u) {
        if (static_cast<uint64_t>(addr) + len > 0x80008000ull) {
            err = "FRAM read out of bounds";
            return false;
        }
        is_fram = true;
        wire_base = addr - 0x80000000u;
    } else if (addr < 0x00200000u) {
        if (static_cast<uint64_t>(addr) + len > 0x00200000ull) {
            err = "Flash read out of bounds";
            return false;
        }
    } else {
        err = "Invalid memory address";
        return false;
    }

    out.resize(len);
    size_t done = 0;
    uint16_t cmd = is_fram ? static_cast<uint16_t>(MainUsbCommand::ReadFram)
                           : static_cast<uint16_t>(MainUsbCommand::ReadFlash);

    while (done < len) {
        size_t rem = len - done;
        size_t chunk = rem;
        // Exact OEM quirk from BaseUsbDriver::ReadDeviceMemory
        if (chunk > 496) chunk = (rem == 497) ? 495 : 496;

        std::vector<uint8_t> req(6);
        wr_u32(&req[0], wire_base + static_cast<uint32_t>(done));
        wr_u16(&req[4], static_cast<uint16_t>(chunk));

        UsbV3Message resp;
        if (!session_.exchange(cmd, req, resp, 750, err)) return false;
        if (resp.data.size() != chunk + 1) {
            err = "ReadMemory invalid response length";
            return false;
        }
        if (resp.data[0] != 0) {
            err = "ReadMemory NAK";
            return false;
        }
        std::memcpy(out.data() + done, resp.data.data() + 1, chunk);
        done += chunk;
    }
    return true;
}

bool Pc6Client::write_fram(uint32_t addr, const std::vector<uint8_t>& data, std::string& err) {
    if (addr < 0x80000000u || addr >= 0x80008000u ||
        static_cast<uint64_t>(addr) + data.size() > 0x80008000ull) {
        err = "FRAM write out of bounds";
        return false;
    }
    uint32_t wire_base = addr - 0x80000000u;
    size_t done = 0;
    while (done < data.size()) {
        size_t chunk = std::min<size_t>(data.size() - done, 475);
        std::vector<uint8_t> req(6 + chunk);
        wr_u32(&req[0], wire_base + static_cast<uint32_t>(done));
        wr_u16(&req[4], static_cast<uint16_t>(chunk));
        std::memcpy(req.data() + 6, data.data() + done, chunk);

        UsbV3Message resp;
        if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::WriteFram), req, resp, 1250, err)) {
            return false;
        }
        if (resp.data.empty() || resp.data[0] != 0) {
            err = "WriteFram NAK";
            return false;
        }
        done += chunk;
    }
    return true;
}

bool Pc6Client::enter_edit_mode(std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::EnterEditMode), {}, resp, 500, err)) return false;
    if (resp.data.size() != 1 || resp.data[0] != 0) { err = "EnterEditMode NAK"; return false; }
    return true;
}

bool Pc6Client::exit_edit_mode(std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::ExitEditMode), {}, resp, 500, err)) return false;
    if (resp.data.size() != 1 || resp.data[0] != 0) { err = "ExitEditMode NAK"; return false; }
    return true;
}

bool Pc6Client::update_device(std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::UpdateDevice), {}, resp, 500, err)) return false;
    if (resp.data.size() != 4 || rd_i32(resp.data.data()) != 0) { err = "UpdateDevice NAK"; return false; }
    return true;
}

bool Pc6Client::get_error_status(std::vector<uint8_t>& raw_errors, std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::GetErrorStatus), {}, resp, 500, err)) return false;
    if (resp.data.size() != 44) {
        err = "GetErrorStatus invalid response length (" + std::to_string(resp.data.size()) + " != 44)";
        return false;
    }
    raw_errors = std::move(resp.data);
    return true;
}

bool Pc6Client::clear_errors(std::string& err) {
    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::ClearErrors), {}, resp, 500, err)) return false;
    if (resp.data.size() != 4 || rd_i32(resp.data.data()) != 0) { err = "ClearErrors NAK"; return false; }
    return true;
}

bool Pc6Client::read_device_summary(DeviceSummary& out, std::string& err) {
    out = DeviceSummary{};
    if (!get_boot_info(out.boot, err)) return false;
    out.board_name = board_name_from_id(out.boot.board_id);
    if (!get_firmware_info(out.firmware, err)) return false;

    // Manufacturing: Flash 0x20000 (24B) + Flash 0x6100 (32B)
    std::vector<uint8_t> m1, m2;
    if (read_memory(0x20000u, 24, m1, err) && read_memory(0x6100u, 32, m2, err)) {
        out.mfg.part_number = trim_ascii(m1.data() + 4, 16);
        out.mfg.map_type = rd_i32(m1.data() + 20);
        std::ostringstream gs;
        gs << std::hex << std::setfill('0');
        for (int i = 0; i < 16; ++i) gs << std::setw(2) << static_cast<int>(m2[i]);
        out.mfg.guid_hex = gs.str();
        out.mfg.serial_number = trim_ascii(m2.data() + 16, 16);
    }

    // DefaultAddressTable at Flash 0x5000 (24B)
    std::vector<uint8_t> da;
    if (!read_memory(0x5000u, 24, da, err)) return false;
    out.default_addrs.size = rd_u32(da.data() + 0);
    if (out.default_addrs.size == 0) out.default_addrs.size = 24;
    out.default_addrs.table_list_addr = norm_fram_addr(rd_u32(da.data() + 4));
    out.default_addrs.exempt_table_list_addr = norm_fram_addr(rd_u32(da.data() + 8));
    out.default_addrs.fram_addr_table_addr = norm_fram_addr(rd_u32(da.data() + 12));
    out.default_addrs.rw_flash_addr_table_addr = rd_u32(da.data() + 16);
    out.default_addrs.ro_flash_addr_table_addr = rd_u32(da.data() + 20);

    // ROFlashAddressTable -> SystemInfo + EX
    if (is_valid_flash_addr(out.default_addrs.ro_flash_addr_table_addr)) {
        std::vector<uint8_t> ro;
        std::string tmp_err;
        if (read_memory(out.default_addrs.ro_flash_addr_table_addr, 20, ro, tmp_err)) {
            uint32_t ro_sz = rd_u32(ro.data());
            if (ro_sz == 0 || ro_sz > 20) ro_sz = 20;
            uint32_t sys_addr = (ro_sz >= 8)  ? rd_u32(ro.data() + 4)  : 0;
            uint32_t ex_addr  = (ro_sz >= 20) ? rd_u32(ro.data() + 16) : 0;
            if (is_valid_flash_addr(sys_addr)) {
                std::vector<uint8_t> sb;
                if (read_memory(sys_addr, 23, sb, tmp_err)) {
                    uint32_t ssz = rd_u32(sb.data());
                    if (ssz == 0 || ssz > 23) ssz = 23;
                    if (ssz >= 5) out.sys_info.num_channels = sb[4];
                    if (ssz >= 6) out.sys_info.num_cylinders = sb[5];
                    if (ssz >= 7) out.sys_info.num_gears = sb[6];
                    for (int i = 0; i < 4; ++i) {
                        if (ssz >= static_cast<uint32_t>(8 + i))  out.sys_info.associated_cylinders[i] = sb[7 + i];
                        if (ssz >= static_cast<uint32_t>(12 + i)) out.sys_info.channel_types[i] = sb[11 + i];
                    }
                }
            }
            if (is_valid_flash_addr(ex_addr)) {
                std::vector<uint8_t> eb;
                if (read_memory(ex_addr, 38, eb, tmp_err)) {
                    uint32_t sz = rd_u32(eb.data());
                    if (sz == 0 || sz > 38) sz = 38;
                    if (sz >= 20) {
                        out.ex_cfg.present = true;
                        out.ex_cfg.min_tps = std::round((rd_u32(eb.data() + 4) / 10.0f) * 10.0f) / 10.0f;
                        out.ex_cfg.max_tps = std::round((rd_u32(eb.data() + 8) / 10.0f) * 10.0f) / 10.0f;
                        out.ex_cfg.min_rpm = rd_u32(eb.data() + 12);
                        out.ex_cfg.max_rpm = rd_u32(eb.data() + 16);
                        out.ex_cfg.flags = (sz >= 22) ? rd_u16(eb.data() + 20) : 0;
                        out.ex_cfg.has_limits = (sz >= 38);
                        out.ex_cfg.max_fuel_change = (sz >= 26) ? rd_i32(eb.data() + 22) : 0;
                        out.ex_cfg.min_fuel_change = (sz >= 30) ? rd_i32(eb.data() + 26) : 0;
                        out.ex_cfg.max_ign_change  = (sz >= 34) ? rd_i32(eb.data() + 30) : 0;
                        out.ex_cfg.min_ign_change  = (sz >= 38) ? rd_i32(eb.data() + 34) : 0;
                    }
                }
            }
        }
    }

    // RWFlashAddressTable -> Device
    if (is_valid_flash_addr(out.default_addrs.rw_flash_addr_table_addr)) {
        std::vector<uint8_t> rw;
        std::string tmp_err;
        if (read_memory(out.default_addrs.rw_flash_addr_table_addr, 20, rw, tmp_err)) {
            uint32_t rwsz = rd_u32(rw.data());
            if (rwsz == 0 || rwsz > 20) rwsz = 20;
            uint32_t dev_addr = (rwsz >= 8) ? rd_u32(rw.data() + 4) : 0;
            if (is_valid_flash_addr(dev_addr)) {
                std::vector<uint8_t> db;
                if (read_memory(dev_addr, 24, db, tmp_err)) {
                    uint32_t dsz = rd_u32(db.data());
                    if (dsz == 0 || dsz > 24) dsz = 24;
                    if (dsz >= 5)  out.dev_cfg.rpm_source = db[4];
                    if (dsz >= 6)  out.dev_cfg.default_map_position = db[5];
                    if (dsz >= 7)  out.dev_cfg.dual_slope_threshold = db[6] ? db[6] : 60;
                    if (dsz >= 8)  out.dev_cfg.dual_slope_step_size = db[7] ? db[7] : 2;
                    if (dsz >= 12) out.dev_cfg.max_fuel_enrichment = rd_i32(db.data() + 8) / 100.0f;
                    if (dsz >= 16) out.dev_cfg.max_fuel_enleanment = rd_i32(db.data() + 12) / -100.0f;
                    if (dsz >= 20) out.dev_cfg.max_ign_advance = rd_i32(db.data() + 16) / 100.0f;
                    if (dsz >= 24) out.dev_cfg.max_ign_retard = rd_i32(db.data() + 20) / -100.0f;
                }
            }
        }
    }

    // FramAddressTable -> FeatureAddressTable + TPS + AccelPump + QuickShift + LaunchControl
    if (is_valid_fram_addr(out.default_addrs.fram_addr_table_addr)) {
        std::vector<uint8_t> fa;
        std::string tmp_err;
        if (read_memory(out.default_addrs.fram_addr_table_addr, 68, fa, tmp_err)) {
            out.fram_addrs.size = rd_u32(fa.data() + 0);
            out.fram_addrs.feature_addr_table = norm_fram_addr(rd_u32(fa.data() + 4));
            out.fram_addrs.tps_config = norm_fram_addr(rd_u32(fa.data() + 8));
            out.fram_addrs.speed_gear_config = norm_fram_addr(rd_u32(fa.data() + 12));
            out.fram_addrs.j1850_config = norm_fram_addr(rd_u32(fa.data() + 16));
            out.fram_addrs.engine_temp_config = norm_fram_addr(rd_u32(fa.data() + 20));
            out.fram_addrs.pressure_config = norm_fram_addr(rd_u32(fa.data() + 24));
            out.fram_addrs.system_voltage_config = norm_fram_addr(rd_u32(fa.data() + 28));
            out.fram_addrs.wideband_config = norm_fram_addr(rd_u32(fa.data() + 32));
            out.fram_addrs.o2_config = norm_fram_addr(rd_u32(fa.data() + 36));
            out.fram_addrs.trim_pot_config = norm_fram_addr(rd_u32(fa.data() + 40));
            out.fram_addrs.pw_tuning_config = norm_fram_addr(rd_u32(fa.data() + 44));
            out.fram_addrs.network_config = norm_fram_addr(rd_u32(fa.data() + 48));
            out.fram_addrs.can_rx_config = norm_fram_addr(rd_u32(fa.data() + 52));
            out.fram_addrs.can_tx_config = norm_fram_addr(rd_u32(fa.data() + 56));
            out.fram_addrs.multi_map_config = norm_fram_addr(rd_u32(fa.data() + 60));
            out.fram_addrs.global_trim_config = norm_fram_addr(rd_u32(fa.data() + 64));

            // TPS Config (52 bytes)
            if (is_valid_fram_addr(out.fram_addrs.tps_config)) {
                std::vector<uint8_t> tb;
                if (read_memory(out.fram_addrs.tps_config, 52, tb, tmp_err)) {
                    uint32_t tsz = rd_u32(tb.data() + 0);
                    if (tsz == 0 || tsz > 52) tsz = 52;
                    out.tps_cfg.present = true;
                    out.tps_cfg.address = out.fram_addrs.tps_config;
                    out.tps_cfg.size = tsz;
                    if (tsz >= 5)  out.tps_cfg.mode = tb[4];
                    if (tsz >= 6)  out.tps_cfg.analog_channel = tb[5];
                    if (tsz >= 8)  out.tps_cfg.sample_interval = rd_u16(tb.data() + 6);
                    if (tsz >= 9)  out.tps_cfg.average_count = tb[8];
                    if (tsz >= 11) out.tps_cfg.roc_interval = rd_u16(tb.data() + 9);
                    if (tsz >= 12) out.tps_cfg.num_translations = tb[11];
                    for (int i = 0; i < 10; ++i) {
                        if (tsz >= static_cast<uint32_t>(14 + i * 2)) out.tps_cfg.voltages_mv[i] = rd_u16(tb.data() + 12 + i * 2);
                        if (tsz >= static_cast<uint32_t>(34 + i * 2)) out.tps_cfg.tps_x10[i] = rd_u16(tb.data() + 32 + i * 2);
                    }
                }
            }

            // FeatureAddressTable (44 bytes)
            if (is_valid_fram_addr(out.fram_addrs.feature_addr_table)) {
                std::vector<uint8_t> ft;
                if (read_memory(out.fram_addrs.feature_addr_table, 44, ft, tmp_err)) {
                    uint32_t fsz = rd_u32(ft.data() + 0);
                    if (fsz == 0 || fsz > 44) fsz = 44;
                    out.feature_addrs.address = out.fram_addrs.feature_addr_table;
                    out.feature_addrs.size = fsz;
                    if (fsz >= 8)  out.feature_addrs.flags = rd_u32(ft.data() + 4);
                    if (fsz >= 12) out.feature_addrs.map_switch = norm_fram_addr(rd_u32(ft.data() + 8));
                    if (fsz >= 16) out.feature_addrs.quick_shifter = norm_fram_addr(rd_u32(ft.data() + 12));
                    if (fsz >= 20) out.feature_addrs.rev_limiter = norm_fram_addr(rd_u32(ft.data() + 16));
                    if (fsz >= 24) out.feature_addrs.rev_xtend = norm_fram_addr(rd_u32(ft.data() + 20));
                    if (fsz >= 28) out.feature_addrs.start_fuel = norm_fram_addr(rd_u32(ft.data() + 24));
                    if (fsz >= 32) out.feature_addrs.accel_pump = norm_fram_addr(rd_u32(ft.data() + 28));
                    if (fsz >= 36) out.feature_addrs.auto_tune = norm_fram_addr(rd_u32(ft.data() + 32));
                    if (fsz >= 40) out.feature_addrs.launch_control = norm_fram_addr(rd_u32(ft.data() + 36));
                    if (fsz >= 44) out.feature_addrs.speed_limiter = norm_fram_addr(rd_u32(ft.data() + 40));

                    if (is_valid_fram_addr(out.feature_addrs.accel_pump)) {
                        std::vector<uint8_t> ap;
                        if (read_memory(out.feature_addrs.accel_pump, 10, ap, tmp_err)) {
                            uint32_t asz = rd_u32(ap.data());
                            if (asz == 0 || asz > 10) asz = 10;
                            out.accel_pump.present = true;
                            out.accel_pump.address = out.feature_addrs.accel_pump;
                            out.accel_pump.size = asz;
                            if (asz >= 5)  out.accel_pump.mode = ap[4];
                            if (asz >= 7)  out.accel_pump.roc_trigger = rd_i16(ap.data() + 5) / 10.0f;
                            if (asz >= 9)  out.accel_pump.duration = rd_u16(ap.data() + 7);
                            if (asz >= 10) out.accel_pump.adjustment = static_cast<int8_t>(ap[9]);
                        }
                    }

                    if (is_valid_fram_addr(out.feature_addrs.quick_shifter)) {
                        std::vector<uint8_t> qs;
                        if (read_memory(out.feature_addrs.quick_shifter, 35, qs, tmp_err)) {
                            uint32_t qsz = rd_u32(qs.data());
                            if (qsz == 0 || qsz > 35) qsz = 35;
                            out.quick_shift.present = true;
                            out.quick_shift.address = out.feature_addrs.quick_shifter;
                            out.quick_shift.size = qsz;
                            if (qsz >= 5)  out.quick_shift.input_channel = qs[4];
                            if (qsz >= 6)  out.quick_shift.trigger_edge = qs[5];
                            if (qsz >= 7)  out.quick_shift.mode = qs[6];
                            if (qsz >= 9)  out.quick_shift.min_rpm = rd_u16(qs.data() + 7);
                            if (qsz >= 11) out.quick_shift.filter_time = rd_u16(qs.data() + 9);
                            for (int i = 0; i < 5; ++i) {
                                if (qsz >= static_cast<uint32_t>(15 + i * 4)) {
                                    out.quick_shift.kill_times_ms[i] = rd_u32(qs.data() + 11 + i * 4) / 1000.0f;
                                }
                            }
                            for (int i = 0; i < 4; ++i) {
                                if (qsz >= static_cast<uint32_t>(32 + i)) out.quick_shift.channel_modes[i] = qs[31 + i];
                            }
                        }
                    }

                    if (is_valid_fram_addr(out.feature_addrs.launch_control)) {
                        std::vector<uint8_t> lc;
                        if (read_memory(out.feature_addrs.launch_control, 33, lc, tmp_err)) {
                            out.launch_ctrl.present = true;
                            out.launch_ctrl.address = out.feature_addrs.launch_control;
                    uint32_t lcsz = rd_u32(lc.data());
                    if (lcsz == 0 || lcsz > 33) lcsz = 33;
                    out.launch_ctrl.size = lcsz;
                    if (lcsz >= 6) out.launch_ctrl.rpm = rd_u16(lc.data() + 4);
                    for (int i = 0; i < 4; ++i) {
                        if (lcsz >= static_cast<uint32_t>(7 + i))      out.launch_ctrl.ch_enabled[i] = (lc[6 + i] & 1) != 0;
                        if (lcsz >= static_cast<uint32_t>(12 + i * 2)) out.launch_ctrl.ch_rpm_offset[i] = rd_u16(lc.data() + 10 + i * 2);
                    }
                    if (lcsz >= 19) out.launch_ctrl.enable_map_pos = lc[18];
                    if (lcsz >= 20) out.launch_ctrl.arm_mode = lc[19];
                    if (lcsz >= 21) out.launch_ctrl.can_mode = lc[20];
                    if (lcsz >= 25) out.launch_ctrl.activate_timer_s = rd_i32(lc.data() + 21) / 1000.0f;
                    if (lcsz >= 29) {
                        out.launch_ctrl.arm_switch.input_channel = lc[25];
                        out.launch_ctrl.arm_switch.trigger_state = lc[26];
                        out.launch_ctrl.arm_switch.filter_time = rd_u16(lc.data() + 27);
                    }
                    if (lcsz >= 33) {
                        out.launch_ctrl.activate_switch.input_channel = lc[29];
                        out.launch_ctrl.activate_switch.trigger_state = lc[30];
                        out.launch_ctrl.activate_switch.filter_time = rd_u16(lc.data() + 31);
                    }
                        }
                    }
                }
            }
        }
    }
    return true;
}

bool Pc6Client::read_map(const DeviceSummary& summary, PvmFile& out, std::string& err) {
    if (!is_valid_fram_addr(summary.default_addrs.table_list_addr)) {
        err = "Invalid TableListAddress in DefaultAddressTable";
        return false;
    }

    std::vector<uint8_t> tl;
    if (!read_memory(summary.default_addrs.table_list_addr, 8, tl, err)) return false;
    uint32_t raw_num = rd_u32(tl.data() + 0);
    uint32_t hdrs_addr = rd_u32(tl.data() + 4) | 0x80000000u;

    PvmDeviceMap dev;
    dev.type = PvmDeviceType::PC5;
    dev.map_type = summary.mfg.map_type;
    dev.ds_threshold = summary.dev_cfg.dual_slope_threshold ? summary.dev_cfg.dual_slope_threshold : 60;
    dev.ds_slope = summary.dev_cfg.dual_slope_step_size ? summary.dev_cfg.dual_slope_step_size : 2;
    dev.system_info = summary.sys_info;
    dev.max_fuel_enrichment = summary.dev_cfg.max_fuel_enrichment;
    dev.max_fuel_enleanment = summary.dev_cfg.max_fuel_enleanment;
    dev.max_ign_advance = summary.dev_cfg.max_ign_advance;
    dev.max_ign_retard = summary.dev_cfg.max_ign_retard;
    if (summary.ex_cfg.present) {
        dev.has_ex_limits = true;
        dev.min_ex_tps = summary.ex_cfg.min_tps;
        dev.max_ex_tps = summary.ex_cfg.max_tps;
        dev.min_ex_rpm = summary.ex_cfg.min_rpm;
        dev.max_ex_rpm = summary.ex_cfg.max_rpm;
    }

    if ((raw_num & 0xF0000000u) != 0) {
        dev.map_locked = true;
        raw_num &= 0x7FFFFFFFu;
    }
    if (raw_num == 0 || raw_num >= 500) {
        err = "Device has invalid or empty table header list (" + std::to_string(raw_num) + ")";
        return false;
    }

    std::vector<uint8_t> hdr_bytes;
    if (!read_memory(hdrs_addr, raw_num * 16, hdr_bytes, err)) return false;

    auto find_or_read_axis = [&](uint32_t rel_addr) -> int {
        for (size_t i = 0; i < dev.axes.size(); ++i) {
            if (dev.axes[i].address == rel_addr) return static_cast<int>(i);
        }
        std::vector<uint8_t> ab;
        if (!read_memory(rel_addr | 0x80000000u, 192, ab, err)) return -1;
        PvmAxis ax;
        ax.address = rel_addr;
        if (!PvmAxis::deserialize(ab.data(), ab.size(), ax, nullptr, err)) return -1;
        dev.axes.push_back(std::move(ax));
        return static_cast<int>(dev.axes.size() - 1);
    };

    for (uint32_t i = 0; i < raw_num; ++i) {
        PvmTableHeader hdr = PvmTableHeader::deserialize(hdr_bytes.data() + i * 16);
        int existing = -1;
        for (size_t t = 0; t < dev.tables.size(); ++t) {
            if (dev.tables[t].address == hdr.data_address &&
                dev.tables[t].position == hdr.position &&
                dev.tables[t].table_class == hdr.table_class) {
                existing = static_cast<int>(t);
                break;
            }
        }
        if (existing >= 0) {
            dev.tables[existing].device_channels_mask |= get_device_channel_bit(hdr.channel);
            dev.tables[existing].gears_mask |= hdr.table_id;
            continue;
        }

        PvmTable tbl;
        tbl.address = hdr.data_address;
        tbl.position = hdr.position;
        tbl.table_class = hdr.table_class;
        tbl.dimension = hdr.dimension;
        tbl.channel = hdr.channel;
        tbl.device_channels_mask = get_device_channel_bit(hdr.channel);
        tbl.gears_mask = hdr.table_id;

        tbl.x_axis_index = find_or_read_axis(hdr.x_axis_address);
        if (tbl.x_axis_index < 0) return false;
        tbl.nx = dev.axes[tbl.x_axis_index].values.size();

        if (hdr.dimension == 1) {
            tbl.y_axis_index = find_or_read_axis(hdr.y_axis_address);
            if (tbl.y_axis_index < 0) return false;
            tbl.ny = dev.axes[tbl.y_axis_index].values.size();
        } else {
            tbl.y_axis_index = -1;
            tbl.ny = 1;
        }

        PvmTableChannelType ct = PvmTableChannelType::None;
        int prec = 0;
        get_table_channel_info(hdr.channel, ct, prec);
        if (ct == PvmTableChannelType::None) get_table_class_info(hdr.table_class, ct, prec);

        size_t elem_sz = (ct == PvmTableChannelType::U16 || ct == PvmTableChannelType::S16) ? 2
                       : ((ct == PvmTableChannelType::U32 || ct == PvmTableChannelType::S32) ? 4 : 1);
        size_t total_cells = tbl.nx * tbl.ny;

        std::vector<uint8_t> cell_bytes;
        if (!read_memory(hdr.data_address | 0x80000000u, total_cells * elem_sz, cell_bytes, err)) return false;

        tbl.values.resize(total_cells);
        size_t p = 0;
        double scale = pow10i(prec);
        for (size_t idx = 0; idx < total_cells; ++idx) {
            double raw_v = 0.0;
            switch (ct) {
                case PvmTableChannelType::U8:
                    raw_v = cell_bytes[p++] / scale; break;
                case PvmTableChannelType::S8:
                    raw_v = static_cast<int8_t>(cell_bytes[p++]) / scale; break;
                case PvmTableChannelType::DS8:
                    tbl.values[idx] = decode_ds8(cell_bytes[p++], prec, dev.ds_threshold, dev.ds_slope); continue;
                case PvmTableChannelType::U16:
                    raw_v = rd_u16(&cell_bytes[p]) / scale; p += 2; break;
                case PvmTableChannelType::S16:
                    raw_v = rd_i16(&cell_bytes[p]) / scale; p += 2; break;
                case PvmTableChannelType::U32:
                    raw_v = rd_u32(&cell_bytes[p]) / scale; p += 4; break;
                case PvmTableChannelType::S32:
                    raw_v = rd_i32(&cell_bytes[p]) / scale; p += 4; break;
                default:
                    raw_v = 0.0; break;
            }
            tbl.values[idx] = static_cast<float>(std::round(raw_v * scale) / scale);
        }
        dev.tables.push_back(std::move(tbl));
    }

    // Read map notes at 0x80007800 (256B per position)
    std::vector<int> positions;
    for (const auto& t : dev.tables) {
        if (std::find(positions.begin(), positions.end(), t.position) == positions.end()) {
            positions.push_back(t.position);
        }
    }
    for (int pos : positions) {
        if (pos < 1 || pos > 8) continue;
        std::vector<uint8_t> nb;
        std::string nerr;
        if (read_memory(0x80007800u + static_cast<uint32_t>(pos - 1) * 256u, 256, nb, nerr)) {
            const char* np = reinterpret_cast<const char*>(nb.data());
            size_t slen = strnlen(np, 256);
            dev.notes.push_back({pos, std::string(np, slen)});
        }
    }

    out = PvmFile{};
    out.version = (summary.boot.board_id >= 61) ? 5 : 2;
    out.devices.push_back(std::move(dev));
    return true;
}

bool Pc6Client::write_map(const DeviceSummary& summary, const PvmDeviceMap& map_in,
                          bool enforce_pc6_limits, std::string& err) {
    if (!is_valid_fram_addr(summary.default_addrs.table_list_addr)) {
        err = "Invalid TableListAddress";
        return false;
    }

    PvmDeviceMap map = map_in;
    if (enforce_pc6_limits) {
        bool use_ex = summary.ex_cfg.present && summary.ex_cfg.has_limits &&
                      (summary.ex_cfg.max_fuel_change != 0 || summary.ex_cfg.min_fuel_change != 0);
        float fuel_hi = use_ex ? static_cast<float>(summary.ex_cfg.max_fuel_change) : 15.0f;
        float fuel_lo = use_ex ? static_cast<float>(summary.ex_cfg.min_fuel_change) : -15.0f;
        float ign_hi  = use_ex ? static_cast<float>(summary.ex_cfg.max_ign_change)  : 8.0f;
        float ign_lo  = use_ex ? static_cast<float>(summary.ex_cfg.min_ign_change)  : -8.0f;
        if (fuel_lo > fuel_hi) std::swap(fuel_lo, fuel_hi);
        if (ign_lo > ign_hi) std::swap(ign_lo, ign_hi);
        for (auto& t : map.tables) {
            if (t.table_class == static_cast<uint8_t>(PvmTableClass::FuelAdjustment)) {
                for (float& v : t.values) v = std::clamp(v, fuel_lo, fuel_hi);
            } else if (t.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)) {
                for (float& v : t.values) v = std::clamp(v, ign_lo, ign_hi);
            }
        }
    }

    FramMapBlobs blobs;
    if (!build_fram_map_blobs(map, summary.default_addrs.table_list_addr, blobs, err)) {
        return false;
    }

    if (!enter_edit_mode(err)) return false;

    bool ok = write_fram(summary.default_addrs.table_list_addr, blobs.header_and_axes, err) &&
              write_fram(0x80000000u, blobs.table_data, err) &&
              write_fram(0x80007800u, blobs.notes_data, err);

    std::string exit_err;
    if (!exit_edit_mode(exit_err)) {
        if (ok) { err = exit_err; ok = false; }
    }
    return ok;
}

bool Pc6Client::read_channels(const std::vector<uint8_t>& ids, std::vector<ChannelReading>& out, std::string& err) {
    out.clear();
    if (ids.empty()) return true;

    size_t expected = 0;
    for (uint8_t id : ids) expected += static_cast<size_t>(channel_value_size(id));

    UsbV3Message resp;
    if (!session_.exchange(static_cast<uint16_t>(MainUsbCommand::GetChannelStatus), ids, resp, 500, err, 2)) {
        return false;
    }
    if (resp.data.size() != expected) {
        err = "GetChannelStatus length mismatch (expected " + std::to_string(expected) +
              ", got " + std::to_string(resp.data.size()) + ")";
        return false;
    }

    size_t pos = 0;
    out.reserve(ids.size());
    for (uint8_t id : ids) {
        uint8_t t = channel_value_type(id);
        int prec = channel_value_precision(id);
        double raw = 0.0;
        switch (t) {
            case 0: raw = resp.data[pos++]; break;
            case 1: raw = static_cast<int8_t>(resp.data[pos++]); break;
            case 2: raw = rd_u16(&resp.data[pos]); pos += 2; break;
            case 3: raw = rd_i16(&resp.data[pos]); pos += 2; break;
            case 4: raw = rd_u32(&resp.data[pos]); pos += 4; break;
            case 5: raw = rd_i32(&resp.data[pos]); pos += 4; break;
            default: break;
        }
        double val = (prec > 0) ? (raw / pow10i(prec)) : raw;
        out.push_back({id, static_cast<float>(val)});
    }
    return true;
}

bool Pc6Client::read_live_telemetry(LiveTelemetry& out, std::string& err) {
    // Request core live channels in one single GetChannelStatus round-trip!
    static const std::vector<uint8_t> kIds = {
        28,  // EngineRPM (U16, 0)
        197, // TPS (U16, 1)
        117, // TPSVolts (U16, 3)
        29,  // Speed (U16, 2)
        31,  // Gear (U8, 0)
        27,  // MapPosition (U8, 0)
        35,  // DutyCycleIn0 (U16, 2)
        42,  // DutyCycleOut0 (U16, 2)
        46,  // Adjustment0 (S32, 2)
        113, // EngineTemperature (S16, 1)
        120, // SystemVoltage (U16, 0 -> mV or V*100)
        224, // WB2AFR0 (U16, 2)
        225, // WB2Lambda0 (U16, 3)
        124, // TargetAFR0 (U8, 1)
        193, // CPULoad (U8, 0)
        195, // NumberOfErrors (U8, 0)
    };
    std::vector<ChannelReading> r;
    if (!read_channels(kIds, r, err)) return false;
    out.rpm = r[0].value;
    out.tps = r[1].value;
    out.tps_volts = r[2].value;
    out.speed = r[3].value;
    out.gear = static_cast<int>(r[4].value);
    out.map_position = static_cast<int>(r[5].value);
    out.duty_in = r[6].value;
    out.duty_out = r[7].value;
    out.fuel_adj = r[8].value;
    out.engine_temp = r[9].value;
    out.battery_volts = (r[10].value > 100.0f) ? (r[10].value / 1000.0f) : r[10].value;
    out.afr0 = r[11].value;
    out.lambda0 = r[12].value;
    out.target_afr0 = r[13].value;
    out.cpu_load = r[14].value;
    out.error_count = static_cast<int>(r[15].value);
    return true;
}

static void trim_config_blob(std::vector<uint8_t>& b, uint32_t cfg_size) {
    if (cfg_size >= 4 && cfg_size < b.size()) {
        wr_u32(&b[0], cfg_size);
        b.resize(cfg_size);
    }
}

bool Pc6Client::write_feature_flags(uint32_t feature_table_addr, uint32_t flags, std::string& err) {
    uint32_t addr = norm_fram_addr(feature_table_addr);
    if (!is_valid_fram_addr(addr)) {
        err = "FeatureAddressTable address unavailable";
        return false;
    }
    std::vector<uint8_t> b(4, 0);
    wr_u32(&b[0], flags);
    if (!write_fram(addr + 4, b, err)) return false;
    if (!clear_errors(err)) return false;
    return update_device(err);
}

bool Pc6Client::write_tps_calibration(const TpsConfig& cfg, std::string& err) {
    uint32_t addr = norm_fram_addr(cfg.address);
    if (!cfg.present || !is_valid_fram_addr(addr)) {
        err = "TPS config address unavailable";
        return false;
    }
    std::vector<uint8_t> b(52, 0);
    wr_u32(&b[0], 52);
    b[4] = cfg.mode;
    b[5] = cfg.analog_channel;
    wr_u16(&b[6], cfg.sample_interval);
    b[8] = cfg.average_count;
    wr_u16(&b[9], cfg.roc_interval);
    b[11] = cfg.num_translations;
    for (int i = 0; i < 10; ++i) {
        wr_u16(&b[12 + i * 2], cfg.voltages_mv[i]);
        wr_u16(&b[32 + i * 2], cfg.tps_x10[i]);
    }
    trim_config_blob(b, cfg.size);
    if (!write_fram(addr, b, err)) return false;
    if (!clear_errors(err)) return false;
    return update_device(err);
}

bool Pc6Client::write_accel_pump(const AccelPumpConfig& cfg, std::string& err) {
    uint32_t addr = norm_fram_addr(cfg.address);
    if (!cfg.present || !is_valid_fram_addr(addr)) {
        err = "AccelPump config address unavailable";
        return false;
    }
    std::vector<uint8_t> b(10, 0);
    wr_u32(&b[0], 10);
    b[4] = cfg.mode;
    int16_t roc = static_cast<int16_t>(std::round(cfg.roc_trigger * 10.0f));
    wr_u16(&b[5], static_cast<uint16_t>(roc));
    wr_u16(&b[7], cfg.duration);
    b[9] = static_cast<uint8_t>(cfg.adjustment);
    trim_config_blob(b, cfg.size);
    if (!write_fram(addr, b, err)) return false;
    if (!clear_errors(err)) return false;
    return update_device(err);
}

bool Pc6Client::write_quick_shift(const QuickShiftConfig& cfg, std::string& err) {
    uint32_t addr = norm_fram_addr(cfg.address);
    if (!cfg.present || !is_valid_fram_addr(addr)) {
        err = "QuickShift config address unavailable";
        return false;
    }
    std::vector<uint8_t> b(35, 0);
    wr_u32(&b[0], 35);
    b[4] = cfg.input_channel;
    b[5] = cfg.trigger_edge;
    b[6] = cfg.mode;
    wr_u16(&b[7], cfg.min_rpm);
    wr_u16(&b[9], cfg.filter_time);
    for (int i = 0; i < 5; ++i) {
        float ms = std::max(0.0f, cfg.kill_times_ms[i]);
        wr_u32(&b[11 + i * 4], static_cast<uint32_t>(std::round(ms * 1000.0f)));
    }
    for (int i = 0; i < 4; ++i) b[31 + i] = cfg.channel_modes[i];
    trim_config_blob(b, cfg.size);
    if (!write_fram(addr, b, err)) return false;
    if (!clear_errors(err)) return false;
    return update_device(err);
}

bool Pc6Client::write_launch_control(const LaunchControlConfig& cfg, std::string& err) {
    uint32_t addr = norm_fram_addr(cfg.address);
    if (!cfg.present || !is_valid_fram_addr(addr)) {
        err = "LaunchControl config address unavailable";
        return false;
    }
    std::vector<uint8_t> b(33, 0);
    wr_u32(&b[0], 33);
    wr_u16(&b[4], cfg.rpm);
    for (int i = 0; i < 4; ++i) {
        b[6 + i] = cfg.ch_enabled[i] ? 1 : 0;
        wr_u16(&b[10 + i * 2], cfg.ch_rpm_offset[i]);
    }
    b[18] = cfg.enable_map_pos;
    b[19] = cfg.arm_mode;
    b[20] = cfg.can_mode;
    int32_t timer_ms = static_cast<int32_t>(std::round(static_cast<double>(cfg.activate_timer_s) * 1000.0));
    wr_u32(&b[21], static_cast<uint32_t>(timer_ms));
    b[25] = cfg.arm_switch.input_channel;
    b[26] = cfg.arm_switch.trigger_state;
    wr_u16(&b[27], cfg.arm_switch.filter_time);
    b[29] = cfg.activate_switch.input_channel;
    b[30] = cfg.activate_switch.trigger_state;
    wr_u16(&b[31], cfg.activate_switch.filter_time);
    trim_config_blob(b, cfg.size);
    if (!write_fram(addr, b, err)) return false;
    if (!clear_errors(err)) return false;
    return update_device(err);
}

} // namespace openpc6
