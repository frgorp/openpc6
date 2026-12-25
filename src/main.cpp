#include "hid_transport.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "usbv3.hpp"
#include "web_server.hpp"

#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>

using namespace openpc6;

static void print_usage() {
    std::cout <<
R"(OpenPC6 - Open-Source Dynojet Power Commander 6 / V Tuning Studio
Single-binary cross-platform alternative to Dynojet Power Core.

Usage:
  openpc6 [gui] [--port 8765] [--bind 127.0.0.1] [--sim] [--no-browser] [--map file.p6m]
      Launch the interactive tuning studio (default command).

  openpc6 probe
      List connected Dynojet USB HID devices (VID 0x10B6, PC6 PID 0x05F2 / PC5 PID 0x0502).

  openpc6 info [--sim]
      Connect and print Bootloader, Firmware, Part Number, Serial, EX Limits, and Configs.

  openpc6 read-map <out.p6m|.pvm> [--sim]
      Read the live map from the connected Power Commander and save to disk.

  openpc6 write-map <in.p6m|.pvm> [--sim] [--no-limit-clamp]
      Write a .p6m/.pvm map to the connected Power Commander FRAM.

  openpc6 inspect <file.p6m|.pvm>
      Inspect headers, axes, tables, and notes of a local .p6m or .pvm map file.

  openpc6 live [--sim] [--count 20]
      Stream live RPM, TPS, AFR, Gear, Duty Cycle, and Fuel Adjustment in the terminal.
)";
}

static std::unique_ptr<UsbV3Session> connect_cli(bool use_sim) {
    if (use_sim) {
        return std::make_unique<UsbV3Session>(create_fz6_simulator());
    }
    auto devs = enumerate_dynojet_devices();
    if (devs.empty()) {
        std::cerr << "No Dynojet Power Commander HID device found (VID 0x10B6).\n"
                  << "Tip: pass --sim to test with the built-in Yamaha FZ6 PC6-22014 simulator.\n";
        return nullptr;
    }
    std::string err;
    auto tr = open_hid_device(devs[0], err);
    if (!tr) {
        std::cerr << "Error opening device: " << err << "\n";
        return nullptr;
    }
    return std::make_unique<UsbV3Session>(std::move(tr));
}

int main(int argc, char** argv) {
    std::string cmd = "gui";
    int arg_start = 1;
    if (argc >= 2 && argv[1][0] != '-') {
        cmd = argv[1];
        arg_start = 2;
    }

    if (cmd == "help" || cmd == "-h" || cmd == "--help") {
        print_usage();
        return 0;
    }

    if (cmd == "probe") {
        auto devs = enumerate_dynojet_devices();
        if (devs.empty()) {
            std::cout << "No Dynojet Power Commander USB HID devices detected (VID 0x10B6).\n";
            return 0;
        }
        for (const auto& d : devs) {
            std::cout << d.path << "  VID=0x" << std::hex << std::setw(4) << std::setfill('0') << d.vid
                      << " PID=0x" << std::setw(4) << d.pid << std::dec
                      << "  " << d.product_name
                      << (d.serial.empty() ? "" : (" (S/N: " + d.serial + ")")) << "\n";
        }
        return 0;
    }

    if (cmd == "inspect") {
        if (arg_start >= argc) { std::cerr << "Usage: openpc6 inspect <file.p6m|.pvm>\n"; return 1; }
        PvmFile f;
        std::string err;
        if (!load_pvm_file(argv[arg_start], f, err)) {
            std::cerr << "Failed to parse map: " << err << "\n";
            return 1;
        }
        std::cout << "File: " << argv[arg_start] << " (PVM format version " << f.version << ")\n";
        for (size_t di = 0; di < f.devices.size(); ++di) {
            const auto& d = f.devices[di];
            std::cout << "Device #" << di << ": map_type=" << d.map_type
                      << " cyl=" << static_cast<int>(d.system_info.num_cylinders)
                      << " ch=" << static_cast<int>(d.system_info.num_channels)
                      << " gears=" << static_cast<int>(d.system_info.num_gears)
                      << " DS=" << d.ds_threshold << "/" << d.ds_slope << "\n";
            for (const auto& n : d.notes) {
                std::cout << "  Note[pos " << n.position << "]: " << n.text << "\n";
            }
            for (size_t ti = 0; ti < d.tables.size(); ++ti) {
                const auto& t = d.tables[ti];
                std::cout << "  Table[" << ti << "]: " << t.display_name()
                          << " (" << t.nx << "x" << t.ny << ", class=" << static_cast<int>(t.table_class)
                          << ", ch_mask=0x" << std::hex << static_cast<int>(t.device_channels_mask)
                          << ", gear_mask=0x" << static_cast<int>(t.gears_mask) << std::dec << ")\n";
            }
        }
        return 0;
    }

    bool use_sim = false;
    bool clamp_limits = true;
    int live_count = 0;
    ServerOptions sopts;

    std::vector<std::string> positional;
    for (int i = arg_start; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sim") use_sim = true;
        else if (a == "--no-browser") sopts.open_browser = false;
        else if (a == "--no-limit-clamp") clamp_limits = false;
        else if (a == "--port" && i + 1 < argc) sopts.port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (a == "--bind" && i + 1 < argc) sopts.bind_host = argv[++i];
        else if (a == "--map" && i + 1 < argc) sopts.initial_map_file = argv[++i];
        else if (a == "--count" && i + 1 < argc) live_count = std::stoi(argv[++i]);
        else if (a == "-h" || a == "--help") { print_usage(); return 0; }
        else positional.push_back(a);
    }

    if (cmd == "gui") {
        sopts.auto_sim = use_sim;
        return run_studio_server(sopts);
    }

    auto sess = connect_cli(use_sim);
    if (!sess) return 1;
    Pc6Client client(*sess);
    std::string err;

    if (cmd == "info") {
        DeviceSummary s;
        if (!client.read_device_summary(s, err)) { std::cerr << "Error: " << err << "\n"; return 1; }
        std::cout << "Board:         " << s.board_name << " (BoardID=" << s.boot.board_id << ")\n"
                  << "Part Number:   " << s.mfg.part_number << " (MapType=" << s.mfg.map_type << ")\n"
                  << "Serial Number: " << s.mfg.serial_number << "\n"
                  << "Firmware:      " << s.firmware.firmware_version << " (compat=" << s.firmware.software_compatibility << ")\n"
                  << "Bootloader:    " << s.boot.bootloader_version << " (HW rev " << s.boot.hardware_version << ")\n"
                  << "Memory:        Flash=" << s.boot.flash_size << " B, FRAM=" << s.boot.fram_size << " B\n"
                  << "TableListAddr: 0x" << std::hex << s.default_addrs.table_list_addr << std::dec << "\n"
                  << "System:        " << static_cast<int>(s.sys_info.num_cylinders) << " cyl, "
                  << static_cast<int>(s.sys_info.num_channels) << " ch, "
                  << static_cast<int>(s.sys_info.num_gears) << " gears\n";
        if (s.ex_cfg.present) {
            std::cout << "PC6 EX Limits: Fuel [" << s.ex_cfg.min_fuel_change << "%, +" << s.ex_cfg.max_fuel_change
                      << "%], Ign [" << s.ex_cfg.min_ign_change << " deg, +" << s.ex_cfg.max_ign_change << " deg]\n";
        }
        return 0;
    }

    if (cmd == "read-map") {
        if (positional.empty()) { std::cerr << "Usage: openpc6 read-map <out.p6m> [--sim]\n"; return 1; }
        DeviceSummary s;
        PvmFile f;
        if (!client.read_device_summary(s, err) || !client.read_map(s, f, err)) {
            std::cerr << "Read failed: " << err << "\n";
            return 1;
        }
        if (!save_pvm_file(positional[0], f, err)) {
            std::cerr << "Save failed: " << err << "\n";
            return 1;
        }
        std::cout << "Saved " << f.devices[0].tables.size() << " tables to " << positional[0] << "\n";
        return 0;
    }

    if (cmd == "write-map") {
        if (positional.empty()) { std::cerr << "Usage: openpc6 write-map <in.p6m> [--sim]\n"; return 1; }
        PvmFile f;
        if (!load_pvm_file(positional[0], f, err) || f.devices.empty()) {
            std::cerr << "Load failed: " << err << "\n";
            return 1;
        }
        DeviceSummary s;
        if (!client.read_device_summary(s, err)) { std::cerr << "Handshake failed: " << err << "\n"; return 1; }
        if (!client.write_map(s, f.devices[0], clamp_limits, err)) {
            std::cerr << "Write failed: " << err << "\n";
            return 1;
        }
        std::cout << "Successfully wrote " << positional[0] << " to " << s.board_name << "!\n";
        return 0;
    }

    if (cmd == "live") {
        int i = 0;
        while (live_count <= 0 || i < live_count) {
            LiveTelemetry t;
            if (!client.read_live_telemetry(t, err)) {
                std::cerr << "Telemetry error: " << err << "\n";
                return 1;
            }
            std::cout << std::fixed << std::setprecision(1)
                      << "RPM=" << std::setw(6) << t.rpm
                      << "  TPS=" << std::setw(5) << t.tps << "% (" << std::setprecision(3) << t.tps_volts << "V)"
                      << std::setprecision(1)
                      << "  Gear=" << t.gear
                      << "  AFR=" << std::setprecision(2) << t.afr0
                      << "  Duty=" << std::setprecision(1) << t.duty_out << "%"
                      << "  FuelAdj=" << std::showpos << t.fuel_adj << "%" << std::noshowpos
                      << "  Temp=" << t.engine_temp << "C"
                      << "  Bat=" << std::setprecision(2) << t.battery_volts << "V\n";
            ++i;
            if (live_count <= 0 || i < live_count)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return 0;
    }

    std::cerr << "Unknown command: " << cmd << "\n";
    print_usage();
    return 1;
}
