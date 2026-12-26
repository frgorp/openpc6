#include "pvm_format.hpp"
#if defined(__has_include)
#  if __has_include("local_base_map.hpp")
#    include "local_base_map.hpp"
#  endif
#endif
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__linux__)
#  include <unistd.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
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
void push_u32(std::vector<uint8_t>& b, uint32_t v) {
    uint8_t tmp[4];
    wr_u32(tmp, v);
    b.insert(b.end(), tmp, tmp + 4);
}
void push_i32(std::vector<uint8_t>& b, int32_t v) {
    push_u32(b, static_cast<uint32_t>(v));
}

double pow10i(int p) {
    double r = 1.0;
    for (int i = 0; i < p; ++i) r *= 10.0;
    return r;
}
float round_prec(double v, int prec) {
    double scale = pow10i(prec);
    return static_cast<float>(std::round(v * scale) / scale);
}

// Exact match to PVMAxis::GetChannelType & GetChannelPrecision
void get_axis_channel_info(uint8_t ch, int& type, int& prec) {
    // AxisChannelType: 1=U8, 2=S8, 3=U16, 4=S16, 5=U32, 6=S32
    if (ch == 28) { type = 3; prec = 0; }        // EngineRPM
    else if (ch == 197) { type = 3; prec = 1; }  // ThrottlePosition
    else if (ch == 119) { type = 4; prec = 2; }  // Pressure
    else { type = 3; prec = 0; }
}
} // namespace

void get_table_channel_info(uint8_t ch, PvmTableChannelType& type, int& precision) {
    precision = 0;
    switch (ch) {
        case 208: case 209: case 210: case 211:
            type = PvmTableChannelType::DS8; precision = 0; return;
        case 212: case 213: case 214: case 215:
        case 122: case 123: case 126: case 127:
            type = PvmTableChannelType::S8; precision = 0; return;
        case 124: case 125:
            type = PvmTableChannelType::U8; precision = 1; return;
        default:
            type = PvmTableChannelType::None; precision = 0; return;
    }
}

void get_table_class_info(uint8_t tc, PvmTableChannelType& type, int& precision) {
    switch (static_cast<PvmTableClass>(tc)) {
        case PvmTableClass::FuelAdjustment:
        case PvmTableClass::BaseFuelAdjustment:
            type = PvmTableChannelType::DS8; precision = 0; return;
        case PvmTableClass::IgnitionAdjustment:
        case PvmTableClass::BaseIgnitionAdjustment:
        case PvmTableClass::AutoTuneIntegrator:
        case PvmTableClass::AutoTuneTrim:
            type = PvmTableChannelType::S8; precision = 0; return;
        case PvmTableClass::AutoTuneTargetAFR:
            type = PvmTableChannelType::U8; precision = 1; return;
        default:
            type = PvmTableChannelType::None; precision = 0; return;
    }
}

uint8_t get_header_channel(uint8_t table_class, uint8_t single_bit) {
    int idx = 0;
    if (single_bit == 1) idx = 0;
    else if (single_bit == 2) idx = 1;
    else if (single_bit == 4) idx = 2;
    else if (single_bit == 8) idx = 3;
    else return 0;

    switch (static_cast<PvmTableClass>(table_class)) {
        case PvmTableClass::FuelAdjustment:
        case PvmTableClass::BaseFuelAdjustment:
            return static_cast<uint8_t>(208 + idx);
        case PvmTableClass::IgnitionAdjustment:
        case PvmTableClass::BaseIgnitionAdjustment:
            return static_cast<uint8_t>(212 + idx);
        case PvmTableClass::AutoTuneTargetAFR:
            return idx < 2 ? static_cast<uint8_t>(124 + idx) : 0;
        case PvmTableClass::AutoTuneIntegrator:
            return idx < 2 ? static_cast<uint8_t>(122 + idx) : 0;
        case PvmTableClass::AutoTuneTrim:
            return idx < 2 ? static_cast<uint8_t>(126 + idx) : 0;
        default:
            return 0;
    }
}

uint8_t get_device_channel_bit(uint8_t ch) {
    switch (ch) {
        case 208: case 212: case 122: case 124: case 126: return 1;
        case 209: case 213: case 123: case 125: case 127: return 2;
        case 210: case 214: return 4;
        case 211: case 215: return 8;
        default: return 0;
    }
}

float decode_ds8(uint8_t raw, int precision, int ds_threshold, int ds_slope) {
    float v = round_prec(static_cast<double>(raw) / pow10i(precision), precision) - 100.0f;
    if (v > static_cast<float>(ds_threshold)) {
        v = static_cast<float>(ds_threshold) + (v - static_cast<float>(ds_threshold)) * static_cast<float>(ds_slope);
    }
    return v;
}

uint8_t encode_ds8(float val, int precision, int ds_threshold, int ds_slope) {
    double v = static_cast<double>(val);
    if (v > static_cast<double>(ds_threshold) && ds_slope > 0) {
        v = static_cast<double>(ds_threshold) + (v - static_cast<double>(ds_threshold)) / static_cast<double>(ds_slope);
    }
    v += 100.0;
    double scaled = std::round(v * pow10i(precision));
    if (scaled < 0.0) scaled = 0.0;
    if (scaled > 255.0) scaled = 255.0;
    return static_cast<uint8_t>(scaled);
}

std::array<uint8_t, 11> PvmSystemInfo::serialize() const {
    std::array<uint8_t, 11> b{};
    b[0] = num_channels;
    b[1] = num_cylinders;
    b[2] = num_gears;
    for (int i = 0; i < 4; ++i) b[3 + i] = associated_cylinders[i];
    for (int i = 0; i < 4; ++i) b[7 + i] = channel_types[i];
    return b;
}

PvmSystemInfo PvmSystemInfo::deserialize(const uint8_t* d) {
    PvmSystemInfo s;
    s.num_channels = d[0];
    s.num_cylinders = d[1];
    s.num_gears = d[2];
    for (int i = 0; i < 4; ++i) s.associated_cylinders[i] = d[3 + i];
    for (int i = 0; i < 4; ++i) s.channel_types[i] = d[7 + i];
    return s;
}

std::array<uint8_t, 15> PvmWidebandInfo::serialize() const {
    std::array<uint8_t, 15> b{};
    b[4] = num_modules;
    b[10] = module_cylinder_flags[0];
    b[14] = module_cylinder_flags[1];
    return b;
}

PvmWidebandInfo PvmWidebandInfo::deserialize(const uint8_t* d) {
    PvmWidebandInfo w;
    w.num_modules = d[4];
    w.module_cylinder_flags[0] = d[10];
    w.module_cylinder_flags[1] = d[14];
    return w;
}

size_t PvmAxis::binary_size() const {
    int t = 0, p = 0;
    get_axis_channel_info(channel, t, p);
    size_t elem_sz = (t == 3 || t == 4) ? 2 : ((t == 5 || t == 6) ? 4 : 1);
    return 4 + values.size() * elem_sz;
}

std::vector<uint8_t> PvmAxis::serialize() const {
    int t = 0, p = 0;
    get_axis_channel_info(channel, t, p);
    std::vector<uint8_t> b(binary_size(), 0);
    b[0] = static_cast<uint8_t>(values.size());
    b[1] = channel;
    size_t pos = 4;
    double scale = pow10i(p);
    for (float fv : values) {
        double scaled = std::round(static_cast<double>(fv) * scale);
        if (t == 3) {
            uint16_t u = static_cast<uint16_t>(std::clamp(scaled, 0.0, 65535.0));
            wr_u16(&b[pos], u);
            pos += 2;
        } else if (t == 4) {
            int16_t s = static_cast<int16_t>(std::clamp(scaled, -32768.0, 32767.0));
            wr_u16(&b[pos], static_cast<uint16_t>(s));
            pos += 2;
        } else {
            b[pos++] = static_cast<uint8_t>(std::clamp(scaled, 0.0, 255.0));
        }
    }
    return b;
}

bool PvmAxis::deserialize(const uint8_t* data, size_t len, PvmAxis& out, size_t* bytes_consumed, std::string& err) {
    if (len < 4) { err = "Axis buffer too short"; return false; }
    uint8_t count = data[0];
    uint8_t ch = data[1];
    if (count == 0 || count >= 192) { err = "Invalid axis count"; return false; }
    int t = 0, p = 0;
    get_axis_channel_info(ch, t, p);
    size_t elem_sz = (t == 3 || t == 4) ? 2 : ((t == 5 || t == 6) ? 4 : 1);
    size_t need = 4 + count * elem_sz;
    if (len < need) { err = "Truncated axis data"; return false; }

    out.channel = ch;
    out.values.resize(count);
    size_t pos = 4;
    double scale = pow10i(p);
    for (size_t i = 0; i < count; ++i) {
        double raw = 0.0;
        if (t == 1) { raw = data[pos++]; }
        else if (t == 2) { raw = static_cast<int8_t>(data[pos++]); }
        else if (t == 3) { raw = rd_u16(&data[pos]); pos += 2; }
        else if (t == 4) { raw = rd_i16(&data[pos]); pos += 2; }
        else if (t == 5) { raw = rd_u32(&data[pos]); pos += 4; }
        else if (t == 6) { raw = rd_i32(&data[pos]); pos += 4; }
        out.values[i] = round_prec(raw / scale, p);
    }
    if (bytes_consumed) *bytes_consumed = need;
    return true;
}

std::array<uint8_t, 16> PvmTableHeader::serialize() const {
    std::array<uint8_t, 16> b{};
    uint32_t w0 = static_cast<uint32_t>(position & 0x3F);
    if (valid) w0 |= 0x40u;
    if (dimension == 1) w0 |= 0x80u;
    w0 |= static_cast<uint32_t>(table_class) << 8;
    w0 |= static_cast<uint32_t>(table_id) << 16;
    w0 |= static_cast<uint32_t>(channel) << 24;
    wr_u32(&b[0], w0);
    wr_u32(&b[4], x_axis_address);
    wr_u32(&b[8], y_axis_address);
    wr_u32(&b[12], data_address);
    return b;
}

PvmTableHeader PvmTableHeader::deserialize(const uint8_t* d) {
    PvmTableHeader h;
    uint32_t w0 = rd_u32(&d[0]);
    h.position = static_cast<uint8_t>(w0 & 0x3F);
    h.valid = (w0 & 0x40u) != 0;
    h.dimension = (w0 & 0x80u) ? 1 : 0;
    h.table_class = static_cast<uint8_t>((w0 >> 8) & 0xFF);
    h.table_id = static_cast<uint8_t>((w0 >> 16) & 0xFF);
    h.channel = static_cast<uint8_t>((w0 >> 24) & 0xFF);
    h.x_axis_address = rd_u32(&d[4]) & 0x7FFFFFFFu;
    h.y_axis_address = rd_u32(&d[8]) & 0x7FFFFFFFu;
    h.data_address = rd_u32(&d[12]) & 0x7FFFFFFFu;
    return h;
}

std::string PvmTable::display_name() const {
    std::string cls;
    switch (static_cast<PvmTableClass>(table_class)) {
        case PvmTableClass::FuelAdjustment:          cls = "Fuel"; break;
        case PvmTableClass::IgnitionAdjustment:      cls = "Ignition"; break;
        case PvmTableClass::SecondaryFuelAdjustment: cls = "Secondary Fuel"; break;
        case PvmTableClass::BaseFuelAdjustment:      cls = "Base Fuel (PC6)"; break;
        case PvmTableClass::BaseIgnitionAdjustment:  cls = "Base Ignition (PC6)"; break;
        case PvmTableClass::AutoTuneTargetAFR:       cls = "Target AFR"; break;
        case PvmTableClass::AutoTuneIntegrator:      cls = "AutoTune Integrator"; break;
        case PvmTableClass::AutoTuneTrim:            cls = "AutoTune Trim"; break;
        default: cls = "Table " + std::to_string(table_class); break;
    }
    std::ostringstream oss;
    oss << "Map " << static_cast<int>(position) << " - " << cls;
    if (device_channels_mask != 0x0F && device_channels_mask != 0) {
        oss << " [Ch";
        for (int i = 0; i < 4; ++i) {
            if (device_channels_mask & (1u << i)) oss << (i + 1);
        }
        oss << "]";
    }
    if (gears_mask != 0x3F && gears_mask != 0) {
        oss << " [G";
        for (int i = 0; i < 6; ++i) {
            if (gears_mask & (1u << i)) oss << (i + 1);
        }
        oss << "]";
    }
    return oss.str();
}

size_t PvmTable::binary_size() const {
    PvmTableChannelType t = PvmTableChannelType::None;
    int prec = 0;
    get_table_class_info(table_class, t, prec);
    size_t elem_sz = 1;
    if (t == PvmTableChannelType::U16 || t == PvmTableChannelType::S16) elem_sz = 2;
    else if (t == PvmTableChannelType::U32 || t == PvmTableChannelType::S32) elem_sz = 4;
    return nx * (dimension == 1 ? ny : 1) * elem_sz;
}

std::vector<uint8_t> PvmTable::serialize(int ds_threshold, int ds_slope) const {
    PvmTableChannelType t = PvmTableChannelType::None;
    int prec = 0;
    get_table_class_info(table_class, t, prec);
    size_t rows = (dimension == 1 ? ny : 1);
    std::vector<uint8_t> out;
    out.reserve(binary_size());
    double scale = pow10i(prec);
    for (size_t y = 0; y < rows; ++y) {
        for (size_t x = 0; x < nx; ++x) {
            float fv = (y * nx + x < values.size()) ? values[y * nx + x] : 0.0f;
            switch (t) {
                case PvmTableChannelType::DS8:
                    out.push_back(encode_ds8(fv, prec, ds_threshold, ds_slope));
                    break;
                case PvmTableChannelType::U8: {
                    double s = std::clamp(std::round(fv * scale), 0.0, 255.0);
                    out.push_back(static_cast<uint8_t>(s));
                    break;
                }
                case PvmTableChannelType::S8: {
                    double s = std::clamp(std::round(fv * scale), -128.0, 127.0);
                    out.push_back(static_cast<uint8_t>(static_cast<int8_t>(s)));
                    break;
                }
                case PvmTableChannelType::U16: {
                    uint8_t tmp[2];
                    wr_u16(tmp, static_cast<uint16_t>(std::clamp(std::round(fv * scale), 0.0, 65535.0)));
                    out.insert(out.end(), tmp, tmp + 2);
                    break;
                }
                case PvmTableChannelType::S16: {
                    uint8_t tmp[2];
                    int16_t s = static_cast<int16_t>(std::clamp(std::round(fv * scale), -32768.0, 32767.0));
                    wr_u16(tmp, static_cast<uint16_t>(s));
                    out.insert(out.end(), tmp, tmp + 2);
                    break;
                }
                case PvmTableChannelType::U32: {
                    uint8_t tmp[4];
                    wr_u32(tmp, static_cast<uint32_t>(std::clamp(std::round(fv * scale), 0.0, 4294967295.0)));
                    out.insert(out.end(), tmp, tmp + 4);
                    break;
                }
                case PvmTableChannelType::S32: {
                    uint8_t tmp[4];
                    int32_t s = static_cast<int32_t>(std::clamp(std::round(fv * scale), -2147483648.0, 2147483647.0));
                    wr_u32(tmp, static_cast<uint32_t>(s));
                    out.insert(out.end(), tmp, tmp + 4);
                    break;
                }
                default:
                    out.push_back(0);
                    break;
            }
        }
    }
    return out;
}

namespace {
bool read_table_headers_from_buf(const std::vector<uint8_t>& buf, size_t headers_off, int num_headers,
                                 PvmDeviceMap& dev, std::string& err) {
    if (num_headers <= 0 || num_headers >= 500) {
        err = "Invalid number of table headers";
        return false;
    }
    size_t hdr_bytes = static_cast<size_t>(num_headers) * 16;
    if (headers_off > buf.size() || hdr_bytes > buf.size() - headers_off) {
        err = "Truncated table headers";
        return false;
    }

    auto find_or_load_axis = [&](uint32_t addr) -> int {
        for (size_t i = 0; i < dev.axes.size(); ++i) {
            if (dev.axes[i].address == addr) return static_cast<int>(i);
        }
        if (addr >= buf.size()) return -1;
        PvmAxis ax;
        ax.address = addr;
        if (!PvmAxis::deserialize(buf.data() + addr, buf.size() - addr, ax, nullptr, err)) {
            return -1;
        }
        dev.axes.push_back(std::move(ax));
        return static_cast<int>(dev.axes.size() - 1);
    };

    for (int i = 0; i < num_headers; ++i) {
        PvmTableHeader hdr = PvmTableHeader::deserialize(buf.data() + headers_off + i * 16);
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

        tbl.x_axis_index = find_or_load_axis(hdr.x_axis_address);
        if (tbl.x_axis_index < 0) { err = "Failed to load X axis"; return false; }
        tbl.nx = dev.axes[tbl.x_axis_index].values.size();

        if (hdr.dimension == 1) {
            tbl.y_axis_index = find_or_load_axis(hdr.y_axis_address);
            if (tbl.y_axis_index < 0) { err = "Failed to load Y axis"; return false; }
            tbl.ny = dev.axes[tbl.y_axis_index].values.size();
        } else {
            tbl.y_axis_index = -1;
            tbl.ny = 1;
        }

        PvmTableChannelType ct = PvmTableChannelType::None;
        int prec = 0;
        get_table_channel_info(hdr.channel, ct, prec);
        if (ct == PvmTableChannelType::None) {
            get_table_class_info(hdr.table_class, ct, prec);
        }

        size_t elem_sz = (ct == PvmTableChannelType::U16 || ct == PvmTableChannelType::S16) ? 2
                       : ((ct == PvmTableChannelType::U32 || ct == PvmTableChannelType::S32) ? 4 : 1);
        size_t total_cells = tbl.nx * tbl.ny;
        if (hdr.data_address + total_cells * elem_sz > buf.size()) {
            err = "Truncated table cell data";
            return false;
        }

        tbl.values.resize(total_cells);
        size_t p = hdr.data_address;
        double scale = pow10i(prec);
        for (size_t idx = 0; idx < total_cells; ++idx) {
            switch (ct) {
                case PvmTableChannelType::U8:
                    tbl.values[idx] = round_prec(buf[p++] / scale, prec);
                    break;
                case PvmTableChannelType::S8:
                    tbl.values[idx] = round_prec(static_cast<int8_t>(buf[p++]) / scale, prec);
                    break;
                case PvmTableChannelType::DS8:
                    tbl.values[idx] = decode_ds8(buf[p++], prec, dev.ds_threshold, dev.ds_slope);
                    break;
                case PvmTableChannelType::U16:
                    tbl.values[idx] = round_prec(rd_u16(&buf[p]) / scale, prec);
                    p += 2;
                    break;
                case PvmTableChannelType::S16:
                    tbl.values[idx] = round_prec(rd_i16(&buf[p]) / scale, prec);
                    p += 2;
                    break;
                case PvmTableChannelType::U32:
                    tbl.values[idx] = round_prec(rd_u32(&buf[p]) / scale, prec);
                    p += 4;
                    break;
                case PvmTableChannelType::S32:
                    tbl.values[idx] = round_prec(rd_i32(&buf[p]) / scale, prec);
                    p += 4;
                    break;
                default:
                    tbl.values[idx] = 0.0f;
                    break;
            }
        }
        dev.tables.push_back(std::move(tbl));
    }
    return true;
}

std::vector<PvmTableHeader> create_table_headers(const PvmDeviceMap& dev) {
    std::vector<PvmTableHeader> headers;
    for (const auto& t : dev.tables) {
        uint8_t mask = t.device_channels_mask ? t.device_channels_mask : 0x0F;
        for (int bit = 0; bit < 4; ++bit) {
            uint8_t ch_bit = static_cast<uint8_t>(1u << bit);
            if (!(mask & ch_bit)) continue;
            uint8_t wire_ch = get_header_channel(t.table_class, ch_bit);
            if (wire_ch == 0) continue;
            PvmTableHeader h;
            h.position = t.position;
            h.valid = true;
            h.dimension = t.dimension;
            h.table_class = t.table_class;
            h.table_id = t.gears_mask ? t.gears_mask : 0x3F;
            h.channel = wire_ch;
            h.data_address = t.address;
            h.x_axis_address = (t.x_axis_index >= 0 && t.x_axis_index < static_cast<int>(dev.axes.size()))
                                   ? dev.axes[t.x_axis_index].address : 0;
            h.y_axis_address = (t.dimension == 1 && t.y_axis_index >= 0 && t.y_axis_index < static_cast<int>(dev.axes.size()))
                                   ? dev.axes[t.y_axis_index].address : 0;
            headers.push_back(h);
        }
    }
    return headers;
}
} // namespace

bool parse_djm_bytes(const std::vector<uint8_t>& bytes, PvmFile& out, std::string& err) {
    if (bytes.size() < 28) { err = "DJM file too small"; return false; }
    int32_t ver = rd_i32(&bytes[0]);
    if (ver != 201 && ver != 202) { err = "Unsupported DJM version"; return false; }

    PvmDeviceMap dev;
    dev.type = PvmDeviceType::PC5;
    dev.ds_threshold = 60;
    dev.ds_slope = 2;
    dev.system_info.num_channels = 4;
    dev.system_info.num_cylinders = 4;
    dev.system_info.num_gears = 6;
    dev.system_info.associated_cylinders = {0, 1, 2, 3};
    dev.system_info.channel_types = {1, 1, 1, 1};

    if (ver == 202) {
        // PC3USB .djm (28-byte header)
        int32_t map_type = rd_i32(&bytes[4]);
        int16_t tbl_cnt = rd_i16(&bytes[8]);
        int16_t col_cnt = rd_i16(&bytes[10]);
        int16_t notes_sz = rd_i16(&bytes[12]);
        uint8_t max_cyls = 0;
        for (int i = 0; i < 8; ++i) max_cyls = std::max(max_cyls, bytes[16 + i]);
        if (max_cyls > 0 && max_cyls <= 8) dev.system_info.num_cylinders = max_cyls;
        dev.map_type = map_type;

        if (tbl_cnt <= 0 || tbl_cnt > 32 || col_cnt <= 0 || col_cnt >= 192 || notes_sz < 0) {
            err = "Invalid DJM v202 header dimensions";
            return false;
        }
        size_t pos = 28;
        if (pos + static_cast<size_t>(notes_sz) > bytes.size()) {
            err = "Truncated DJM notes";
            return false;
        }
        if (notes_sz > 0) {
            const char* np = reinterpret_cast<const char*>(&bytes[pos]);
            size_t slen = strnlen(np, static_cast<size_t>(notes_sz));
            std::string note_str(np, slen);
            for (char& ch : note_str) {
                if (ch == '\r' || ch == '\n') ch = ' ';
            }
            dev.notes.push_back({1, note_str});
        }
        pos += static_cast<size_t>(notes_sz);

        if (pos + static_cast<size_t>(col_cnt) * 4u > bytes.size()) {
            err = "Truncated DJM TPS axis";
            return false;
        }
        PvmAxis tps_ax;
        tps_ax.channel = static_cast<uint8_t>(PvmAxisChannel::ThrottlePosition);
        tps_ax.values.resize(static_cast<size_t>(col_cnt));
        for (int c = 0; c < col_cnt; ++c) {
            tps_ax.values[static_cast<size_t>(c)] = static_cast<float>(rd_i32(&bytes[pos]));
            pos += 4;
        }
        dev.axes.push_back(std::move(tps_ax));

        std::vector<uint8_t> parsed_types;
        std::vector<uint8_t> parsed_indices;
        for (int ti = 0; ti < tbl_cnt; ++ti) {
            if (pos + 20u > bytes.size()) { err = "Truncated DJM table header"; return false; }
            uint8_t ttype = bytes[pos + 0]; // 1=Fuel, 2=Ignition (0/3 unsupported in OEM DJMImporter)
            uint8_t tidx = bytes[pos + 1];
            int16_t num_rpm = rd_i16(&bytes[pos + 2]);
            pos += 20; // 4B header + 16B reserved

            if (ttype != 1 && ttype != 2) {
                err = "Unsupported DJM table type (" + std::to_string(ttype) + ")";
                return false;
            }
            if (num_rpm <= 0 || num_rpm >= 192) { err = "Invalid DJM RPM row count"; return false; }
            size_t need = static_cast<size_t>(num_rpm) * 4u +
                          static_cast<size_t>(col_cnt) * static_cast<size_t>(num_rpm) * 4u;
            if (pos + need > bytes.size()) { err = "Truncated DJM table data"; return false; }

            PvmAxis rpm_ax;
            rpm_ax.channel = static_cast<uint8_t>(PvmAxisChannel::EngineRPM);
            rpm_ax.values.resize(static_cast<size_t>(num_rpm));
            for (int r = 0; r < num_rpm; ++r) {
                rpm_ax.values[static_cast<size_t>(r)] = static_cast<float>(rd_i32(&bytes[pos]));
                pos += 4;
            }

            int rpm_ax_idx = -1;
            for (size_t ai = 1; ai < dev.axes.size(); ++ai) {
                if (dev.axes[ai].channel == rpm_ax.channel && dev.axes[ai].values == rpm_ax.values) {
                    rpm_ax_idx = static_cast<int>(ai);
                    break;
                }
            }
            if (rpm_ax_idx < 0) {
                rpm_ax_idx = static_cast<int>(dev.axes.size());
                dev.axes.push_back(std::move(rpm_ax));
            }

            PvmTable tbl;
            tbl.position = 1;
            tbl.dimension = 1;
            tbl.gears_mask = 0x3F;
            tbl.x_axis_index = 0;
            tbl.y_axis_index = rpm_ax_idx;
            tbl.nx = static_cast<size_t>(col_cnt);
            tbl.ny = static_cast<size_t>(num_rpm);
            tbl.values.assign(tbl.nx * tbl.ny, 0.0f);

            if (ttype == 2) {
                tbl.table_class = static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment);
                tbl.channel = static_cast<uint8_t>(PvmTableChannel::IgnitionAdjustment0);
            } else {
                tbl.table_class = static_cast<uint8_t>(PvmTableClass::FuelAdjustment);
                tbl.channel = static_cast<uint8_t>(PvmTableChannel::FuelAdjustment0);
            }
            tbl.device_channels_mask = 0x0F;

            // DJM v202 stores column-major: outer x (TPS), inner y (RPM)
            for (int c = 0; c < col_cnt; ++c) {
                for (int r = 0; r < num_rpm; ++r) {
                    int32_t v = rd_i32(&bytes[pos]);
                    pos += 4;
                    tbl.values[static_cast<size_t>(r) * tbl.nx + static_cast<size_t>(c)] = static_cast<float>(v);
                }
            }
            parsed_types.push_back(ttype);
            parsed_indices.push_back(tidx);
            dev.tables.push_back(std::move(tbl));
        }

        // Match OEM DJMImporter::GetTableCylinders:
        // single table of a given type applies to all cylinders; multiple tables of a type map to (1 << index).
        uint8_t all_cyl_mask = (dev.system_info.num_cylinders > 0 && dev.system_info.num_cylinders <= 4)
                                   ? static_cast<uint8_t>((1u << dev.system_info.num_cylinders) - 1u)
                                   : 0x0Fu;
        for (size_t i = 0; i < dev.tables.size(); ++i) {
            int same_type_count = 0;
            for (uint8_t tt : parsed_types) {
                if (tt == parsed_types[i]) ++same_type_count;
            }
            if (same_type_count == 1) {
                dev.tables[i].device_channels_mask = all_cyl_mask;
            } else if (parsed_indices[i] < 4) {
                dev.tables[i].device_channels_mask = static_cast<uint8_t>(1u << parsed_indices[i]);
            }
        }
    } else {
        // Legacy PC3 .djm v201 (52-byte header)
        if (bytes.size() < 52) { err = "Truncated DJM v201 header"; return false; }
        int32_t tbl_cnt = rd_i32(&bytes[4]);
        int32_t row_cnt = rd_i32(&bytes[8]);
        int32_t col_cnt = rd_i32(&bytes[12]);
        int32_t raw_map_type = rd_i32(&bytes[40]);
        int32_t notes_sz = rd_i32(&bytes[44]);
        int32_t notes_off = rd_i32(&bytes[48]);
        bool pc3_fuel_only = (raw_map_type >= 1100 && raw_map_type < 2000);
        bool pc3_fuel_ign  = (raw_map_type >= 2000 && raw_map_type < 3000);
        dev.map_type = pc3_fuel_ign ? (raw_map_type - 2000)
                                    : (pc3_fuel_only ? (raw_map_type - 1000) : raw_map_type);

        if (tbl_cnt <= 0 || tbl_cnt > 8 || row_cnt <= 0 || row_cnt >= 192 || col_cnt <= 0 || col_cnt >= 192) {
            err = "Invalid DJM v201 header dimensions";
            return false;
        }
        size_t pos = 52;
        if (pos + static_cast<size_t>(col_cnt) * 4u > bytes.size()) {
            err = "Truncated DJM v201 TPS axis";
            return false;
        }
        PvmAxis tps_ax;
        tps_ax.channel = static_cast<uint8_t>(PvmAxisChannel::ThrottlePosition);
        tps_ax.values.resize(static_cast<size_t>(col_cnt));
        for (int c = 0; c < col_cnt; ++c) {
            tps_ax.values[static_cast<size_t>(c)] = static_cast<float>(rd_i32(&bytes[pos]));
            pos += 4;
        }
        dev.axes.push_back(std::move(tps_ax));

        if (pc3_fuel_only || pc3_fuel_ign) {
            PvmAxis rpm_ax;
            rpm_ax.channel = static_cast<uint8_t>(PvmAxisChannel::EngineRPM);
            rpm_ax.values.resize(static_cast<size_t>(row_cnt));

            size_t row_stride = 4u + static_cast<size_t>(tbl_cnt) * static_cast<size_t>(col_cnt) * 4u;
            if (pos + static_cast<size_t>(row_cnt) * row_stride > bytes.size()) {
                err = "Truncated DJM v201 table rows";
                return false;
            }

            PvmTable fuel_tbl;
            fuel_tbl.position = 1; fuel_tbl.dimension = 1; fuel_tbl.gears_mask = 0x3F; fuel_tbl.device_channels_mask = 0x0F;
            fuel_tbl.table_class = static_cast<uint8_t>(PvmTableClass::FuelAdjustment);
            fuel_tbl.channel = static_cast<uint8_t>(PvmTableChannel::FuelAdjustment0);
            fuel_tbl.x_axis_index = 0; fuel_tbl.y_axis_index = 1;
            fuel_tbl.nx = static_cast<size_t>(col_cnt); fuel_tbl.ny = static_cast<size_t>(row_cnt);
            fuel_tbl.values.assign(fuel_tbl.nx * fuel_tbl.ny, 0.0f);

            PvmTable ign_tbl = fuel_tbl;
            ign_tbl.table_class = static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment);
            ign_tbl.channel = static_cast<uint8_t>(PvmTableChannel::IgnitionAdjustment0);

            for (int r = 0; r < row_cnt; ++r) {
                rpm_ax.values[static_cast<size_t>(r)] = static_cast<float>(rd_i32(&bytes[pos]));
                pos += 4;
                for (int ti = 0; ti < tbl_cnt; ++ti) {
                    for (int c = 0; c < col_cnt; ++c) {
                        int32_t v = rd_i32(&bytes[pos]);
                        pos += 4;
                        if (ti == 0) {
                            fuel_tbl.values[static_cast<size_t>(r) * static_cast<size_t>(col_cnt) + static_cast<size_t>(c)] = static_cast<float>(v);
                        } else if (ti == 1 && pc3_fuel_ign) {
                            ign_tbl.values[static_cast<size_t>(r) * static_cast<size_t>(col_cnt) + static_cast<size_t>(c)] = static_cast<float>(v);
                        }
                    }
                }
            }
            dev.axes.push_back(std::move(rpm_ax));
            dev.tables.push_back(std::move(fuel_tbl));
            dev.tables.push_back(std::move(ign_tbl));
        }

        if (notes_off > 0 && notes_sz > 0 &&
            static_cast<uint64_t>(notes_off) + static_cast<uint64_t>(notes_sz) <= bytes.size()) {
            const char* np = reinterpret_cast<const char*>(&bytes[notes_off]);
            size_t slen = strnlen(np, static_cast<size_t>(notes_sz));
            dev.notes.push_back({1, std::string(np, slen)});
        }
    }

    if (dev.notes.empty()) dev.notes.push_back({1, "Imported from PCIII .djm"});
    out = PvmFile{};
    out.version = 5;
    out.devices.push_back(std::move(dev));
    return true;
}

bool parse_pvm_bytes(const std::vector<uint8_t>& bytes, PvmFile& out, std::string& err) {
    if (bytes.size() < 20) { err = "File too small to be a .p6m/.pvm/.djm map"; return false; }
    int32_t ver = rd_i32(&bytes[0]);
    if (ver == 201 || ver == 202) {
        return parse_djm_bytes(bytes, out, err);
    }
    out = PvmFile{};
    out.version = ver;

    if (out.version == 2 || out.version == 5) {
        // Single-device map (.pvm v2 or .p6m v5)
        if (bytes.size() < 48) { err = "Truncated single-device PVM header"; return false; }
        PvmDeviceMap dev;
        dev.type = PvmDeviceType::PC5;
        dev.map_type = rd_i32(&bytes[4]);
        int32_t table_list_off = rd_i32(&bytes[8]);
        int32_t notes_len = rd_i32(&bytes[12]);
        int32_t notes_off = rd_i32(&bytes[16]);
        dev.system_info = PvmSystemInfo::deserialize(&bytes[20]);
        dev.wideband_info = PvmWidebandInfo::deserialize(&bytes[31]);
        dev.ds_threshold = 60;
        dev.ds_slope = 2;

        if (notes_off > 0 && notes_len > 0 &&
            static_cast<uint64_t>(notes_off) + static_cast<uint64_t>(notes_len) <= bytes.size()) {
            const char* np = reinterpret_cast<const char*>(&bytes[notes_off]);
            size_t slen = strnlen(np, static_cast<size_t>(notes_len));
            dev.notes.push_back({1, std::string(np, slen)});
        }

        if (table_list_off < 0 || static_cast<uint64_t>(table_list_off) + 8ull > bytes.size()) {
            err = "Invalid table list offset";
            return false;
        }
        int32_t num_headers = rd_i32(&bytes[table_list_off]);
        int32_t headers_off = rd_i32(&bytes[table_list_off + 4]);
        if (headers_off < 0) {
            err = "Invalid negative table headers offset";
            return false;
        }
        if (!read_table_headers_from_buf(bytes, static_cast<size_t>(headers_off), num_headers, dev, err)) {
            return false;
        }
        if (!dev.notes.empty() && !dev.tables.empty()) {
            dev.notes[0].position = dev.tables[0].position;
        }
        out.devices.push_back(std::move(dev));
        return true;
    }

    if (out.version == 3 || out.version == 4) {
        // Multi-device map (.pvm v3 or .p6m v4)
        std::memcpy(out.sfm_mode.data(), &bytes[4], 8);
        int32_t num_devs = rd_i32(&bytes[12]);
        int32_t dev_hdrs_off = rd_i32(&bytes[16]);
        if (num_devs <= 0 || num_devs >= 4) { err = "Invalid target device count"; return false; }
        if (dev_hdrs_off < 0 || static_cast<uint64_t>(dev_hdrs_off) + static_cast<uint64_t>(num_devs) * 44ull > bytes.size()) {
            err = "Truncated multi-device headers";
            return false;
        }
        for (int d = 0; d < num_devs; ++d) {
            const uint8_t* h = &bytes[dev_hdrs_off + d * 44];
            int32_t dh_ver = rd_i32(h + 0);
            if (dh_ver != 3) { err = "Unsupported device header version"; return false; }
            PvmDeviceMap dev;
            dev.type = static_cast<PvmDeviceType>(rd_u32(h + 4));
            dev.map_type = rd_i32(h + 8);
            dev.ds_threshold = rd_i32(h + 12);
            dev.ds_slope = rd_i32(h + 16);
            int32_t num_tbl_hdrs = rd_i32(h + 20);
            uint32_t tbl_hdr_addr = rd_u32(h + 24) & 0x7FFFFFFFu;
            uint32_t notes_addr = rd_u32(h + 28) & 0x7FFFFFFFu;
            int32_t notes_len = rd_i32(h + 32);
            uint32_t sys_addr = rd_u32(h + 36) & 0x7FFFFFFFu;
            uint32_t wb_addr = rd_u32(h + 40) & 0x7FFFFFFFu;

            if (static_cast<uint64_t>(sys_addr) + 11ull <= bytes.size()) dev.system_info = PvmSystemInfo::deserialize(&bytes[sys_addr]);
            if (static_cast<uint64_t>(wb_addr) + 15ull <= bytes.size()) dev.wideband_info = PvmWidebandInfo::deserialize(&bytes[wb_addr]);
            if (notes_len > 0 && static_cast<uint64_t>(notes_addr) + static_cast<uint64_t>(notes_len) <= bytes.size()) {
                size_t total_notes = static_cast<size_t>(notes_len);
                int count = static_cast<int>((total_notes + 255) / 256);
                for (int ni = 0; ni < count; ++ni) {
                    size_t rel = static_cast<size_t>(ni) * 256;
                    size_t chunk = std::min<size_t>(256, total_notes - rel);
                    const char* np = reinterpret_cast<const char*>(&bytes[notes_addr + rel]);
                    size_t slen = strnlen(np, chunk);
                    if (slen > 0 || ni == 0) dev.notes.push_back({ni + 1, std::string(np, slen)});
                }
            }
            if (!read_table_headers_from_buf(bytes, tbl_hdr_addr, num_tbl_hdrs, dev, err)) {
                return false;
            }
            out.devices.push_back(std::move(dev));
        }
        return true;
    }

    err = "Unsupported map file version: " + std::to_string(out.version);
    return false;
}

bool load_pvm_file(const std::string& path, PvmFile& out, std::string& err) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) { err = "Failed to open file: " + path; return false; }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return parse_pvm_bytes(bytes, out, err);
}

std::vector<uint8_t> serialize_pvm_bytes(const PvmFile& file, bool force_p6m) {
    std::vector<uint8_t> out;
    if (file.devices.empty()) return out;

    bool has_base_tables = force_p6m;
    for (const auto& d : file.devices) {
        for (const auto& t : d.tables) {
            if (t.table_class == static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment) ||
                t.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment)) {
                has_base_tables = true;
            }
        }
    }

    std::vector<PvmDeviceMap> non_empty_devs;
    for (const auto& d : file.devices) {
        if (!d.tables.empty() && non_empty_devs.size() < 3) non_empty_devs.push_back(d);
    }
    if (non_empty_devs.empty()) return out;

    bool can_single = (non_empty_devs.size() == 1 &&
                       non_empty_devs[0].type == PvmDeviceType::PC5 &&
                       non_empty_devs[0].ds_threshold == 60 &&
                       non_empty_devs[0].ds_slope == 2);

    if (can_single) {
        PvmDeviceMap dev = non_empty_devs[0];
        int32_t ver = has_base_tables ? 5 : 2;
        uint32_t table_list_off = 48;
        uint32_t headers_off = 56;
        auto tmp_headers = create_table_headers(dev);
        uint32_t cur = headers_off + static_cast<uint32_t>(tmp_headers.size() * 16);
        for (auto& ax : dev.axes) {
            ax.address = cur;
            cur += static_cast<uint32_t>(ax.binary_size());
        }
        for (auto& t : dev.tables) {
            t.address = cur;
            cur += static_cast<uint32_t>(t.binary_size());
        }
        uint32_t notes_off = cur;
        auto headers = create_table_headers(dev);

        push_i32(out, ver);
        push_i32(out, dev.map_type);
        push_u32(out, table_list_off);
        push_u32(out, 256);
        push_u32(out, notes_off);
        auto si = dev.system_info.serialize();
        out.insert(out.end(), si.begin(), si.end());
        auto wi = dev.wideband_info.serialize();
        out.insert(out.end(), wi.begin(), wi.end());
        // Pad 2 bytes to reach offset 48 (4*5 + 11 + 15 = 46 -> +2 = 48)
        out.push_back(0);
        out.push_back(0);

        push_u32(out, static_cast<uint32_t>(headers.size()));
        push_u32(out, headers_off);
        for (const auto& h : headers) {
            auto hb = h.serialize();
            out.insert(out.end(), hb.begin(), hb.end());
        }
        for (const auto& ax : dev.axes) {
            auto ab = ax.serialize();
            out.insert(out.end(), ab.begin(), ab.end());
        }
        for (const auto& t : dev.tables) {
            auto tb = t.serialize(dev.ds_threshold, dev.ds_slope);
            out.insert(out.end(), tb.begin(), tb.end());
        }
        std::array<uint8_t, 256> nb{};
        if (!dev.notes.empty()) {
            size_t n = std::min<size_t>(dev.notes[0].text.size(), 255);
            std::memcpy(nb.data(), dev.notes[0].text.data(), n);
        }
        out.insert(out.end(), nb.begin(), nb.end());
        return out;
    }

    // Multi-device v3 / v4
    int32_t ver = has_base_tables ? 4 : 3;
    std::vector<PvmDeviceMap> devs = std::move(non_empty_devs);
    push_i32(out, ver);
    out.insert(out.end(), file.sfm_mode.begin(), file.sfm_mode.end());
    push_i32(out, static_cast<int32_t>(devs.size()));
    push_i32(out, 20);

    uint32_t cur = 20 + static_cast<uint32_t>(devs.size() * 44);
    std::vector<std::array<uint8_t, 44>> dev_hdrs;
    std::vector<std::vector<PvmTableHeader>> all_tbl_hdrs;

    for (auto& dev : devs) {
        std::array<uint8_t, 44> dh{};
        wr_u32(&dh[0], 3);
        wr_u32(&dh[4], static_cast<uint32_t>(dev.type));
        wr_u32(&dh[8], static_cast<uint32_t>(dev.map_type));
        wr_u32(&dh[12], static_cast<uint32_t>(dev.ds_threshold));
        wr_u32(&dh[16], static_cast<uint32_t>(dev.ds_slope));

        uint32_t sys_addr = cur; cur += 11;
        uint32_t wb_addr = cur; cur += 15;
        uint32_t notes_addr = cur;
        uint32_t notes_len = dev.notes.empty() ? 0u : 256u;
        cur += notes_len;

        auto tmp_hdrs = create_table_headers(dev);
        uint32_t hdr_addr = cur;
        cur += static_cast<uint32_t>(tmp_hdrs.size() * 16);
        for (auto& ax : dev.axes) { ax.address = cur; cur += static_cast<uint32_t>(ax.binary_size()); }
        for (auto& t : dev.tables) { t.address = cur; cur += static_cast<uint32_t>(t.binary_size()); }
        auto hdrs = create_table_headers(dev);

        wr_u32(&dh[20], static_cast<uint32_t>(hdrs.size()));
        wr_u32(&dh[24], hdr_addr);
        wr_u32(&dh[28], notes_addr);
        wr_u32(&dh[32], notes_len);
        wr_u32(&dh[36], sys_addr);
        wr_u32(&dh[40], wb_addr);

        dev_hdrs.push_back(dh);
        all_tbl_hdrs.push_back(std::move(hdrs));
    }

    for (const auto& dh : dev_hdrs) out.insert(out.end(), dh.begin(), dh.end());
    for (size_t i = 0; i < devs.size(); ++i) {
        const auto& dev = devs[i];
        auto si = dev.system_info.serialize();
        out.insert(out.end(), si.begin(), si.end());
        auto wi = dev.wideband_info.serialize();
        out.insert(out.end(), wi.begin(), wi.end());
        if (!dev.notes.empty()) {
            std::array<uint8_t, 256> nb{};
            size_t n = std::min<size_t>(dev.notes[0].text.size(), 255);
            std::memcpy(nb.data(), dev.notes[0].text.data(), n);
            out.insert(out.end(), nb.begin(), nb.end());
        }
        for (const auto& h : all_tbl_hdrs[i]) {
            auto hb = h.serialize();
            out.insert(out.end(), hb.begin(), hb.end());
        }
        for (const auto& ax : dev.axes) {
            auto ab = ax.serialize();
            out.insert(out.end(), ab.begin(), ab.end());
        }
        for (const auto& t : dev.tables) {
            auto tb = t.serialize(dev.ds_threshold, dev.ds_slope);
            out.insert(out.end(), tb.begin(), tb.end());
        }
    }
    return out;
}

bool save_pvm_file(const std::string& path, const PvmFile& file, std::string& err) {
    bool is_p6m = (path.size() >= 4 && (path.substr(path.size() - 4) == ".p6m" || path.substr(path.size() - 4) == ".P6M"));
    auto bytes = serialize_pvm_bytes(file, is_p6m);
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) { err = "Failed to open file for writing: " + path; return false; }
    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!ofs) { err = "Failed while writing file: " + path; return false; }
    return true;
}

bool build_fram_map_blobs(const PvmDeviceMap& dev_in, uint32_t table_list_addr,
                          FramMapBlobs& out, std::string& err) {
    PvmDeviceMap dev = dev_in;
    auto tmp_hdrs = create_table_headers(dev);
    if (tmp_hdrs.empty()) { err = "Map contains no tables"; return false; }

    // Exact layout from PVMWriter::PopulateMapBinaries:
    //   1) At table_list_addr: [numHeaders:u32][headersAddr:u32][N*16 headers][axes...]
    //   2) At 0x80000000:      [table cell data...]
    //   3) At 0x80007800:      [notes: 256B per position]
    uint32_t headers_addr = table_list_addr + 8;
    uint32_t axes_addr = headers_addr + static_cast<uint32_t>(tmp_hdrs.size() * 16);
    uint32_t cur_ax = axes_addr;
    for (auto& ax : dev.axes) {
        ax.address = cur_ax;
        cur_ax += static_cast<uint32_t>(ax.binary_size());
    }
    uint32_t cur_tbl = 0x80000000u;
    for (auto& t : dev.tables) {
        t.address = cur_tbl;
        cur_tbl += static_cast<uint32_t>(t.binary_size());
    }

    // Safety bounds check matching MapWriter::Write (must not collide or exceed 0x80006800)
    constexpr uint32_t FRAM_MAP_LIMIT = 0x80006800u;
    if (cur_ax >= FRAM_MAP_LIMIT || cur_tbl >= FRAM_MAP_LIMIT || table_list_addr <= cur_tbl) {
        err = "Map exceeds PC6 FRAM capacity (limit 0x80006800 or table data overlaps TableListAddress)";
        return false;
    }

    auto headers = create_table_headers(dev);
    out.header_and_axes.clear();
    uint32_t num_hdrs = static_cast<uint32_t>(headers.size());
    if (dev.map_locked) num_hdrs |= 0x80000000u;
    push_u32(out.header_and_axes, num_hdrs);
    push_u32(out.header_and_axes, headers_addr);
    for (const auto& h : headers) {
        auto hb = h.serialize();
        out.header_and_axes.insert(out.header_and_axes.end(), hb.begin(), hb.end());
    }
    for (const auto& ax : dev.axes) {
        auto ab = ax.serialize();
        out.header_and_axes.insert(out.header_and_axes.end(), ab.begin(), ab.end());
    }

    out.table_data.clear();
    for (const auto& t : dev.tables) {
        auto tb = t.serialize(dev.ds_threshold, dev.ds_slope);
        out.table_data.insert(out.table_data.end(), tb.begin(), tb.end());
    }

    if (dev.type == PvmDeviceType::DFC) {
        // DFC uses 10 x 128B slots (position 0 at 0x480, positions 1..9 at (pos-1)*128)
        out.notes_data.assign(1280u, 0);
        for (const auto& note : dev.notes) {
            size_t dst_off = 0;
            if (note.position == 0) dst_off = 0x480u;
            else if (note.position >= 1 && note.position <= 9) dst_off = static_cast<size_t>(note.position - 1) * 128u;
            else continue;
            size_t n = std::min<size_t>(note.text.size(), 128u);
            if (n > 0) std::memcpy(out.notes_data.data() + dst_off, note.text.data(), n);
        }
        return true;
    }

    int max_pos = 1;
    for (const auto& note : dev.notes) {
        if (note.position >= 1 && note.position <= 8 && note.position > max_pos) {
            max_pos = note.position;
        }
    }
    out.notes_data.assign(static_cast<size_t>(max_pos) * 256u, 0);
    for (const auto& note : dev.notes) {
        if (note.position < 1 || note.position > 8) continue;
        size_t dst_off = static_cast<size_t>(note.position - 1) * 256u;
        size_t n = std::min<size_t>(note.text.size(), 256u);
        if (n > 0) std::memcpy(out.notes_data.data() + dst_off, note.text.data(), n);
    }
    return true;
}

std::string export_table_csv(const PvmDeviceMap& dev, size_t table_idx) {
    if (table_idx >= dev.tables.size()) return "";
    const auto& t = dev.tables[table_idx];
    const auto& xax = dev.axes[t.x_axis_index];
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1);
    oss << "RPM\\TPS";
    for (float xv : xax.values) oss << "," << xv;
    oss << "\n";
    if (t.dimension == 1 && t.y_axis_index >= 0) {
        const auto& yax = dev.axes[t.y_axis_index];
        for (size_t y = 0; y < t.ny; ++y) {
            oss << static_cast<int>(std::round(yax.values[y]));
            for (size_t x = 0; x < t.nx; ++x) {
                oss << "," << t.values[y * t.nx + x];
            }
            oss << "\n";
        }
    } else {
        oss << "0";
        for (size_t x = 0; x < t.nx; ++x) oss << "," << t.values[x];
        oss << "\n";
    }
    return oss.str();
}

bool import_table_csv(PvmDeviceMap& dev, size_t table_idx, const std::string& csv, std::string& err) {
    if (table_idx >= dev.tables.size()) { err = "Invalid table index"; return false; }
    auto& t = dev.tables[table_idx];
    std::istringstream iss(csv);
    std::string line;
    std::vector<std::vector<float>> rows;
    int line_no = 0;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        ++line_no;
        if (line_no == 1) continue; // skip header
        std::istringstream ls(line);
        std::string cell;
        std::vector<float> r;
        int col = 0;
        while (std::getline(ls, cell, ',')) {
            ++col;
            if (col == 1) continue; // skip RPM label
            try { r.push_back(std::stof(cell)); } catch (...) { r.push_back(0.0f); }
        }
        if (!r.empty()) rows.push_back(std::move(r));
    }
    if (rows.size() != t.ny) {
        err = "CSV row count mismatch (expected " + std::to_string(t.ny) + ", got " + std::to_string(rows.size()) + ")";
        return false;
    }
    for (size_t y = 0; y < t.ny; ++y) {
        if (rows[y].size() != t.nx) {
            err = "CSV column count mismatch on row " + std::to_string(y);
            return false;
        }
        for (size_t x = 0; x < t.nx; ++x) {
            t.values[y * t.nx + x] = rows[y][x];
        }
    }
    return true;
}

namespace {

float clamp_imported_value(const PvmDeviceMap& dst_dev, const PvmTable& dst_tbl, float v, bool enforce_ex_limits) {
    bool is_ign = (dst_tbl.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment) ||
                   dst_tbl.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment));
    bool is_afr = (dst_tbl.table_class == static_cast<uint8_t>(PvmTableClass::AutoTuneTargetAFR));
    if (is_afr) {
        return std::round(std::clamp(v, 10.0f, 18.0f) * 10.0f) / 10.0f;
    }
    if (enforce_ex_limits) {
        if (is_ign) return std::round(std::clamp(v, dst_dev.max_ign_retard, dst_dev.max_ign_advance));
        return std::round(std::clamp(v, dst_dev.max_fuel_enleanment, dst_dev.max_fuel_enrichment));
    }
    if (is_ign) return std::round(std::clamp(v, -25.0f, 25.0f));
    return std::round(std::clamp(v, -100.0f, 250.0f));
}

// Find bracketing indices (i0, i1) and blend factor t in [0, 1] along a monotonic axis.
void axis_bracket(const std::vector<float>& ax, float q, size_t& i0, size_t& i1, float& t) {
    if (ax.empty()) { i0 = i1 = 0; t = 0.0f; return; }
    if (ax.size() == 1 || q <= ax.front()) { i0 = i1 = 0; t = 0.0f; return; }
    if (q >= ax.back()) { i0 = i1 = ax.size() - 1; t = 0.0f; return; }
    for (size_t i = 0; i + 1 < ax.size(); ++i) {
        float a = ax[i], b = ax[i + 1];
        if (q >= a && q <= b) {
            i0 = i;
            i1 = i + 1;
            t = (b > a) ? (q - a) / (b - a) : 0.0f;
            return;
        }
    }
    i0 = i1 = ax.size() - 1;
    t = 0.0f;
}

std::string get_executable_dir() {
#ifdef _WIN32
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::string p(buf, n);
        auto pos = p.find_last_of("\\/");
        if (pos != std::string::npos) return p.substr(0, pos + 1);
    }
#elif defined(__linux__)
    char buf[4096]{};
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        std::string p(buf, static_cast<size_t>(n));
        auto pos = p.find_last_of('/');
        if (pos != std::string::npos) return p.substr(0, pos + 1);
    }
#endif
    return "";
}

} // namespace

bool resample_table_onto(const PvmDeviceMap& src_dev, size_t src_table_idx,
                         PvmDeviceMap& dst_dev, size_t dst_table_idx,
                         bool enforce_ex_limits, std::string& err) {
    if (src_table_idx >= src_dev.tables.size()) { err = "Invalid source table index"; return false; }
    if (dst_table_idx >= dst_dev.tables.size()) { err = "Invalid target table index"; return false; }

    const auto& src = src_dev.tables[src_table_idx];
    auto& dst = dst_dev.tables[dst_table_idx];
    if (src.x_axis_index < 0 || static_cast<size_t>(src.x_axis_index) >= src_dev.axes.size()) {
        err = "Source table missing X axis"; return false;
    }
    if (dst.x_axis_index < 0 || static_cast<size_t>(dst.x_axis_index) >= dst_dev.axes.size()) {
        err = "Target table missing X axis"; return false;
    }
    const auto& sx = src_dev.axes[src.x_axis_index].values;
    const auto& dx = dst_dev.axes[dst.x_axis_index].values;
    if (sx.size() != src.nx || dx.size() != dst.nx || src.nx == 0 || dst.nx == 0) {
        err = "Invalid X axis dimensions"; return false;
    }

    auto src_at = [&](size_t y, size_t x) -> float {
        size_t idx = y * src.nx + x;
        return idx < src.values.size() ? src.values[idx] : 0.0f;
    };

    dst.values.resize(dst.nx * dst.ny, 0.0f);
    bool src_2d = (src.dimension == 1 && src.y_axis_index >= 0 &&
                   static_cast<size_t>(src.y_axis_index) < src_dev.axes.size() && src.ny > 0);
    bool dst_2d = (dst.dimension == 1 && dst.y_axis_index >= 0 &&
                   static_cast<size_t>(dst.y_axis_index) < dst_dev.axes.size() && dst.ny > 0);

    if (src_2d && dst_2d) {
        const auto& sy = src_dev.axes[src.y_axis_index].values;
        const auto& dy = dst_dev.axes[dst.y_axis_index].values;
        for (size_t y = 0; y < dst.ny; ++y) {
            size_t y0 = 0, y1 = 0;
            float ty = 0.0f;
            axis_bracket(sy, dy[y], y0, y1, ty);
            for (size_t x = 0; x < dst.nx; ++x) {
                size_t x0 = 0, x1 = 0;
                float tx = 0.0f;
                axis_bracket(sx, dx[x], x0, x1, tx);
                float v00 = src_at(y0, x0), v01 = src_at(y0, x1);
                float v10 = src_at(y1, x0), v11 = src_at(y1, x1);
                float top = v00 + (v01 - v00) * tx;
                float bot = v10 + (v11 - v10) * tx;
                float v = top + (bot - top) * ty;
                dst.values[y * dst.nx + x] = clamp_imported_value(dst_dev, dst, v, enforce_ex_limits);
            }
        }
    } else {
        for (size_t y = 0; y < dst.ny; ++y) {
            for (size_t x = 0; x < dst.nx; ++x) {
                size_t x0 = 0, x1 = 0;
                float tx = 0.0f;
                axis_bracket(sx, dx[x], x0, x1, tx);
                float v = src_at(0, x0) + (src_at(0, x1) - src_at(0, x0)) * tx;
                dst.values[y * dst.nx + x] = clamp_imported_value(dst_dev, dst, v, enforce_ex_limits);
            }
        }
    }
    return true;
}

bool replace_table_with_source(const PvmDeviceMap& src_dev, size_t src_table_idx,
                               PvmDeviceMap& dst_dev, size_t dst_table_idx,
                               bool enforce_ex_limits, std::string& err) {
    if (src_table_idx >= src_dev.tables.size()) { err = "Invalid source table index"; return false; }
    if (dst_table_idx >= dst_dev.tables.size()) { err = "Invalid target table index"; return false; }

    const auto& src = src_dev.tables[src_table_idx];
    auto& dst = dst_dev.tables[dst_table_idx];
    if (src.x_axis_index < 0 || static_cast<size_t>(src.x_axis_index) >= src_dev.axes.size()) {
        err = "Source table missing X axis"; return false;
    }

    auto find_or_add_axis = [&](const PvmAxis& ax) -> int {
        for (size_t i = 0; i < dst_dev.axes.size(); ++i) {
            if (dst_dev.axes[i].channel == ax.channel && dst_dev.axes[i].values == ax.values) {
                return static_cast<int>(i);
            }
        }
        dst_dev.axes.push_back(ax);
        return static_cast<int>(dst_dev.axes.size() - 1);
    };

    dst.x_axis_index = find_or_add_axis(src_dev.axes[src.x_axis_index]);
    dst.nx = src.nx;
    if (src.dimension == 1 && src.y_axis_index >= 0 && static_cast<size_t>(src.y_axis_index) < src_dev.axes.size()) {
        dst.dimension = 1;
        dst.y_axis_index = find_or_add_axis(src_dev.axes[src.y_axis_index]);
        dst.ny = src.ny;
    } else {
        dst.dimension = 0;
        dst.y_axis_index = -1;
        dst.ny = 1;
    }
    dst.values.resize(src.values.size());
    for (size_t i = 0; i < src.values.size(); ++i) {
        dst.values[i] = clamp_imported_value(dst_dev, dst, src.values[i], enforce_ex_limits);
    }
    return true;
}

namespace {

float sample_table_2d(const PvmDeviceMap& dev, const PvmTable& tbl, float qx, float qy) {
    if (tbl.x_axis_index < 0 || static_cast<size_t>(tbl.x_axis_index) >= dev.axes.size()) return 0.0f;
    const auto& sx = dev.axes[tbl.x_axis_index].values;
    if (sx.size() != tbl.nx || tbl.nx == 0) return 0.0f;
    auto at = [&](size_t y, size_t x) -> float {
        size_t idx = y * tbl.nx + x;
        return idx < tbl.values.size() ? tbl.values[idx] : 0.0f;
    };
    size_t x0 = 0, x1 = 0;
    float tx = 0.0f;
    axis_bracket(sx, qx, x0, x1, tx);
    if (tbl.dimension == 1 && tbl.y_axis_index >= 0 &&
        static_cast<size_t>(tbl.y_axis_index) < dev.axes.size() && tbl.ny > 0) {
        const auto& sy = dev.axes[tbl.y_axis_index].values;
        size_t y0 = 0, y1 = 0;
        float ty = 0.0f;
        axis_bracket(sy, qy, y0, y1, ty);
        float top = at(y0, x0) + (at(y0, x1) - at(y0, x0)) * tx;
        float bot = at(y1, x0) + (at(y1, x1) - at(y1, x0)) * tx;
        return top + (bot - top) * ty;
    }
    return at(0, x0) + (at(0, x1) - at(0, x0)) * tx;
}

} // namespace

bool apply_table_to_all_matching(const PvmDeviceMap& src_dev, size_t src_table_idx,
                                 PvmDeviceMap& dst_dev,
                                 bool subtract_base_table,
                                 bool enforce_ex_limits,
                                 float fuel_lo, float fuel_hi,
                                 float ign_lo, float ign_hi,
                                 size_t* out_updated_count,
                                 std::string& err) {
    if (src_table_idx >= src_dev.tables.size()) { err = "Invalid source table index"; return false; }
    const auto& src = src_dev.tables[src_table_idx];
    bool is_ign = (src.table_class == static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment) ||
                   src.table_class == static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment));
    uint8_t target_cls = is_ign ? static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment)
                                : static_cast<uint8_t>(PvmTableClass::FuelAdjustment);
    uint8_t base_cls   = is_ign ? static_cast<uint8_t>(PvmTableClass::BaseIgnitionAdjustment)
                                : static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment);

    size_t updated = 0;
    for (size_t di = 0; di < dst_dev.tables.size(); ++di) {
        auto& dst = dst_dev.tables[di];
        if (dst.table_class != target_cls) continue;
        if (dst.x_axis_index < 0 || static_cast<size_t>(dst.x_axis_index) >= dst_dev.axes.size()) continue;
        const auto& dx = dst_dev.axes[dst.x_axis_index].values;
        bool dst_2d = (dst.dimension == 1 && dst.y_axis_index >= 0 &&
                       static_cast<size_t>(dst.y_axis_index) < dst_dev.axes.size() && dst.ny > 0);
        const std::vector<float>* dy = dst_2d ? &dst_dev.axes[dst.y_axis_index].values : nullptr;

        // Find matching Base Fuel / Base Ignition table for this gear slot (if requested)
        const PvmTable* base_tbl = nullptr;
        if (subtract_base_table) {
            for (const auto& bt : dst_dev.tables) {
                if (bt.table_class != base_cls || bt.position != dst.position) continue;
                if (bt.gears_mask == dst.gears_mask) { base_tbl = &bt; break; }
                if (!base_tbl && (bt.gears_mask & dst.gears_mask) != 0) base_tbl = &bt;
            }
        }

        dst.values.resize(dst.nx * dst.ny, 0.0f);
        for (size_t y = 0; y < dst.ny; ++y) {
            float qy = (dy && y < dy->size()) ? (*dy)[y] : 0.0f;
            for (size_t x = 0; x < dst.nx; ++x) {
                float qx = (x < dx.size()) ? dx[x] : 0.0f;
                float v = sample_table_2d(src_dev, src, qx, qy);
                if (base_tbl) {
                    float bv = sample_table_2d(dst_dev, *base_tbl, qx, qy);
                    v = uncombine_pc6_target_from_base(v, bv, is_ign);
                }
                v = std::round(v);
                if (enforce_ex_limits) {
                    v = is_ign ? std::clamp(v, ign_lo, ign_hi) : std::clamp(v, fuel_lo, fuel_hi);
                } else {
                    v = is_ign ? std::clamp(v, -25.0f, 25.0f) : std::clamp(v, -100.0f, 250.0f);
                }
                dst.values[y * dst.nx + x] = v;
            }
        }
        ++updated;
    }

    if (updated == 0) {
        err = is_ign ? "No user Ignition tables found in current map"
                     : "No user Fuel tables found in current map";
        return false;
    }
    if (out_updated_count) *out_updated_count = updated;
    return true;
}

PvmFile load_fz6_base_map(std::string* out_source_label) {
    const std::string exe_dir = get_executable_dir();
    static const char* kNames[] = {
        "default.p6m", "default.djm", "default.pvm",
        "M410-001.p6m", "M410-001.djm"
    };

    std::vector<std::string> candidates;
    if (!exe_dir.empty()) {
        for (const char* n : kNames) candidates.push_back(exe_dir + n);
    }
    for (const char* n : kNames) candidates.push_back(n);
    candidates.push_back("../M410-001.djm");
    candidates.push_back("../default.p6m");

    for (const auto& path : candidates) {
        PvmFile f;
        std::string err;
        if (load_pvm_file(path, f, err) && !f.devices.empty()) {
            if (f.devices[0].map_type == 0) {
                f.devices[0].map_type = 157; // Yamaha FZ6 MapType (PC6-22014B)
            }
            if (out_source_label) *out_source_label = path;
            return f;
        }
    }

#ifdef OPENPC6_HAS_LOCAL_BASE_MAP
    {
        std::vector<uint8_t> raw(kLocalBaseMapBytes, kLocalBaseMapBytes + kLocalBaseMapSize);
        PvmFile f;
        std::string err;
        if (parse_pvm_bytes(raw, f, err) && !f.devices.empty()) {
            if (f.devices[0].map_type == 0) {
                f.devices[0].map_type = 157;
            }
            if (out_source_label) *out_source_label = std::string("Embedded Base Map (") + kLocalBaseMapName + ")";
            return f;
        }
    }
#endif

    if (out_source_label) *out_source_label = "Built-in FZ6 Starter Map";
    return create_fz6_default_map();
}

PvmFile create_fz6_default_map() {
    PvmFile f;
    f.version = 5; // PC6 .p6m
    PvmDeviceMap dev;
    dev.type = PvmDeviceType::PC5;
    dev.map_type = 22014; // Yamaha FZ6 2004-2009 (PC6-22014)
    dev.ds_threshold = 60;
    dev.ds_slope = 2;
    dev.max_fuel_enrichment = 15.0f;
    dev.max_fuel_enleanment = -15.0f;
    dev.max_ign_advance = 8.0f;
    dev.max_ign_retard = -8.0f;
    dev.has_ex_limits = true;
    dev.min_ex_tps = 0.0f;
    dev.max_ex_tps = 100.0f;
    dev.min_ex_rpm = 0;
    dev.max_ex_rpm = 14500;

    dev.system_info.num_channels = 4;
    dev.system_info.num_cylinders = 4;
    dev.system_info.num_gears = 6;
    dev.system_info.associated_cylinders = {0, 1, 2, 3};
    dev.system_info.channel_types = {1, 1, 1, 1};

    // Standard Dynojet FZ6 TPS axis (10 columns)
    PvmAxis tps_ax;
    tps_ax.channel = static_cast<uint8_t>(PvmAxisChannel::ThrottlePosition);
    tps_ax.values = {0, 2, 5, 10, 15, 20, 40, 60, 80, 100};

    // Standard Dynojet FZ6 RPM axis (1000 to 14500 in 500 RPM steps -> 28 rows; clean & realistic)
    PvmAxis rpm_ax;
    rpm_ax.channel = static_cast<uint8_t>(PvmAxisChannel::EngineRPM);
    for (int rpm = 1000; rpm <= 14500; rpm += 500) {
        rpm_ax.values.push_back(static_cast<float>(rpm));
    }

    dev.axes.push_back(tps_ax);
    dev.axes.push_back(rpm_ax);

    // Table 0: Fuel Trim Table (within PC6 +-15% bounds, typical FZ6 slip-on + air filter smooth map)
    PvmTable fuel;
    fuel.position = 1;
    fuel.table_class = static_cast<uint8_t>(PvmTableClass::FuelAdjustment);
    fuel.dimension = 1;
    fuel.channel = static_cast<uint8_t>(PvmTableChannel::FuelAdjustment0);
    fuel.device_channels_mask = 0x0F;
    fuel.gears_mask = 0x3F;
    fuel.x_axis_index = 0;
    fuel.y_axis_index = 1;
    fuel.nx = tps_ax.values.size();
    fuel.ny = rpm_ax.values.size();
    fuel.values.assign(fuel.nx * fuel.ny, 0.0f);

    for (size_t y = 0; y < fuel.ny; ++y) {
        float rpm = rpm_ax.values[y];
        for (size_t x = 0; x < fuel.nx; ++x) {
            float tps = tps_ax.values[x];
            float v = 0.0f;
            // Realistic FZ6 lean-cruise enrichment (3000-6500 RPM light throttle) + top-end WOT enrichment
            if (tps >= 2.0f && tps <= 20.0f && rpm >= 2500.0f && rpm <= 6500.0f) {
                float r_bell = std::exp(-std::pow((rpm - 4500.0f) / 1800.0f, 2.0f));
                float t_bell = std::exp(-std::pow((tps - 10.0f) / 8.0f, 2.0f));
                v += 6.0f * r_bell * t_bell;
            }
            if (tps >= 40.0f && rpm >= 7000.0f) {
                float r_hi = std::clamp((rpm - 7000.0f) / 5500.0f, 0.0f, 1.0f);
                float t_hi = std::clamp((tps - 40.0f) / 60.0f, 0.0f, 1.0f);
                v += 7.0f * r_hi * (0.4f + 0.6f * t_hi);
            }
            if (tps == 0.0f && rpm >= 4000.0f && rpm <= 9000.0f) {
                // Slight decel-pop suppression
                v = 3.0f;
            }
            fuel.values[y * fuel.nx + x] = std::round(std::clamp(v, -15.0f, 15.0f));
        }
    }
    dev.tables.push_back(std::move(fuel));

    // Table 1: Ignition Timing Table (within PC6 +-8 deg bounds)
    PvmTable ign;
    ign.position = 1;
    ign.table_class = static_cast<uint8_t>(PvmTableClass::IgnitionAdjustment);
    ign.dimension = 1;
    ign.channel = static_cast<uint8_t>(PvmTableChannel::IgnitionAdjustment0);
    ign.device_channels_mask = 0x0F;
    ign.gears_mask = 0x3F;
    ign.x_axis_index = 0;
    ign.y_axis_index = 1;
    ign.nx = tps_ax.values.size();
    ign.ny = rpm_ax.values.size();
    ign.values.assign(ign.nx * ign.ny, 0.0f);
    for (size_t y = 0; y < ign.ny; ++y) {
        float rpm = rpm_ax.values[y];
        for (size_t x = 0; x < ign.nx; ++x) {
            float tps = tps_ax.values[x];
            float v = 0.0f;
            if (tps >= 60.0f && rpm >= 6000.0f && rpm <= 12500.0f) {
                v = 2.0f * std::exp(-std::pow((rpm - 9500.0f) / 3000.0f, 2.0f));
            }
            ign.values[y * ign.nx + x] = std::round(std::clamp(v, -8.0f, 8.0f));
        }
    }
    dev.tables.push_back(std::move(ign));

    dev.notes.push_back({1, "Yamaha FZ6 (2004-2009) PC6-22014 Starter Map - OpenPC6 Studio"});
    f.devices.push_back(std::move(dev));
    return f;
}

} // namespace openpc6
