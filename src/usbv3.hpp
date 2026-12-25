#pragma once
#include "hid_transport.hpp"
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace openpc6 {

struct UsbV3Message {
    int32_t route = 0;
    uint16_t command = 0;
    std::vector<uint8_t> data;
};

struct WireLogEntry {
    uint64_t timestamp_ms = 0;
    bool tx = false;
    int32_t route = 0;
    uint16_t command = 0;
    uint16_t length = 0;
    std::string hex_preview;
};

// Implements Dynojet's UsbV3 framing over 64-byte USB HID reports:
//   First report:        [route:i32][command:u16][length=(4+data_len):u16][data:<=56B]
//   Continuation report: [route:i32][data:<=60B]
class UsbV3Session {
public:
    explicit UsbV3Session(std::unique_ptr<IHidTransport> transport);
    ~UsbV3Session();

    bool is_open() const;
    void close();
    std::string device_path() const;
    uint16_t device_vid() const;
    uint16_t device_pid() const;
    bool is_simulator() const;

    // Encode a message into 64-byte HID payloads (public for unit testing).
    static std::vector<std::array<uint8_t, 64>> encode_message(const UsbV3Message& msg);

    // Send a UsbV3 request and wait for matching (route, command) response.
    bool exchange(uint16_t command, const std::vector<uint8_t>& req_data,
                  UsbV3Message& resp, int timeout_ms, std::string& err, int retries = 3);

    // Recent wire frames for protocol inspector.
    std::vector<WireLogEntry> get_wire_log() const;
    void clear_wire_log();

private:
    bool exchange_once(const UsbV3Message& req, UsbV3Message& resp, int timeout_ms, std::string& err);
    void log_frame(bool tx, const UsbV3Message& msg);

    std::unique_ptr<IHidTransport> transport_;
    mutable std::mutex io_mutex_;
    mutable std::mutex log_mutex_;
    std::deque<WireLogEntry> wire_log_;
    int32_t next_route_ = 0x1000;
};

} // namespace openpc6
