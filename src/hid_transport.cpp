#include "hid_transport.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "usbv3.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#elif defined(__linux__)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <linux/hidraw.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace openpc6 {

std::string product_name_for_pid(uint16_t pid) {
    switch (pid) {
        case PID_PC6:  return "Dynojet Power Commander 6";
        case PID_PC5:  return "Dynojet Power Commander V";
        case PID_DFC6: return "Dynojet DFC 6";
        case PID_DFC5: return "Dynojet DFC 5";
        case PID_SFM:  return "Dynojet Secondary Fuel Module";
        case PID_IM5:  return "Dynojet Ignition Module V";
        case PID_BOOT: return "Dynojet Bootloader";
        default:       return "Dynojet HID Device";
    }
}

namespace {
bool is_supported_pid(uint16_t pid) {
    return pid == PID_PC6 || pid == PID_PC5 || pid == PID_DFC6 ||
           pid == PID_DFC5 || pid == PID_SFM || pid == PID_IM5 || pid == PID_BOOT;
}

void wr_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
void wr_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
uint16_t rd_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
uint32_t rd_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
} // namespace

// ============================================================================
// Platform-Native HID Transport (Linux hidraw / Windows hid.dll)
// ============================================================================
#ifdef __linux__

class LinuxHidTransport final : public IHidTransport {
public:
    LinuxHidTransport(int fd, HidDeviceInfo info) : fd_(fd), info_(std::move(info)) {}
    ~LinuxHidTransport() override { close(); }

    bool is_open() const override { return fd_ >= 0; }
    void close() override {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }
    std::string path() const override { return info_.path; }
    uint16_t vid() const override { return info_.vid; }
    uint16_t pid() const override { return info_.pid; }

    bool write_report(const std::array<uint8_t, 64>& payload, std::string& err) override {
        if (fd_ < 0) { err = "HID device closed"; return false; }
        uint8_t buf[65];
        buf[0] = 0x00; // Report ID 0
        std::memcpy(buf + 1, payload.data(), 64);
        ssize_t n = ::write(fd_, buf, sizeof(buf));
        if (n != static_cast<ssize_t>(sizeof(buf))) {
            err = (n < 0)
                ? (std::string("hidraw write failed: ") + std::strerror(errno))
                : ("hidraw short write (" + std::to_string(n) + "/65 bytes)");
            return false;
        }
        return true;
    }

    int read_report(std::array<uint8_t, 64>& out, int timeout_ms, std::string& err) override {
        if (fd_ < 0) { err = "HID device closed"; return -1; }
        struct pollfd pfd{};
        pfd.fd = fd_;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, timeout_ms);
        if (pr == 0) return 0;
        if (pr < 0) {
            if (errno == EINTR) return 0;
            err = std::string("hidraw poll failed: ") + std::strerror(errno);
            return -1;
        }
        uint8_t buf[65]{};
        ssize_t n = ::read(fd_, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) return 0;
            err = std::string("hidraw read failed: ") + std::strerror(errno);
            return -1;
        }
        if (n == 0) {
            err = "hidraw device disconnected (EOF)";
            return -1;
        }
        if (n == 65) {
            std::memcpy(out.data(), buf + 1, 64);
            return 1;
        }
        if (n == 64) {
            std::memcpy(out.data(), buf, 64);
            return 1;
        }
        out.fill(0);
        std::memcpy(out.data(), buf, static_cast<size_t>(n));
        return 1;
    }

private:
    int fd_ = -1;
    HidDeviceInfo info_;
};

std::vector<HidDeviceInfo> enumerate_dynojet_devices() {
    std::vector<HidDeviceInfo> res;
    DIR* dir = ::opendir("/sys/class/hidraw");
    if (!dir) return res;
    while (struct dirent* ent = ::readdir(dir)) {
        std::string name = ent->d_name;
        if (name.rfind("hidraw", 0) != 0) continue;
        std::string uevent_path = "/sys/class/hidraw/" + name + "/device/uevent";
        std::ifstream ifs(uevent_path);
        if (!ifs) continue;
        std::string line, hid_name, hid_uniq;
        uint16_t vid = 0, pid = 0;
        while (std::getline(ifs, line)) {
            if (line.rfind("HID_ID=", 0) == 0) {
                unsigned int bus = 0, v = 0, p = 0;
                if (std::sscanf(line.c_str() + 7, "%x:%x:%x", &bus, &v, &p) == 3) {
                    vid = static_cast<uint16_t>(v);
                    pid = static_cast<uint16_t>(p);
                }
            } else if (line.rfind("HID_NAME=", 0) == 0) {
                hid_name = line.substr(9);
            } else if (line.rfind("HID_UNIQ=", 0) == 0) {
                hid_uniq = line.substr(9);
            }
        }
        if (vid == DYNOJET_VID && is_supported_pid(pid)) {
            HidDeviceInfo info;
            info.path = "/dev/" + name;
            info.vid = vid;
            info.pid = pid;
            info.product_name = hid_name.empty() ? product_name_for_pid(pid) : hid_name;
            info.serial = hid_uniq;
            res.push_back(std::move(info));
        }
    }
    ::closedir(dir);
    return res;
}

std::unique_ptr<IHidTransport> open_hid_device(const HidDeviceInfo& info, std::string& err) {
    int fd = ::open(info.path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        err = "Failed to open " + info.path + ": " + std::strerror(errno) +
              " (install udev/99-dynojet-pc6.rules for non-root access)";
        return nullptr;
    }
    return std::make_unique<LinuxHidTransport>(fd, info);
}

#elif defined(_WIN32)

class WinHidTransport final : public IHidTransport {
public:
    WinHidTransport(HANDLE h, HidDeviceInfo info, size_t in_len, size_t out_len)
        : h_(h), info_(std::move(info)), in_len_(in_len), out_len_(out_len) {
        ev_read_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        ev_write_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    }
    ~WinHidTransport() override {
        close();
        if (ev_read_) CloseHandle(ev_read_);
        if (ev_write_) CloseHandle(ev_write_);
    }

    bool is_open() const override { return h_ != INVALID_HANDLE_VALUE; }
    void close() override {
        if (h_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(h_, nullptr);
            CloseHandle(h_);
            h_ = INVALID_HANDLE_VALUE;
        }
    }
    std::string path() const override { return info_.path; }
    uint16_t vid() const override { return info_.vid; }
    uint16_t pid() const override { return info_.pid; }

    bool write_report(const std::array<uint8_t, 64>& payload, std::string& err) override {
        if (h_ == INVALID_HANDLE_VALUE) { err = "HID device closed"; return false; }
        std::vector<uint8_t> buf(out_len_, 0);
        if (out_len_ >= 65) {
            buf[0] = 0x00;
            std::memcpy(buf.data() + 1, payload.data(), 64);
        } else {
            std::memcpy(buf.data(), payload.data(), std::min<size_t>(64, out_len_));
        }

        ResetEvent(ev_write_);
        OVERLAPPED ov{};
        ov.hEvent = ev_write_;
        DWORD written = 0;
        BOOL ok = WriteFile(h_, buf.data(), static_cast<DWORD>(buf.size()), &written, &ov);
        if (!ok) {
            DWORD gle = GetLastError();
            if (gle != ERROR_IO_PENDING) {
                err = "Windows HID WriteFile failed (" + std::to_string(gle) + ")";
                return false;
            }
            DWORD w = WaitForSingleObject(ev_write_, 1000);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(h_, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(h_, &ov, &dummy, TRUE);
                err = "Windows HID WriteFile timeout";
                return false;
            }
            if (!GetOverlappedResult(h_, &ov, &written, FALSE)) {
                err = "Windows HID WriteFile GetOverlappedResult failed";
                return false;
            }
        }
        if (written != static_cast<DWORD>(buf.size())) {
            err = "Windows HID short write";
            return false;
        }
        return true;
    }

    int read_report(std::array<uint8_t, 64>& out, int timeout_ms, std::string& err) override {
        if (h_ == INVALID_HANDLE_VALUE) { err = "HID device closed"; return -1; }
        std::vector<uint8_t> buf(in_len_, 0);
        ResetEvent(ev_read_);
        OVERLAPPED ov{};
        ov.hEvent = ev_read_;
        DWORD got = 0;
        BOOL ok = ReadFile(h_, buf.data(), static_cast<DWORD>(buf.size()), &got, &ov);
        if (!ok) {
            DWORD gle = GetLastError();
            if (gle != ERROR_IO_PENDING) {
                err = "Windows HID ReadFile failed (" + std::to_string(gle) + ")";
                return -1;
            }
            DWORD w = WaitForSingleObject(ev_read_, static_cast<DWORD>(std::max(1, timeout_ms)));
            if (w == WAIT_TIMEOUT) {
                CancelIoEx(h_, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(h_, &ov, &dummy, TRUE);
                return 0;
            }
            if (w != WAIT_OBJECT_0 || !GetOverlappedResult(h_, &ov, &got, FALSE)) {
                err = "Windows HID ReadFile error";
                return -1;
            }
        }
        if (got == 0) {
            err = "Windows HID device disconnected (EOF)";
            return -1;
        }
        if (got >= 65) std::memcpy(out.data(), buf.data() + 1, 64);
        else if (got == 64) std::memcpy(out.data(), buf.data(), 64);
        else { out.fill(0); std::memcpy(out.data(), buf.data(), got); }
        return 1;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    HANDLE ev_read_ = nullptr;
    HANDLE ev_write_ = nullptr;
    HidDeviceInfo info_;
    size_t in_len_ = 65;
    size_t out_len_ = 65;
};

std::vector<HidDeviceInfo> enumerate_dynojet_devices() {
    std::vector<HidDeviceInfo> res;
    GUID hid_guid;
    HidD_GetHidGuid(&hid_guid);
    HDEVINFO devs = SetupDiGetClassDevsA(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) return res;

    SP_DEVICE_INTERFACE_DATA ifdata{};
    ifdata.cbSize = sizeof(ifdata);
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devs, nullptr, &hid_guid, idx, &ifdata); ++idx) {
        DWORD req_sz = 0;
        SetupDiGetDeviceInterfaceDetailA(devs, &ifdata, nullptr, 0, &req_sz, nullptr);
        if (req_sz == 0) continue;
        std::vector<uint8_t> detail_buf(req_sz);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(detail_buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!SetupDiGetDeviceInterfaceDetailA(devs, &ifdata, detail, req_sz, nullptr, nullptr)) continue;

        HANDLE h = CreateFileA(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (HidD_GetAttributes(h, &attrs) && attrs.VendorID == DYNOJET_VID && is_supported_pid(attrs.ProductID)) {
            HidDeviceInfo info;
            info.path = detail->DevicePath;
            info.vid = attrs.VendorID;
            info.pid = attrs.ProductID;
            info.product_name = product_name_for_pid(attrs.ProductID);
            wchar_t wbuf[128]{};
            if (HidD_GetSerialNumberString(h, wbuf, sizeof(wbuf) - sizeof(wchar_t))) {
                for (int i = 0; i < 127 && wbuf[i]; ++i) {
                    if (wbuf[i] >= 0x20 && wbuf[i] < 0x7F) info.serial.push_back(static_cast<char>(wbuf[i]));
                }
            }
            res.push_back(std::move(info));
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(devs);
    return res;
}

std::unique_ptr<IHidTransport> open_hid_device(const HidDeviceInfo& info, std::string& err) {
    HANDLE h = CreateFileA(info.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "Failed to open Windows HID device (error " + std::to_string(GetLastError()) +
              " — close Dynojet Power Core if it is open)";
        return nullptr;
    }
    if (!HidD_SetNumInputBuffers(h, 512)) {
        HidD_SetNumInputBuffers(h, 200);
    }
    size_t in_len = 65, out_len = 65;
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(h, &preparsed) && preparsed) {
        HIDP_CAPS caps{};
        if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
            if (caps.InputReportByteLength >= 64) in_len = caps.InputReportByteLength;
            if (caps.OutputReportByteLength >= 64) out_len = caps.OutputReportByteLength;
        }
        HidD_FreePreparsedData(preparsed);
    }
    return std::make_unique<WinHidTransport>(h, info, in_len, out_len);
}

#else

std::vector<HidDeviceInfo> enumerate_dynojet_devices() { return {}; }
std::unique_ptr<IHidTransport> open_hid_device(const HidDeviceInfo&, std::string& err) {
    err = "Native HID not implemented on this OS";
    return nullptr;
}

#endif

// ============================================================================
// In-Memory Yamaha FZ6 (PC6-22014) Hardware Simulator
// Speaks the EXACT UsbV3 HID protocol, FRAM & Flash memory map, and live channels!
// ============================================================================
class Fz6Pc6Simulator final : public IHidTransport {
public:
    Fz6Pc6Simulator() : start_time_(std::chrono::steady_clock::now()) {
        flash_.assign(0x80000, 0xFF); // 512 KB LPC23xx Flash (0x00000..0x7FFFF)
        fram_.assign(0x8000, 0x00);

        // 1. Manufacturing @ Flash 0x20000 (24B) & 0x6100 (32B)
        std::memset(&flash_[0x20000], 0, 24);
        wr_le32(&flash_[0x20000], 56);
        std::memcpy(&flash_[0x20004], "PC6-22014", 9);
        wr_le32(&flash_[0x20014], 22014);
        // GUID + Serial @ 0x6100
        std::memset(&flash_[0x6100], 0, 32);
        const uint8_t guid[16] = {0x06,0x22,0x01,0x40,0xFA,0xCE,0x42,0x00,0x99,0x11,0x22,0x33,0x44,0x55,0x66,0x77};
        std::memcpy(&flash_[0x6100], guid, 16);
        std::memcpy(&flash_[0x6110], "FZ6-SIM-0022014", 15);

        // 2. DefaultAddressTable @ Flash 0x5000 (24B)
        constexpr uint32_t kTableListAddr   = 0x80005000u;
        constexpr uint32_t kFramAddrTbl     = 0x80006800u;
        constexpr uint32_t kRWFlashAddrTbl  = 0x00008000u;
        constexpr uint32_t kROFlashAddrTbl  = 0x00007000u;
        wr_le32(&flash_[0x5000], 24);
        wr_le32(&flash_[0x5004], kTableListAddr);
        wr_le32(&flash_[0x5008], 0);
        wr_le32(&flash_[0x500C], kFramAddrTbl);
        wr_le32(&flash_[0x5010], kRWFlashAddrTbl);
        wr_le32(&flash_[0x5014], kROFlashAddrTbl);

        // 3. ROFlashAddressTable @ 0x7000 -> SystemInfo @ 0x7040, EX @ 0x7080
        wr_le32(&flash_[0x7000], 20);
        wr_le32(&flash_[0x7004], 0x7040);
        wr_le32(&flash_[0x7008], 0);
        wr_le32(&flash_[0x700C], 0);
        wr_le32(&flash_[0x7010], 0x7080);

        // SystemInfo @ 0x7040 (23B)
        std::memset(&flash_[0x7040], 0, 23);
        wr_le32(&flash_[0x7040], 23);
        flash_[0x7044] = 4; // 4 channels
        flash_[0x7045] = 4; // 4 cylinders (FZ6 inline-4!)
        flash_[0x7046] = 6; // 6 gears
        flash_[0x7047] = 0; flash_[0x7048] = 1; flash_[0x7049] = 2; flash_[0x704A] = 3;
        flash_[0x704B] = 1; flash_[0x704C] = 1; flash_[0x704D] = 1; flash_[0x704E] = 1;

        // EX config @ 0x7080 (38B): PC6 +-15% fuel, +-8 deg ign
        wr_le32(&flash_[0x7080], 38);
        wr_le32(&flash_[0x7084], 0);      // min TPS = 0.0%
        wr_le32(&flash_[0x7088], 1000);   // max TPS = 100.0%
        wr_le32(&flash_[0x708C], 0);      // min RPM
        wr_le32(&flash_[0x7090], 14500);  // max RPM
        wr_le16(&flash_[0x7094], 0);      // flags
        wr_le32(&flash_[0x7096], 15);     // maxFuelChange = +15%
        wr_le32(&flash_[0x709A], static_cast<uint32_t>(-15));
        wr_le32(&flash_[0x709E], 8);      // maxIgnChange = +8 deg
        wr_le32(&flash_[0x70A2], static_cast<uint32_t>(-8));

        // 4. RWFlashAddressTable @ 0x8000 -> Device @ 0x8040
        std::memset(&flash_[0x8000], 0, 20);
        wr_le32(&flash_[0x8000], 20);
        wr_le32(&flash_[0x8004], 0x8040);
        wr_le32(&flash_[0x8040], 24);
        flash_[0x8044] = 1; // RPM source
        flash_[0x8045] = 1; // default map position
        flash_[0x8046] = 60; // DS threshold
        flash_[0x8047] = 2;  // DS slope
        wr_le32(&flash_[0x8048], 1500); // +15.00%
        wr_le32(&flash_[0x804C], 1500); // -15.00%
        wr_le32(&flash_[0x8050], 800);  // +8.00 deg
        wr_le32(&flash_[0x8054], 800);  // -8.00 deg

        // 5. FRAM Address Table @ 0x80006800 (offset 0x6800)
        wr_le32(&fram_[0x6800], 68);
        wr_le32(&fram_[0x6804], 0x80006900u); // FeatureAddressTable
        wr_le32(&fram_[0x6808], 0x80006A00u); // TPS config

        // FeatureAddressTable @ 0x6900
        wr_le32(&fram_[0x6900], 44);
        wr_le32(&fram_[0x6904], kFeatureAccelPump); // AccelPump enabled by default for FZ6 smooth tip-in
        wr_le32(&fram_[0x690C], 0x80006B00u); // QuickShift
        wr_le32(&fram_[0x691C], 0x80006A80u); // AccelPump
        wr_le32(&fram_[0x6924], 0x80006B80u); // LaunchControl

        // TPS Config @ 0x6A00 (52B): 0.720V closed -> 4.320V WOT (typical Yamaha FZ6)
        wr_le32(&fram_[0x6A00], 52);
        fram_[0x6A04] = 1; // Analog TPS
        fram_[0x6A05] = 0;
        wr_le16(&fram_[0x6A06], 10);
        fram_[0x6A08] = 4;
        wr_le16(&fram_[0x6A09], 50);
        fram_[0x6A0B] = 2;
        wr_le16(&fram_[0x6A0C], 720);   // 0.720 V = 0%
        wr_le16(&fram_[0x6A0E], 4320);  // 4.320 V = 100%
        wr_le16(&fram_[0x6A20], 0);     // 0.0%
        wr_le16(&fram_[0x6A22], 1000);  // 100.0%

        // AccelPump @ 0x6A80 (10B) - FZ6 smooth-throttle baseline (Trigger 50.0, 20 revs, +15% fuel)
        wr_le32(&fram_[0x6A80], 10);
        fram_[0x6A84] = 0;            // AccelPumpMode::Simple
        wr_le16(&fram_[0x6A85], 500); // 50.0 trigger sensitivity
        wr_le16(&fram_[0x6A87], 20);  // 20 engine revolutions
        fram_[0x6A89] = 15;           // +15% fuel enrichment

        // QuickShift @ 0x6B00 (35B)
        wr_le32(&fram_[0x6B00], 35);
        fram_[0x6B04] = 0;
        fram_[0x6B05] = 1;
        fram_[0x6B06] = 0; // Disabled
        wr_le16(&fram_[0x6B07], 4000);
        wr_le16(&fram_[0x6B09], 20);
        const uint32_t kts[5] = {65000, 60000, 55000, 50000, 48000};
        for (int i = 0; i < 5; ++i) wr_le32(&fram_[0x6B0B + i * 4], kts[i]);

        // LaunchControl @ 0x6B80 (33B)
        wr_le32(&fram_[0x6B80], 33);
        wr_le16(&fram_[0x6B84], 6500);
        // ArmSwitchInput (bytes 25..28) & ActivateSwitchInput (bytes 29..32)
        fram_[0x6B80 + 25] = 1; fram_[0x6B80 + 26] = 1; wr_le16(&fram_[0x6B80 + 27], 25);
        fram_[0x6B80 + 29] = 2; fram_[0x6B80 + 30] = 1; wr_le16(&fram_[0x6B80 + 31], 30);

        // 6. Populate initial FZ6 map into FRAM (uses local default.p6m / M410-001.djm if present)!
        PvmFile fz6;
        bool loaded_local = false;
        static const char* kSimMapPaths[] = {
            "default.p6m", "default.djm", "M410-001.p6m", "M410-001.djm", "../M410-001.djm"
        };
        for (const char* p : kSimMapPaths) {
            std::string lerr;
            if (load_pvm_file(p, fz6, lerr) && !fz6.devices.empty()) {
                fz6.devices[0].map_type = 22014;
                loaded_local = true;
                break;
            }
        }
        if (!loaded_local) fz6 = create_fz6_default_map();
        FramMapBlobs blobs;
        std::string err;
        if (build_fram_map_blobs(fz6.devices[0], kTableListAddr, blobs, err)) {
            std::memcpy(&fram_[kTableListAddr - 0x80000000u], blobs.header_and_axes.data(), blobs.header_and_axes.size());
            std::memcpy(&fram_[0], blobs.table_data.data(), blobs.table_data.size());
            std::memcpy(&fram_[0x7800], blobs.notes_data.data(), std::min<size_t>(blobs.notes_data.size(), fram_.size() - 0x7800));
        }
    }

    bool is_open() const override { return open_; }
    void close() override { open_ = false; }
    std::string path() const override { return "sim://fz6-pc6-22014"; }
    uint16_t vid() const override { return DYNOJET_VID; }
    uint16_t pid() const override { return PID_PC6; }
    bool is_simulator() const override { return true; }

    bool write_report(const std::array<uint8_t, 64>& rpt, std::string& err) override {
        if (!open_) { err = "Simulator closed"; return false; }
        std::lock_guard<std::mutex> lk(mu_);
        int32_t route = static_cast<int32_t>(rd_le32(&rpt[0]));
        if (rx_active_ && route == rx_msg_.route) {
            size_t chunk = std::min<size_t>(rx_expected_ - rx_got_, 60);
            std::memcpy(rx_msg_.data.data() + rx_got_, &rpt[4], chunk);
            rx_got_ += chunk;
        } else {
            uint16_t cmd = rd_le16(&rpt[4]);
            uint16_t len = rd_le16(&rpt[6]);
            if (len < 4 || len > 4096) { rx_active_ = false; return true; }
            rx_msg_.route = route;
            rx_msg_.command = cmd;
            rx_expected_ = static_cast<size_t>(len - 4);
            rx_msg_.data.assign(rx_expected_, 0);
            size_t chunk = std::min<size_t>(rx_expected_, 56);
            if (chunk > 0) std::memcpy(rx_msg_.data.data(), &rpt[8], chunk);
            rx_got_ = chunk;
            rx_active_ = true;
        }
        if (rx_active_ && rx_got_ >= rx_expected_) {
            rx_active_ = false;
            handle_command(rx_msg_);
        }
        return true;
    }

    int read_report(std::array<uint8_t, 64>& out, int, std::string& err) override {
        if (!open_) { err = "Simulator closed"; return -1; }
        std::lock_guard<std::mutex> lk(mu_);
        if (out_queue_.empty()) return 0;
        out = out_queue_.front();
        out_queue_.pop_front();
        return 1;
    }

private:
    void enqueue_reply(const UsbV3Message& m) {
        for (const auto& r : UsbV3Session::encode_message(m)) {
            out_queue_.push_back(r);
        }
    }

    void handle_command(const UsbV3Message& req) {
        UsbV3Message rep;
        rep.route = req.route;
        rep.command = req.command;

        if (req.command == static_cast<uint16_t>(BootUsbCommand::RunMain)) {
            boot_mode_ = false; rep.data = {0}; enqueue_reply(rep); return;
        }
        if (req.command == static_cast<uint16_t>(BootUsbCommand::ResetHash)) {
            rep.data = {0}; enqueue_reply(rep); return;
        }
        if (req.command == static_cast<uint16_t>(BootUsbCommand::EraseSector)) {
            if (!boot_mode_ || req.data.size() != 1) { rep.data = {1}; enqueue_reply(rep); return; }
            uint8_t sec = req.data[0];
            const auto& sectors = get_pc6_flash_sectors();
            if (sec < 6 || sec >= sectors.size()) { rep.data = {1}; enqueue_reply(rep); return; }
            const auto& s = sectors[sec];
            if (s.address + s.size <= flash_.size()) {
                std::memset(flash_.data() + s.address, 0xFF, s.size);
                rep.data = {0};
            } else {
                rep.data = {1};
            }
            enqueue_reply(rep); return;
        }
        if (req.command == static_cast<uint16_t>(BootUsbCommand::WriteFlash) ||
            req.command == static_cast<uint16_t>(BootUsbCommand::WriteFlashEncrypted)) {
            if (!boot_mode_ || req.data.size() < 6) { rep.data = {1}; enqueue_reply(rep); return; }
            uint32_t off = rd_le32(&req.data[0]);
            uint16_t len = rd_le16(&req.data[4]);
            if (off < 0x6000u || req.data.size() < 6u + len || static_cast<uint64_t>(off) + len > flash_.size()) {
                rep.data = {1}; enqueue_reply(rep); return;
            }
            std::memcpy(flash_.data() + off, req.data.data() + 6, len);
            rep.data = {0};
            enqueue_reply(rep); return;
        }

        switch (static_cast<MainUsbCommand>(req.command)) {
            case MainUsbCommand::GetBootInfo: {
                rep.data.assign(33, 0);
                uint8_t* b = rep.data.data() + 1;
                wr_le32(b + 0, 61);         // BoardID::PC6
                wr_le32(b + 4, 2);          // HW rev 2
                b[8] = 0; b[9] = 1; b[10] = 2; b[11] = 1; // Bootloader 1.2.1.0
                wr_le32(b + 12, 0x80000);   // Flash 512KB (27 sectors 0x00000..0x7CFFF)
                wr_le32(b + 16, 0x8000);    // FRAM 32KB
                wr_le32(b + 20, 0x5000);    // DefaultAddressTable
                wr_le32(b + 24, 0x28000);   // MainAppStart (Sector 12)
                wr_le32(b + 28, 0x7CFFF);   // MainAppEnd (Sector 26)
                break;
            }
            case MainUsbCommand::GetFirmwareInfo: {
                rep.data.assign(8, 0);
                rep.data[0] = 5; rep.data[1] = 10; rep.data[2] = 1; rep.data[3] = 2; // 2.1.10.5
                wr_le32(&rep.data[4], 3);
                break;
            }
            case MainUsbCommand::ReadFlash: {
                if (req.data.size() < 6) { rep.data = {1}; break; }
                uint32_t off = rd_le32(&req.data[0]);
                uint16_t len = rd_le16(&req.data[4]);
                if (len > 4091 || static_cast<uint64_t>(off) + len > 0x200000ull) { rep.data = {1}; break; }
                rep.data.assign(1 + len, 0xFF);
                rep.data[0] = 0;
                if (off < flash_.size()) {
                    size_t avail = std::min<size_t>(len, flash_.size() - off);
                    std::memcpy(rep.data.data() + 1, flash_.data() + off, avail);
                }
                break;
            }
            case MainUsbCommand::ReadFram: {
                if (req.data.size() < 6) { rep.data = {1}; break; }
                uint32_t off = rd_le32(&req.data[0]);
                uint16_t len = rd_le16(&req.data[4]);
                if (len > 4091 || static_cast<uint64_t>(off) + len > fram_.size()) { rep.data = {1}; break; }
                rep.data.assign(1 + len, 0);
                rep.data[0] = 0;
                std::memcpy(rep.data.data() + 1, fram_.data() + off, len);
                break;
            }
            case MainUsbCommand::WriteFram: {
                if (req.data.size() < 6) { rep.data = {1}; break; }
                uint32_t off = rd_le32(&req.data[0]);
                uint16_t len = rd_le16(&req.data[4]);
                if (req.data.size() < 6u + len || static_cast<uint64_t>(off) + len > fram_.size()) {
                    rep.data = {1}; break;
                }
                std::memcpy(fram_.data() + off, req.data.data() + 6, len);
                rep.data = {0};
                break;
            }
            case MainUsbCommand::RunBoot:
                boot_mode_ = true; rep.data = {0}; break;
            case MainUsbCommand::EnterEditMode:
                edit_mode_ = true; rep.data = {0}; break;
            case MainUsbCommand::ExitEditMode:
                edit_mode_ = false; rep.data = {0}; break;
            case MainUsbCommand::UpdateDevice:
                rep.data.assign(4, 0); break;
            case MainUsbCommand::GetErrorStatus:
                rep.data.assign(44, 0); break;
            case MainUsbCommand::ClearErrors:
                rep.data.assign(4, 0); break;
            case MainUsbCommand::GetChannelStatus: {
                double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time_).count();
                // Simulate realistic FZ6 dyno sweep (2500 -> 13200 RPM, varying throttle)
                double sweep = 0.5 - 0.5 * std::cos(t * 0.55);
                double rpm = 1350.0 + sweep * 11850.0;
                double tps = std::clamp(8.0 + sweep * 92.0 + 6.0 * std::sin(t * 1.9), 0.0, 100.0);
                double tps_v = 0.720 + (tps / 100.0) * (4.320 - 0.720);
                double afr = 13.8 - 0.8 * sweep + 0.25 * std::sin(t * 3.1);
                double duty = 4.0 + sweep * 74.0;
                int gear = std::clamp(1 + static_cast<int>(sweep * 5.0), 1, 6);

                for (uint8_t id : req.data) {
                    uint8_t ct = channel_value_type(id);
                    int prec = channel_value_precision(id);
                    double v = 0.0;
                    switch (id) {
                        case 28: v = rpm; break;
                        case 197: v = tps; break;
                        case 117: v = tps_v; break;
                        case 29: v = rpm * 0.011; break;
                        case 31: v = gear; break;
                        case 27: v = 1; break;
                        case 35: v = duty; break;
                        case 42: v = duty * 1.04; break;
                        case 46: v = 4.0 * sweep; break;
                        case 113: v = 86.5 + 2.0 * std::sin(t * 0.2); break;
                        case 120: v = 14120.0; break; // 14.12V in mV
                        case 224: v = afr; break;
                        case 225: v = afr / 14.7; break;
                        case 124: v = 13.2; break;
                        case 193: v = 18.0 + 8.0 * sweep; break;
                        case 195: v = 0; break;
                        default: v = 0; break;
                    }
                    double scaled = v;
                    for (int i = 0; i < prec; ++i) scaled *= 10.0;
                    int64_t iv = static_cast<int64_t>(std::llround(scaled));
                    uint8_t tmp[4]{};
                    if (ct == 0 || ct == 1) {
                        rep.data.push_back(static_cast<uint8_t>(iv & 0xFF));
                    } else if (ct == 2 || ct == 3) {
                        wr_le16(tmp, static_cast<uint16_t>(iv & 0xFFFF));
                        rep.data.insert(rep.data.end(), tmp, tmp + 2);
                    } else if (ct == 4 || ct == 5) {
                        wr_le32(tmp, static_cast<uint32_t>(iv & 0xFFFFFFFF));
                        rep.data.insert(rep.data.end(), tmp, tmp + 4);
                    }
                }
                break;
            }
            default:
                rep.data = {1};
                break;
        }
        enqueue_reply(rep);
    }

    bool open_ = true;
    bool edit_mode_ = false;
    bool boot_mode_ = false;
    std::vector<uint8_t> flash_;
    std::vector<uint8_t> fram_;
    std::chrono::steady_clock::time_point start_time_;
    std::mutex mu_;
    bool rx_active_ = false;
    UsbV3Message rx_msg_;
    size_t rx_expected_ = 0;
    size_t rx_got_ = 0;
    std::deque<std::array<uint8_t, 64>> out_queue_;
};

std::unique_ptr<IHidTransport> create_fz6_simulator() {
    return std::make_unique<Fz6Pc6Simulator>();
}

} // namespace openpc6
