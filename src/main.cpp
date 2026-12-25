#include "gui_app.hpp"
#include "hid_transport.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "usbv3.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static void attach_parent_console_if_needed() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
    }
}
#endif

using namespace openpc6;

static void print_usage() {
    std::cout <<
R"(OpenPC6 Studio - Open-Source Dynojet Power Commander 6 / V Tuning Suite (FLTK 1.4)
Single-binary native desktop alternative to Dynojet Power Core (no browser required).

Usage:
  openpc6 [gui] [--sim] [--map file.p6m] [--tab map|telemetry|device|debug]
      Launch the native FLTK 1.4 tuning studio (default command).

  openpc6 probe
      List connected Dynojet USB HID devices (VID 0x10B6, PC6 PID 0x05F2 / PC5 PID 0x0502).

  openpc6 info [--sim]
      Connect and print Bootloader, Firmware, Part Number, Serial, EX Limits, and Configs.

  openpc6 read-map <out.p6m|.pvm> [--sim]
      Read the live map from the connected Power Commander and save to disk.

  openpc6 write-map <in.p6m|.pvm|.djm> [--sim] [--ex-limits]
      Write a .p6m/.pvm/.djm map to the connected Power Commander FRAM (pass --ex-limits to clamp to +-15% / +-8 deg).

  openpc6 inspect <file.p6m|.pvm|.djm>
      Inspect headers, axes, tables, and notes of a local .p6m, .pvm, or PCIII .djm map file.

  openpc6 convert <in.djm|.pvm|.p6m> <out.p6m|.pvm>
      Convert any PCIII .djm or PCV .pvm map file into a PC6 .p6m (or .pvm) file.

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
#ifdef _WIN32
        attach_parent_console_if_needed();
#endif
        print_usage();
        return 0;
    }

    if (cmd == "probe" || cmd == "inspect" || cmd == "convert" || cmd == "info" ||
        cmd == "read-map" || cmd == "write-map" || cmd == "live") {
#ifdef _WIN32
        attach_parent_console_if_needed();
#endif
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

    if (cmd == "convert") {
        if (arg_start + 1 >= argc) { std::cerr << "Usage: openpc6 convert <in.djm|.pvm|.p6m> <out.p6m|.pvm>\n"; return 1; }
        PvmFile f;
        std::string err;
        if (!load_pvm_file(argv[arg_start], f, err) || f.devices.empty()) {
            std::cerr << "Failed to load " << argv[arg_start] << ": " << err << "\n";
            return 1;
        }
        if (!save_pvm_file(argv[arg_start + 1], f, err)) {
            std::cerr << "Failed to save " << argv[arg_start + 1] << ": " << err << "\n";
            return 1;
        }
        std::cout << "Converted " << argv[arg_start] << " (" << f.devices[0].tables.size()
                  << " tables) -> " << argv[arg_start + 1] << "\n";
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
            std::cout << "  Device #" << di << ": MapType=" << d.map_type
                      << " Cylinders=" << int(d.system_info.num_cylinders)
                      << " Channels=" << int(d.system_info.num_channels)
                      << " Gears=" << int(d.system_info.num_gears)
                      << " Locked=" << (d.map_locked ? "yes" : "no") << "\n";
            for (size_t ti = 0; ti < d.tables.size(); ++ti) {
                const auto& t = d.tables[ti];
                std::cout << "    Table " << ti << ": " << t.display_name()
                          << " (" << t.ny << "x" << t.nx << ")\n";
            }
            for (const auto& n : d.notes) {
                if (!n.text.empty()) std::cout << "    Notes [Pos " << n.position << "]: " << n.text << "\n";
            }
        }
        return 0;
    }

    if (cmd == "info" || cmd == "read-map" || cmd == "write-map" || cmd == "live") {
        bool use_sim = false;
        bool enforce_limits = false;
        int live_count = 20;
        std::string file_arg;
        for (int i = arg_start; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--sim") use_sim = true;
            else if (a == "--ex-limits") enforce_limits = true;
            else if (a == "--no-limit-clamp") enforce_limits = false;
            else if (a == "--count" && i + 1 < argc) live_count = std::stoi(argv[++i]);
            else if (file_arg.empty() && a[0] != '-') file_arg = a;
        }

        auto session = connect_cli(use_sim);
        if (!session) return 1;
        Pc6Client client(*session);

        DeviceSummary sum;
        std::string err;
        if (!client.read_device_summary(sum, err)) {
            std::cerr << "Failed to query device: " << err << "\n";
            return 1;
        }

        if (cmd == "info") {
            std::cout << "Device:      " << sum.board_name << " (BoardID=" << sum.boot.board_id
                      << ", HW v" << sum.boot.hardware_version << ")\n"
                      << "Part Number: " << sum.mfg.part_number << " (MapType=" << sum.mfg.map_type << ")\n"
                      << "Serial:      " << sum.mfg.serial_number << "\n"
                      << "GUID:        " << sum.mfg.guid_hex << "\n"
                      << "Bootloader:  " << sum.boot.bootloader_version
                      << " | Firmware: " << sum.firmware.firmware_version << "\n"
                      << "Flash/FRAM:  " << (sum.boot.flash_size / 1024) << " KB / "
                      << (sum.boot.fram_size / 1024) << " KB\n"
                      << "EX Limits:   Fuel [" << sum.dev_cfg.max_fuel_enleanment << "%, +"
                      << sum.dev_cfg.max_fuel_enrichment << "%] | Ign ["
                      << sum.dev_cfg.max_ign_retard << ", +" << sum.dev_cfg.max_ign_advance << " deg]\n";
            return 0;
        }

        if (cmd == "read-map") {
            if (file_arg.empty()) { std::cerr << "Usage: openpc6 read-map <out.p6m|.pvm> [--sim]\n"; return 1; }
            PvmFile f;
            if (!client.read_map(sum, f, err)) {
                std::cerr << "Read map failed: " << err << "\n";
                return 1;
            }
            if (!save_pvm_file(file_arg, f, err)) {
                std::cerr << "Save failed: " << err << "\n";
                return 1;
            }
            std::cout << "Saved live map (" << f.devices[0].tables.size() << " tables) to " << file_arg << "\n";
            return 0;
        }

        if (cmd == "write-map") {
            if (file_arg.empty()) { std::cerr << "Usage: openpc6 write-map <in.p6m|.pvm> [--sim]\n"; return 1; }
            PvmFile f;
            if (!load_pvm_file(file_arg, f, err) || f.devices.empty()) {
                std::cerr << "Load failed: " << err << "\n";
                return 1;
            }
            if (!client.write_map(sum, f.devices[0], enforce_limits, err)) {
                std::cerr << "Write map failed: " << err << "\n";
                return 1;
            }
            std::cout << "Flashed " << file_arg << " to " << sum.mfg.part_number << " successfully.\n";
            return 0;
        }

        if (cmd == "live") {
            for (int i = 0; i < live_count; ++i) {
                LiveTelemetry t;
                if (!client.read_live_telemetry(t, err)) {
                    std::cerr << "Telemetry read error: " << err << "\n";
                    return 1;
                }
                std::cout << std::fixed << std::setprecision(1)
                          << "RPM=" << std::setw(6) << t.rpm
                          << "  TPS=" << std::setw(5) << t.tps << "% (" << std::setprecision(2) << t.tps_volts << "V)"
                          << std::setprecision(1)
                          << "  Fuel=" << std::showpos << std::setw(5) << t.fuel_adj << "%" << std::noshowpos
                          << "  AFR=" << std::setprecision(2) << t.afr0
                          << std::setprecision(1)
                          << "  Duty=" << t.duty_out << "%"
                          << "  Gear=" << t.gear << "\n";
                if (i + 1 < live_count) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            return 0;
        }
    }

    // Default: launch native FLTK 1.4 GUI
    GuiLaunchOptions opts;
    for (int i = arg_start; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sim") opts.auto_sim = true;
        else if (a == "--map" && i + 1 < argc) opts.initial_map_path = argv[++i];
        else if (a == "--tab" && i + 1 < argc) {
            std::string t = argv[++i];
            if (t == "map" || t == "0") opts.initial_tab = 0;
            else if (t == "telemetry" || t == "1") opts.initial_tab = 1;
            else if (t == "device" || t == "2") opts.initial_tab = 2;
            else if (t == "debug" || t == "3") opts.initial_tab = 3;
        }
    }

    return run_fltk_studio(opts);
}
