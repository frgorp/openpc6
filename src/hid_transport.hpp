#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openpc6 {

constexpr uint16_t DYNOJET_VID = 0x10B6;
constexpr uint16_t PID_PC5     = 0x0502;
constexpr uint16_t PID_BOOT    = 0x0503;
constexpr uint16_t PID_SFM     = 0x0504;
constexpr uint16_t PID_IM5     = 0x0505;
constexpr uint16_t PID_DFC5    = 0x0506;
constexpr uint16_t PID_PC6     = 0x05F2;
constexpr uint16_t PID_DFC6    = 0x05F6;

struct HidDeviceInfo {
    std::string path;
    uint16_t vid = 0;
    uint16_t pid = 0;
    std::string product_name;
    std::string serial;
    bool is_simulator = false;
};

// Transport operates on 64-byte HID report payloads (Report ID 0x00 handled internally by OS layer).
class IHidTransport {
public:
    virtual ~IHidTransport() = default;
    virtual bool is_open() const = 0;
    virtual void close() = 0;
    virtual std::string path() const = 0;
    virtual uint16_t vid() const = 0;
    virtual uint16_t pid() const = 0;
    virtual bool is_simulator() const { return false; }

    // Write one 64-byte HID payload (OS prepends Report ID 0x00).
    virtual bool write_report(const std::array<uint8_t, 64>& payload, std::string& err) = 0;

    // Read one 64-byte HID payload with timeout_ms. Returns: 1 = got report, 0 = timeout, -1 = error/disconnect.
    virtual int read_report(std::array<uint8_t, 64>& out_payload, int timeout_ms, std::string& err) = 0;
};

// Enumerate connected Dynojet Power Commander HID devices (VID 0x10B6).
std::vector<HidDeviceInfo> enumerate_dynojet_devices();

// Open a real OS HID device by path (Linux /dev/hidrawX, Windows HID device path).
std::unique_ptr<IHidTransport> open_hid_device(const HidDeviceInfo& info, std::string& err);

// Create an in-memory Yamaha FZ6 PC6-22014 hardware simulator implementing the exact UsbV3/FRAM/Flash protocol.
std::unique_ptr<IHidTransport> create_fz6_simulator();

std::string product_name_for_pid(uint16_t pid);

} // namespace openpc6
