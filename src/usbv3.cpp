#include "usbv3.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace openpc6 {

namespace {
uint64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void write_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void write_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
std::string hex_preview_str(const std::vector<uint8_t>& d, size_t max_bytes = 24) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    size_t n = std::min(d.size(), max_bytes);
    for (size_t i = 0; i < n; ++i) {
        if (i) oss << ' ';
        oss << std::setw(2) << static_cast<int>(d[i]);
    }
    if (d.size() > max_bytes) oss << " ...";
    return oss.str();
}
} // namespace

UsbV3Session::UsbV3Session(std::unique_ptr<IHidTransport> transport)
    : transport_(std::move(transport)) {}

UsbV3Session::~UsbV3Session() { close(); }

bool UsbV3Session::is_open() const {
    return transport_ && transport_->is_open();
}

void UsbV3Session::close() {
    std::lock_guard<std::mutex> lk(io_mutex_);
    if (transport_) transport_->close();
}

std::string UsbV3Session::device_path() const { return transport_ ? transport_->path() : ""; }
uint16_t UsbV3Session::device_vid() const { return transport_ ? transport_->vid() : 0; }
uint16_t UsbV3Session::device_pid() const { return transport_ ? transport_->pid() : 0; }
bool UsbV3Session::is_simulator() const { return transport_ && transport_->is_simulator(); }

std::vector<std::array<uint8_t, 64>> UsbV3Session::encode_message(const UsbV3Message& msg) {
    std::vector<std::array<uint8_t, 64>> reports;
    if (msg.data.size() > 4092) return reports;
    uint16_t wire_len = static_cast<uint16_t>(4 + msg.data.size());

    std::array<uint8_t, 64> first{};
    write_le32(&first[0], static_cast<uint32_t>(msg.route));
    write_le16(&first[4], msg.command);
    write_le16(&first[6], wire_len);

    size_t sent = std::min<size_t>(msg.data.size(), 56);
    if (sent > 0) {
        std::memcpy(&first[8], msg.data.data(), sent);
    }
    reports.push_back(first);

    while (sent < msg.data.size()) {
        std::array<uint8_t, 64> cont{};
        write_le32(&cont[0], static_cast<uint32_t>(msg.route));
        size_t chunk = std::min<size_t>(msg.data.size() - sent, 60);
        std::memcpy(&cont[4], msg.data.data() + sent, chunk);
        reports.push_back(cont);
        sent += chunk;
    }
    return reports;
}

void UsbV3Session::log_frame(bool tx, const UsbV3Message& msg) {
    std::lock_guard<std::mutex> lk(log_mutex_);
    WireLogEntry e;
    e.timestamp_ms = now_ms();
    e.tx = tx;
    e.route = msg.route;
    e.command = msg.command;
    e.length = static_cast<uint16_t>(msg.data.size());
    e.hex_preview = hex_preview_str(msg.data);
    wire_log_.push_back(std::move(e));
    if (wire_log_.size() > 250) wire_log_.pop_front();
}

std::vector<WireLogEntry> UsbV3Session::get_wire_log() const {
    std::lock_guard<std::mutex> lk(log_mutex_);
    return {wire_log_.begin(), wire_log_.end()};
}

void UsbV3Session::clear_wire_log() {
    std::lock_guard<std::mutex> lk(log_mutex_);
    wire_log_.clear();
}

bool UsbV3Session::exchange(uint16_t command, const std::vector<uint8_t>& req_data,
                            UsbV3Message& resp, int timeout_ms, std::string& err, int retries) {
    std::lock_guard<std::mutex> lk(io_mutex_);
    if (!transport_ || !transport_->is_open()) {
        err = "Device not connected";
        return false;
    }
    if (req_data.size() > 4092) {
        err = "UsbV3 payload exceeds max 4092 bytes";
        return false;
    }
    int attempts = std::max(1, retries);
    for (int a = 0; a < attempts; ++a) {
        UsbV3Message req;
        req.route = ++next_route_;
        if (req.route <= 0) req.route = next_route_ = 1;
        req.command = command;
        req.data = req_data;
        if (exchange_once(req, resp, timeout_ms, err)) {
            return true;
        }
    }
    return false;
}

bool UsbV3Session::exchange_once(const UsbV3Message& req, UsbV3Message& resp,
                                 int timeout_ms, std::string& err) {
    auto reports = encode_message(req);
    log_frame(true, req);
    for (const auto& rpt : reports) {
        if (!transport_->write_report(rpt, err)) {
            return false;
        }
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool receiving = false;
    UsbV3Message cur;
    size_t expected_data_len = 0;
    size_t received_len = 0;

    while (true) {
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            err = "USB V3 response timeout";
            return false;
        }
        int rem_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (rem_ms < 1) rem_ms = 1;

        std::array<uint8_t, 64> rpt{};
        int r = transport_->read_report(rpt, rem_ms, err);
        if (r < 0) return false;
        if (r == 0) {
            if (std::chrono::steady_clock::now() >= deadline) {
                err = "USB V3 response timeout";
                return false;
            }
            continue;
        }

        int32_t r_route = static_cast<int32_t>(read_le32(&rpt[0]));
        if (receiving && r_route == cur.route) {
            size_t chunk = std::min<size_t>(expected_data_len - received_len, 60);
            std::memcpy(cur.data.data() + received_len, &rpt[4], chunk);
            received_len += chunk;
        } else {
            uint16_t r_cmd = read_le16(&rpt[4]);
            uint16_t r_len = read_le16(&rpt[6]);
            if (r_len < 4 || r_len > 4096) {
                receiving = false;
                continue;
            }
            cur.route = r_route;
            cur.command = r_cmd;
            expected_data_len = static_cast<size_t>(r_len - 4);
            cur.data.assign(expected_data_len, 0);
            size_t chunk = std::min<size_t>(expected_data_len, 56);
            if (chunk > 0) {
                std::memcpy(cur.data.data(), &rpt[8], chunk);
            }
            received_len = chunk;
            receiving = true;
        }

        if (receiving && received_len >= expected_data_len) {
            receiving = false;
            log_frame(false, cur);
            if (cur.route == req.route && cur.command == req.command) {
                resp = std::move(cur);
                return true;
            }
            // Ignore unsolicited streaming messages (0x0010 / 0x0011) or stale replies.
        }
    }
}

} // namespace openpc6
