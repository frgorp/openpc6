#include "web_server.hpp"
#include "hid_transport.hpp"
#include "json_util.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "ui_bundle.hpp"
#include "usbv3.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>
using socket_t = SOCKET;
constexpr socket_t kInvalidSock = INVALID_SOCKET;
inline void close_sock(socket_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kInvalidSock = -1;
inline void close_sock(socket_t s) { ::close(s); }
#endif

namespace openpc6 {

namespace {

struct AppState {
    std::mutex mu;
    std::unique_ptr<UsbV3Session> session;
    DeviceSummary summary;
    bool has_summary = false;
    PvmFile current_map;
    std::string current_map_name = "FZ6_PC6_22014_Starter.p6m";
    std::string last_error;
};

JsonValue pvm_to_json(const PvmFile& f, const std::string& name) {
    JsonValue j = JsonValue::make_obj();
    j.obj["name"] = JsonValue::make_str(name);
    j.obj["version"] = JsonValue::make_num(f.version);
    JsonValue devs = JsonValue::make_arr();
    for (const auto& d : f.devices) {
        JsonValue dj = JsonValue::make_obj();
        dj.obj["type"] = JsonValue::make_num(static_cast<uint32_t>(d.type));
        dj.obj["map_type"] = JsonValue::make_num(d.map_type);
        dj.obj["ds_threshold"] = JsonValue::make_num(d.ds_threshold);
        dj.obj["ds_slope"] = JsonValue::make_num(d.ds_slope);
        dj.obj["map_locked"] = JsonValue::make_bool(d.map_locked);
        dj.obj["max_fuel_enrichment"] = JsonValue::make_num(d.max_fuel_enrichment);
        dj.obj["max_fuel_enleanment"] = JsonValue::make_num(d.max_fuel_enleanment);
        dj.obj["max_ign_advance"] = JsonValue::make_num(d.max_ign_advance);
        dj.obj["max_ign_retard"] = JsonValue::make_num(d.max_ign_retard);
        dj.obj["has_ex_limits"] = JsonValue::make_bool(d.has_ex_limits);

        JsonValue si = JsonValue::make_obj();
        si.obj["num_channels"] = JsonValue::make_num(d.system_info.num_channels);
        si.obj["num_cylinders"] = JsonValue::make_num(d.system_info.num_cylinders);
        si.obj["num_gears"] = JsonValue::make_num(d.system_info.num_gears);
        dj.obj["system_info"] = std::move(si);

        JsonValue axes = JsonValue::make_arr();
        for (const auto& ax : d.axes) {
            JsonValue aj = JsonValue::make_obj();
            aj.obj["channel"] = JsonValue::make_num(ax.channel);
            JsonValue vals = JsonValue::make_arr();
            for (float v : ax.values) vals.arr.push_back(JsonValue::make_num(v));
            aj.obj["values"] = std::move(vals);
            axes.arr.push_back(std::move(aj));
        }
        dj.obj["axes"] = std::move(axes);

        JsonValue tbls = JsonValue::make_arr();
        for (const auto& t : d.tables) {
            JsonValue tj = JsonValue::make_obj();
            tj.obj["name"] = JsonValue::make_str(t.display_name());
            tj.obj["position"] = JsonValue::make_num(t.position);
            tj.obj["table_class"] = JsonValue::make_num(t.table_class);
            tj.obj["dimension"] = JsonValue::make_num(t.dimension);
            tj.obj["channel"] = JsonValue::make_num(t.channel);
            tj.obj["device_channels_mask"] = JsonValue::make_num(t.device_channels_mask);
            tj.obj["gears_mask"] = JsonValue::make_num(t.gears_mask);
            tj.obj["x_axis_index"] = JsonValue::make_num(t.x_axis_index);
            tj.obj["y_axis_index"] = JsonValue::make_num(t.y_axis_index);
            tj.obj["nx"] = JsonValue::make_num(static_cast<double>(t.nx));
            tj.obj["ny"] = JsonValue::make_num(static_cast<double>(t.ny));
            JsonValue vals = JsonValue::make_arr();
            for (float v : t.values) vals.arr.push_back(JsonValue::make_num(v));
            tj.obj["values"] = std::move(vals);
            tbls.arr.push_back(std::move(tj));
        }
        dj.obj["tables"] = std::move(tbls);

        JsonValue notes = JsonValue::make_arr();
        for (const auto& n : d.notes) {
            JsonValue nj = JsonValue::make_obj();
            nj.obj["position"] = JsonValue::make_num(n.position);
            nj.obj["text"] = JsonValue::make_str(n.text);
            notes.arr.push_back(std::move(nj));
        }
        dj.obj["notes"] = std::move(notes);
        devs.arr.push_back(std::move(dj));
    }
    j.obj["devices"] = std::move(devs);
    return j;
}

bool json_to_pvm(const JsonValue& j, PvmFile& out, std::string& err) {
    if (!j.has("devices") || j.at("devices").type != JsonValue::Array || j.at("devices").arr.empty()) {
        err = "Invalid map JSON: missing devices[]";
        return false;
    }
    out = PvmFile{};
    out.version = j.at("version").as_int(5);
    for (const auto& dj : j.at("devices").arr) {
        PvmDeviceMap d;
        d.type = static_cast<PvmDeviceType>(dj.at("type").as_int(1));
        d.map_type = dj.at("map_type").as_int(22014);
        d.ds_threshold = dj.at("ds_threshold").as_int(60);
        d.ds_slope = dj.at("ds_slope").as_int(2);
        d.map_locked = dj.at("map_locked").as_bool(false);
        if (dj.has("system_info")) {
            const auto& si = dj.at("system_info");
            d.system_info.num_channels = static_cast<uint8_t>(si.at("num_channels").as_int(4));
            d.system_info.num_cylinders = static_cast<uint8_t>(si.at("num_cylinders").as_int(4));
            d.system_info.num_gears = static_cast<uint8_t>(si.at("num_gears").as_int(6));
        }
        for (const auto& aj : dj.at("axes").arr) {
            PvmAxis ax;
            ax.channel = static_cast<uint8_t>(aj.at("channel").as_int(197));
            for (const auto& vj : aj.at("values").arr) ax.values.push_back(static_cast<float>(vj.as_num()));
            d.axes.push_back(std::move(ax));
        }
        for (const auto& tj : dj.at("tables").arr) {
            PvmTable t;
            t.position = static_cast<uint8_t>(tj.at("position").as_int(1));
            t.table_class = static_cast<uint8_t>(tj.at("table_class").as_int(64));
            t.dimension = static_cast<uint8_t>(tj.at("dimension").as_int(1));
            t.channel = static_cast<uint8_t>(tj.at("channel").as_int(208));
            t.device_channels_mask = static_cast<uint8_t>(tj.at("device_channels_mask").as_int(0x0F));
            t.gears_mask = static_cast<uint8_t>(tj.at("gears_mask").as_int(0x3F));
            t.x_axis_index = tj.at("x_axis_index").as_int(0);
            t.y_axis_index = tj.at("y_axis_index").as_int(-1);
            t.nx = static_cast<size_t>(tj.at("nx").as_int(0));
            t.ny = static_cast<size_t>(tj.at("ny").as_int(1));
            for (const auto& vj : tj.at("values").arr) t.values.push_back(static_cast<float>(vj.as_num()));
            d.tables.push_back(std::move(t));
        }
        for (const auto& nj : dj.at("notes").arr) {
            d.notes.push_back({nj.at("position").as_int(1), nj.at("text").as_str()});
        }
        out.devices.push_back(std::move(d));
    }
    return true;
}

JsonValue summary_to_json(const DeviceSummary& s) {
    JsonValue j = JsonValue::make_obj();
    j.obj["board_id"] = JsonValue::make_num(s.boot.board_id);
    j.obj["board_name"] = JsonValue::make_str(s.board_name);
    j.obj["hw_version"] = JsonValue::make_num(s.boot.hardware_version);
    j.obj["bootloader_version"] = JsonValue::make_str(s.boot.bootloader_version);
    j.obj["firmware_version"] = JsonValue::make_str(s.firmware.firmware_version);
    j.obj["flash_size"] = JsonValue::make_num(s.boot.flash_size);
    j.obj["fram_size"] = JsonValue::make_num(s.boot.fram_size);
    j.obj["part_number"] = JsonValue::make_str(s.mfg.part_number);
    j.obj["map_type"] = JsonValue::make_num(s.mfg.map_type);
    j.obj["serial_number"] = JsonValue::make_str(s.mfg.serial_number);
    j.obj["guid"] = JsonValue::make_str(s.mfg.guid_hex);
    j.obj["table_list_addr"] = JsonValue::make_num(s.default_addrs.table_list_addr);
    j.obj["num_channels"] = JsonValue::make_num(s.sys_info.num_channels);
    j.obj["num_cylinders"] = JsonValue::make_num(s.sys_info.num_cylinders);
    j.obj["num_gears"] = JsonValue::make_num(s.sys_info.num_gears);

    JsonValue ex = JsonValue::make_obj();
    ex.obj["present"] = JsonValue::make_bool(s.ex_cfg.present);
    ex.obj["min_tps"] = JsonValue::make_num(s.ex_cfg.min_tps);
    ex.obj["max_tps"] = JsonValue::make_num(s.ex_cfg.max_tps);
    ex.obj["min_rpm"] = JsonValue::make_num(s.ex_cfg.min_rpm);
    ex.obj["max_rpm"] = JsonValue::make_num(s.ex_cfg.max_rpm);
    ex.obj["max_fuel_change"] = JsonValue::make_num(s.ex_cfg.max_fuel_change);
    ex.obj["min_fuel_change"] = JsonValue::make_num(s.ex_cfg.min_fuel_change);
    ex.obj["max_ign_change"] = JsonValue::make_num(s.ex_cfg.max_ign_change);
    ex.obj["min_ign_change"] = JsonValue::make_num(s.ex_cfg.min_ign_change);
    j.obj["ex_limits"] = std::move(ex);

    JsonValue tps = JsonValue::make_obj();
    tps.obj["present"] = JsonValue::make_bool(s.tps_cfg.present);
    tps.obj["mode"] = JsonValue::make_num(s.tps_cfg.mode);
    tps.obj["num_translations"] = JsonValue::make_num(s.tps_cfg.num_translations);
    tps.obj["closed_mv"] = JsonValue::make_num(s.tps_cfg.voltages_mv[0]);
    tps.obj["wot_mv"] = JsonValue::make_num(s.tps_cfg.voltages_mv[std::max(1, static_cast<int>(s.tps_cfg.num_translations) - 1)]);
    j.obj["tps"] = std::move(tps);

    JsonValue ap = JsonValue::make_obj();
    ap.obj["present"] = JsonValue::make_bool(s.accel_pump.present);
    ap.obj["mode"] = JsonValue::make_num(s.accel_pump.mode);
    ap.obj["roc_trigger"] = JsonValue::make_num(s.accel_pump.roc_trigger);
    ap.obj["duration"] = JsonValue::make_num(s.accel_pump.duration);
    ap.obj["adjustment"] = JsonValue::make_num(s.accel_pump.adjustment);
    j.obj["accel_pump"] = std::move(ap);

    JsonValue qs = JsonValue::make_obj();
    qs.obj["present"] = JsonValue::make_bool(s.quick_shift.present);
    qs.obj["mode"] = JsonValue::make_num(s.quick_shift.mode);
    qs.obj["min_rpm"] = JsonValue::make_num(s.quick_shift.min_rpm);
    qs.obj["filter_time"] = JsonValue::make_num(s.quick_shift.filter_time);
    JsonValue kt = JsonValue::make_arr();
    for (float v : s.quick_shift.kill_times_ms) kt.arr.push_back(JsonValue::make_num(v));
    qs.obj["kill_times_ms"] = std::move(kt);
    j.obj["quick_shift"] = std::move(qs);

    JsonValue lc = JsonValue::make_obj();
    lc.obj["present"] = JsonValue::make_bool(s.launch_ctrl.present);
    lc.obj["rpm"] = JsonValue::make_num(s.launch_ctrl.rpm);
    lc.obj["arm_mode"] = JsonValue::make_num(s.launch_ctrl.arm_mode);
    lc.obj["activate_timer_s"] = JsonValue::make_num(s.launch_ctrl.activate_timer_s);
    j.obj["launch_control"] = std::move(lc);

    return j;
}

struct HttpRequest {
    std::string method;
    std::string path;
    std::string query;
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json; charset=utf-8";
    std::string extra_headers;
    std::string body;
};

HttpResponse json_ok(const JsonValue& v) {
    HttpResponse r;
    r.status = 200;
    r.body = json_dump(v);
    return r;
}

HttpResponse json_err(int code, const std::string& msg) {
    JsonValue j = JsonValue::make_obj();
    j.obj["ok"] = JsonValue::make_bool(false);
    j.obj["error"] = JsonValue::make_str(msg);
    HttpResponse r;
    r.status = code;
    r.body = json_dump(j);
    return r;
}

bool read_http_request(socket_t sock, HttpRequest& req) {
    std::string raw;
    raw.reserve(4096);
    char buf[4096];
    size_t hdr_end = std::string::npos;
    while (hdr_end == std::string::npos) {
        int n = static_cast<int>(recv(sock, buf, sizeof(buf), 0));
        if (n <= 0) return false;
        raw.append(buf, static_cast<size_t>(n));
        hdr_end = raw.find("\r\n\r\n");
        if (raw.size() > 64 * 1024) return false;
    }

    std::string hdrs = raw.substr(0, hdr_end);
    size_t content_len = 0;
    std::istringstream hs(hdrs);
    std::string req_line;
    if (!std::getline(hs, req_line)) return false;
    if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();
    {
        std::istringstream rl(req_line);
        std::string target;
        rl >> req.method >> target;
        auto qpos = target.find('?');
        if (qpos != std::string::npos) {
            req.path = target.substr(0, qpos);
            req.query = target.substr(qpos + 1);
        } else {
            req.path = target;
        }
    }
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
        if (lower.rfind("content-length:", 0) == 0) {
            try { content_len = std::stoull(line.substr(15)); } catch (...) { content_len = 0; }
        }
    }
    if (content_len > 8 * 1024 * 1024) return false;

    req.body = raw.substr(hdr_end + 4);
    while (req.body.size() < content_len) {
        int n = static_cast<int>(recv(sock, buf, sizeof(buf), 0));
        if (n <= 0) break;
        req.body.append(buf, static_cast<size_t>(n));
    }
    if (req.body.size() > content_len) req.body.resize(content_len);
    return true;
}

void send_all(socket_t sock, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = static_cast<int>(send(sock, data + sent, static_cast<int>(len - sent), 0));
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

void send_http_response(socket_t sock, const HttpResponse& resp) {
    const char* st_text = (resp.status == 200) ? "OK" : (resp.status == 400 ? "Bad Request" : (resp.status == 404 ? "Not Found" : "Error"));
    std::ostringstream oss;
    oss << "HTTP/1.1 " << resp.status << " " << st_text << "\r\n"
        << "Content-Type: " << resp.content_type << "\r\n"
        << "Content-Length: " << resp.body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "Connection: close\r\n"
        << resp.extra_headers
        << "\r\n";
    std::string head = oss.str();
    send_all(sock, head.data(), head.size());
    if (!resp.body.empty()) send_all(sock, resp.body.data(), resp.body.size());
}

std::string get_query_param(const std::string& q, const std::string& key) {
    std::istringstream iss(q);
    std::string pair;
    while (std::getline(iss, pair, '&')) {
        auto eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            return pair.substr(eq + 1);
        }
    }
    return "";
}

HttpResponse handle_request(AppState& st, const HttpRequest& req) {
    if (req.method == "GET" && (req.path == "/" || req.path == "/index.html")) {
        HttpResponse r;
        r.content_type = "text/html; charset=utf-8";
        r.body = std::string(kStudioIndexHtml);
        return r;
    }

    if (req.method == "GET" && req.path == "/api/devices") {
        auto devs = enumerate_dynojet_devices();
        JsonValue arr = JsonValue::make_arr();
        for (const auto& d : devs) {
            JsonValue dj = JsonValue::make_obj();
            dj.obj["path"] = JsonValue::make_str(d.path);
            dj.obj["vid"] = JsonValue::make_num(d.vid);
            dj.obj["pid"] = JsonValue::make_num(d.pid);
            dj.obj["product_name"] = JsonValue::make_str(d.product_name);
            dj.obj["serial"] = JsonValue::make_str(d.serial);
            dj.obj["is_simulator"] = JsonValue::make_bool(false);
            arr.arr.push_back(std::move(dj));
        }
        // Always include built-in Yamaha FZ6 PC6-22014 simulator
        JsonValue sim = JsonValue::make_obj();
        sim.obj["path"] = JsonValue::make_str("sim://fz6-pc6-22014");
        sim.obj["vid"] = JsonValue::make_num(DYNOJET_VID);
        sim.obj["pid"] = JsonValue::make_num(PID_PC6);
        sim.obj["product_name"] = JsonValue::make_str("FZ6 PC6-22014 Simulator (Virtual Unit)");
        sim.obj["serial"] = JsonValue::make_str("FZ6-SIM-0022014");
        sim.obj["is_simulator"] = JsonValue::make_bool(true);
        arr.arr.push_back(std::move(sim));

        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["devices"] = std::move(arr);
        return json_ok(out);
    }

    if (req.method == "GET" && req.path == "/api/state") {
        std::lock_guard<std::mutex> lk(st.mu);
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["connected"] = JsonValue::make_bool(st.session && st.session->is_open());
        out.obj["device_path"] = JsonValue::make_str(st.session ? st.session->device_path() : "");
        out.obj["is_simulator"] = JsonValue::make_bool(st.session && st.session->is_simulator());
        if (st.has_summary) out.obj["summary"] = summary_to_json(st.summary);
        out.obj["map"] = pvm_to_json(st.current_map, st.current_map_name);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/connect") {
        JsonValue body;
        std::string target_path = "sim://fz6-pc6-22014";
        if (!req.body.empty() && json_parse(req.body, body)) {
            target_path = body.at("path").as_str(target_path);
        }
        std::lock_guard<std::mutex> lk(st.mu);
        st.session.reset();
        st.has_summary = false;

        std::unique_ptr<IHidTransport> tr;
        std::string err;
        if (target_path.rfind("sim://", 0) == 0) {
            tr = create_fz6_simulator();
        } else {
            auto devs = enumerate_dynojet_devices();
            HidDeviceInfo chosen;
            bool found = false;
            for (const auto& d : devs) {
                if (d.path == target_path || target_path == "auto") {
                    chosen = d; found = true; break;
                }
            }
            if (!found) return json_err(404, "Dynojet USB HID device not found at: " + target_path);
            tr = open_hid_device(chosen, err);
            if (!tr) return json_err(500, err);
        }

        st.session = std::make_unique<UsbV3Session>(std::move(tr));
        Pc6Client client(*st.session);
        if (!client.read_device_summary(st.summary, err)) {
            st.session.reset();
            return json_err(500, "Connected to HID, but protocol handshake failed: " + err);
        }
        st.has_summary = true;

        // Also read the live map currently stored in the PC6
        PvmFile dev_map;
        std::string map_err;
        if (client.read_map(st.summary, dev_map, map_err)) {
            st.current_map = std::move(dev_map);
            st.current_map_name = (st.summary.mfg.part_number.empty() ? "PC6" : st.summary.mfg.part_number) + "_live.p6m";
        }

        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["connected"] = JsonValue::make_bool(true);
        out.obj["is_simulator"] = JsonValue::make_bool(st.session->is_simulator());
        out.obj["summary"] = summary_to_json(st.summary);
        out.obj["map"] = pvm_to_json(st.current_map, st.current_map_name);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/disconnect") {
        std::lock_guard<std::mutex> lk(st.mu);
        st.session.reset();
        st.has_summary = false;
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/map/read") {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.session->is_open() || !st.has_summary) {
            return json_err(400, "No device connected");
        }
        Pc6Client client(*st.session);
        PvmFile dev_map;
        std::string err;
        if (!client.read_map(st.summary, dev_map, err)) return json_err(500, err);
        st.current_map = std::move(dev_map);
        st.current_map_name = (st.summary.mfg.part_number.empty() ? "PC6" : st.summary.mfg.part_number) + "_live.p6m";
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["map"] = pvm_to_json(st.current_map, st.current_map_name);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/map/write") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON payload");
        bool enforce_limits = body.at("enforce_limits").as_bool(true);
        PvmFile f;
        std::string err;
        if (!json_to_pvm(body.at("map"), f, err)) return json_err(400, err);

        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.session->is_open() || !st.has_summary) {
            return json_err(400, "No device connected");
        }
        Pc6Client client(*st.session);
        if (!client.write_map(st.summary, f.devices[0], enforce_limits, err)) {
            return json_err(500, err);
        }
        st.current_map = std::move(f);
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["message"] = JsonValue::make_str("Map written to PC6 FRAM and verified!");
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/map/upload") {
        std::vector<uint8_t> bytes(req.body.begin(), req.body.end());
        PvmFile f;
        std::string err;
        if (!parse_pvm_bytes(bytes, f, err)) return json_err(400, err);
        std::string fname = get_query_param(req.query, "name");
        if (fname.empty()) fname = "imported.p6m";
        bool is_compare = (get_query_param(req.query, "compare") == "1");
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["map"] = pvm_to_json(f, fname);
        if (!is_compare) {
            std::lock_guard<std::mutex> lk(st.mu);
            st.current_map = std::move(f);
            st.current_map_name = fname;
        }
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/map/download") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON");
        PvmFile f;
        std::string err;
        if (!json_to_pvm(body.at("map"), f, err)) return json_err(400, err);
        bool force_p6m = body.at("format").as_str("p6m") != "pvm";
        auto bytes = serialize_pvm_bytes(f, force_p6m);
        HttpResponse r;
        r.status = 200;
        r.content_type = "application/octet-stream";
        r.extra_headers = std::string("Content-Disposition: attachment; filename=\"") +
                          (force_p6m ? "fz6_tune.p6m" : "fz6_tune.pvm") + "\"\r\n";
        r.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return r;
    }

    if (req.method == "POST" && req.path == "/api/map/default-fz6") {
        std::lock_guard<std::mutex> lk(st.mu);
        st.current_map = create_fz6_default_map();
        st.current_map_name = "FZ6_PC6_22014_Starter.p6m";
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["map"] = pvm_to_json(st.current_map, st.current_map_name);
        return json_ok(out);
    }

    if (req.method == "GET" && req.path == "/api/telemetry") {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.session->is_open()) {
            return json_err(400, "Not connected");
        }
        Pc6Client client(*st.session);
        LiveTelemetry t;
        std::string err;
        if (!client.read_live_telemetry(t, err)) return json_err(500, err);
        JsonValue j = JsonValue::make_obj();
        j.obj["ok"] = JsonValue::make_bool(true);
        j.obj["rpm"] = JsonValue::make_num(t.rpm);
        j.obj["tps"] = JsonValue::make_num(t.tps);
        j.obj["tps_volts"] = JsonValue::make_num(t.tps_volts);
        j.obj["speed"] = JsonValue::make_num(t.speed);
        j.obj["gear"] = JsonValue::make_num(t.gear);
        j.obj["map_position"] = JsonValue::make_num(t.map_position);
        j.obj["duty_in"] = JsonValue::make_num(t.duty_in);
        j.obj["duty_out"] = JsonValue::make_num(t.duty_out);
        j.obj["fuel_adj"] = JsonValue::make_num(t.fuel_adj);
        j.obj["engine_temp"] = JsonValue::make_num(t.engine_temp);
        j.obj["battery_volts"] = JsonValue::make_num(t.battery_volts);
        j.obj["afr0"] = JsonValue::make_num(t.afr0);
        j.obj["lambda0"] = JsonValue::make_num(t.lambda0);
        j.obj["target_afr0"] = JsonValue::make_num(t.target_afr0);
        j.obj["cpu_load"] = JsonValue::make_num(t.cpu_load);
        j.obj["error_count"] = JsonValue::make_num(t.error_count);
        return json_ok(j);
    }

    if (req.method == "POST" && req.path == "/api/config/tps") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON");
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.has_summary) return json_err(400, "Not connected");
        TpsConfig cfg = st.summary.tps_cfg;
        cfg.num_translations = 2;
        cfg.voltages_mv[0] = static_cast<uint16_t>(body.at("closed_mv").as_int(cfg.voltages_mv[0]));
        cfg.voltages_mv[1] = static_cast<uint16_t>(body.at("wot_mv").as_int(cfg.voltages_mv[1]));
        cfg.tps_x10[0] = 0;
        cfg.tps_x10[1] = 1000;
        Pc6Client client(*st.session);
        std::string err;
        if (!client.write_tps_calibration(cfg, err)) return json_err(500, err);
        st.summary.tps_cfg = cfg;
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["summary"] = summary_to_json(st.summary);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/config/accel-pump") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON");
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.has_summary) return json_err(400, "Not connected");
        AccelPumpConfig cfg = st.summary.accel_pump;
        cfg.mode = static_cast<uint8_t>(body.at("mode").as_int(cfg.mode));
        cfg.roc_trigger = static_cast<float>(body.at("roc_trigger").as_num(cfg.roc_trigger));
        cfg.duration = static_cast<uint16_t>(body.at("duration").as_int(cfg.duration));
        cfg.adjustment = static_cast<int8_t>(std::clamp(body.at("adjustment").as_int(cfg.adjustment), -15, 25));
        Pc6Client client(*st.session);
        std::string err;
        if (!client.write_accel_pump(cfg, err)) return json_err(500, err);
        st.summary.accel_pump = cfg;
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["summary"] = summary_to_json(st.summary);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/config/quick-shift") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON");
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.has_summary) return json_err(400, "Not connected");
        QuickShiftConfig cfg = st.summary.quick_shift;
        cfg.mode = static_cast<uint8_t>(body.at("mode").as_int(cfg.mode));
        cfg.min_rpm = static_cast<uint16_t>(body.at("min_rpm").as_int(cfg.min_rpm));
        cfg.filter_time = static_cast<uint16_t>(body.at("filter_time").as_int(cfg.filter_time));
        if (body.has("kill_times_ms") && body.at("kill_times_ms").arr.size() == 5) {
            for (int i = 0; i < 5; ++i) cfg.kill_times_ms[i] = static_cast<float>(body.at("kill_times_ms").arr[i].as_num());
        }
        Pc6Client client(*st.session);
        std::string err;
        if (!client.write_quick_shift(cfg, err)) return json_err(500, err);
        st.summary.quick_shift = cfg;
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["summary"] = summary_to_json(st.summary);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/config/launch-control") {
        JsonValue body;
        if (!json_parse(req.body, body)) return json_err(400, "Invalid JSON");
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.has_summary) return json_err(400, "Not connected");
        LaunchControlConfig cfg = st.summary.launch_ctrl;
        cfg.rpm = static_cast<uint16_t>(body.at("rpm").as_int(cfg.rpm));
        cfg.arm_mode = static_cast<uint8_t>(body.at("arm_mode").as_int(cfg.arm_mode));
        cfg.activate_timer_s = static_cast<float>(body.at("activate_timer_s").as_num(cfg.activate_timer_s));
        Pc6Client client(*st.session);
        std::string err;
        if (!client.write_launch_control(cfg, err)) return json_err(500, err);
        st.summary.launch_ctrl = cfg;
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["summary"] = summary_to_json(st.summary);
        return json_ok(out);
    }

    if (req.method == "POST" && req.path == "/api/errors/clear") {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.session->is_open()) return json_err(400, "Not connected");
        Pc6Client client(*st.session);
        std::string err;
        if (!client.clear_errors(err)) return json_err(500, err);
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        return json_ok(out);
    }

    if (req.method == "GET" && req.path == "/api/wirelog") {
        std::lock_guard<std::mutex> lk(st.mu);
        JsonValue arr = JsonValue::make_arr();
        if (st.session) {
            for (const auto& e : st.session->get_wire_log()) {
                JsonValue ej = JsonValue::make_obj();
                ej.obj["ts"] = JsonValue::make_num(static_cast<double>(e.timestamp_ms));
                ej.obj["dir"] = JsonValue::make_str(e.tx ? "TX" : "RX");
                ej.obj["route"] = JsonValue::make_num(e.route);
                ej.obj["cmd"] = JsonValue::make_num(e.command);
                ej.obj["len"] = JsonValue::make_num(e.length);
                ej.obj["hex"] = JsonValue::make_str(e.hex_preview);
                arr.arr.push_back(std::move(ej));
            }
        }
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["frames"] = std::move(arr);
        return json_ok(out);
    }

    if (req.method == "GET" && req.path == "/api/mem") {
        std::string addr_s = get_query_param(req.query, "addr");
        std::string len_s = get_query_param(req.query, "len");
        uint32_t addr = 0x80000000u;
        size_t len = 256;
        try { if (!addr_s.empty()) addr = static_cast<uint32_t>(std::stoul(addr_s, nullptr, 0)); } catch (...) {}
        try { if (!len_s.empty()) len = std::clamp<size_t>(std::stoul(len_s, nullptr, 0), 1, 2048); } catch (...) {}

        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.session || !st.session->is_open()) return json_err(400, "Not connected");
        Pc6Client client(*st.session);
        std::vector<uint8_t> mem;
        std::string err;
        if (!client.read_memory(addr, len, mem, err)) return json_err(500, err);
        std::ostringstream hs;
        hs << std::hex << std::setfill('0');
        for (size_t i = 0; i < mem.size(); ++i) {
            if (i) hs << ' ';
            hs << std::setw(2) << static_cast<int>(mem[i]);
        }
        JsonValue out = JsonValue::make_obj();
        out.obj["ok"] = JsonValue::make_bool(true);
        out.obj["addr"] = JsonValue::make_num(addr);
        out.obj["len"] = JsonValue::make_num(static_cast<double>(mem.size()));
        out.obj["hex"] = JsonValue::make_str(hs.str());
        return json_ok(out);
    }

    return json_err(404, "Not found: " + req.path);
}

void launch_browser(const std::string& url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + url + "\" >/dev/null 2>&1 &";
    (void)std::system(cmd.c_str());
#else
    std::string cmd = "xdg-open \"" + url + "\" >/dev/null 2>&1 &";
    (void)std::system(cmd.c_str());
#endif
}

} // namespace

int run_studio_server(const ServerOptions& opts) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup failed\n";
        return 1;
    }
#endif

    AppState state;
    if (!opts.initial_map_file.empty()) {
        std::string err;
        if (load_pvm_file(opts.initial_map_file, state.current_map, err)) {
            state.current_map_name = opts.initial_map_file;
        } else {
            std::cerr << "Warning: could not open " << opts.initial_map_file << ": " << err << "\n";
            state.current_map = create_fz6_default_map();
        }
    } else {
        state.current_map = create_fz6_default_map();
    }

    if (opts.auto_sim) {
        state.session = std::make_unique<UsbV3Session>(create_fz6_simulator());
        Pc6Client c(*state.session);
        std::string err;
        if (c.read_device_summary(state.summary, err)) {
            state.has_summary = true;
            c.read_map(state.summary, state.current_map, err);
            state.current_map_name = "PC6-22014_live.p6m";
        }
    }

    socket_t srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == kInvalidSock) {
        std::cerr << "Failed to create socket\n";
        return 1;
    }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(opts.port);
    inet_pton(AF_INET, opts.bind_host.c_str(), &addr.sin_addr);

    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "Failed to bind " << opts.bind_host << ":" << opts.port << "\n";
        close_sock(srv);
        return 1;
    }
    if (listen(srv, 16) != 0) {
        std::cerr << "listen() failed\n";
        close_sock(srv);
        return 1;
    }

    std::string url = "http://" + opts.bind_host + ":" + std::to_string(opts.port);
    std::cout << "====================================================\n"
              << " OpenPC6 Studio (Power Commander 6 / V Open Tuning)\n"
              << " URL: " << url << "\n"
              << " Press Ctrl+C to quit.\n"
              << "====================================================\n";
    if (opts.open_browser) launch_browser(url);

    while (true) {
        socket_t cli = accept(srv, nullptr, nullptr);
        if (cli == kInvalidSock) continue;
        std::thread([cli, &state]() {
            HttpRequest req;
            if (read_http_request(cli, req)) {
                HttpResponse resp = handle_request(state, req);
                send_http_response(cli, resp);
            }
            close_sock(cli);
        }).detach();
    }

    close_sock(srv);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}

} // namespace openpc6
