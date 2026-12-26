# OpenPC6 Studio

> [!WARNING]
> **AI-Generated Software & Hardware Status Disclaimer**
>
> This project — including the protocol reverse engineering, C++17 implementation, FLTK 1.4 GUI, tests, and documentation — was generated with the assistance of an AI coding agent.
>
> **Hardware testing status:** This software has **only been tested on a 2004 Yamaha FZ6 (`PC6-22014B`)** and **still has a bunch of rough edges** (including platform quirks, Windows Defender false positives on unsigned MinGW builds, and untested device variants/features).
>
> **Map writing note:** Writing full maps directly from OpenPC6 is **still somewhat buggy**. Users are currently **recommended to flash their base map using official Dynojet Power Core first**, and then use OpenPC6 Studio to inspect/tweak tables (or use **`Export .p6m...`** to flash via Power Core).
>
> Flashing fuel or ignition maps to a motorcycle controller carries risk of engine damage or unsafe operation. Review the code, **always back up your existing map first**, verify reads before attempting any writes, never flash while the engine is running, and use strictly at your own risk. This project is independent and unaffiliated with Dynojet Research, Inc.

A fast, lightweight, single-binary **native FLTK 1.4** open-source alternative to Dynojet Power Core / C3 Tuning for **Power Commander 6** (including Yamaha FZ6 `PC6-22014`) and **Power Commander V**.

Speaks Dynojet's native **USB V3 HID protocol** (`VID 0x10B6`, `PID 0x05F2` / `0x0502`) and reads/writes **`.p6m`**, **`.pvm`**, and imports legacy Power Commander III **`.djm`** map files directly — **no browser, no Electron, no .NET runtime, no Wine**.

## Screenshots

### 2D Fuel/Ignition Heatmap & Interactive 3D Surface Plot (with Live Engine Trace)
![Map Editor and 3D Surface](docs/screenshots/01_map_editor.png)

### Live Telemetry Gauges & Multi-Channel Strip Chart
![Live Telemetry](docs/screenshots/02_live_telemetry.png)

### Hardware Info, TPS Calibration & Feature Configuration
![Device and Features](docs/screenshots/03_device_features.png)

### USB V3 HID Wire Trace & Raw Flash/FRAM Hex Inspector
![Wire Trace and Memory Inspector](docs/screenshots/04_wire_memory.png)

### Read-Only Wireshark-Style Firmware Inspector
![Firmware Inspector](docs/screenshots/05_firmware_inspector.png)

## Features

- **Native FLTK 1.4 single binary** (~1.4 MB Linux X11, ~2.1 MB static Windows x64 `.exe` using only built-in Windows OS DLLs) with both the desktop GUI and a full CLI.
- **Native USB HID**: Linux `/dev/hidraw*` and Windows `hid.dll` + `setupapi.dll` built in.
- **2D Heatmap & Interactive 3D Surface Map Editor**:
  - Drag-select regions, keyboard navigation, direct inline cell editing, `-1`/`+1` nudge, `-5%`/`+5%` scaling
  - Horizontal, vertical, and **bilinear interpolation** + **3×3 Gaussian smoothing**
  - **Full Table Access & Combined View**: Lets you see **all the tables in a map, even the hidden ones**, and toggle **`Total (Base+User)`** on the 2D heatmap and 3D surface plot (note: final fueling is the multiplicative product of the applicable fuel tables for certain gears; ignition timing is additive)
  - **Non-destructive Batch Import**: `Import...` / `Open...` / `Base Map` let you preview tables and bilinearly resample `.p6m`/`.pvm`/`.djm`/`.csv` tables across **all matching gear tables (`G1..G6`) at once**, with an optional net-of-base-table mode
  - **Power Core `.p6m` Export**: `Export .p6m...` writes a byte-compatible PC6 v5 `.p6m` file (with optional `±15% / ±8°` EX clamping prompt) so you can edit/convert maps in OpenPC6 Studio and flash them using official Dynojet Power Core if preferred
  - Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), TSV clipboard copy/paste (Excel & Power Core compatible), CSV export
  - **Map Compare / Diff overlay** against any baseline `.p6m`/`.pvm`
  - Pure vector interactive 3D surface plot (drag to orbit, wheel to zoom, double-click to reset) — zero OpenGL dependency
  - Supports full DS8 fuel range (`-100%` to `+250%`) and ignition (`-25°` to `+25°`) by default, with an optional **Clamp EX (`±15%` / `±8°`)** toggle and automatic FRAM `0x80006800` bounds checking before flashing
- **Live Telemetry & Cell Tracing**:
  - Real-time RPM, TPS %, TPS Voltage, Fuel Adjustment, Wideband AFR/Lambda, Injector Duty Cycle, Gear, Engine Temp, Battery Voltage
  - Live operating point highlighted directly on both the 2D heatmap table and 3D surface plot
  - 24-second multi-channel strip chart + 1-click CSV data logger
- **Device & Feature Configuration**:
  - TPS Calibration (live voltage readout + 1-click Closed 0% and WOT 100% capture)
  - Accelerator Pump (with 1-click **FZ6 Smooth Preset**), Quick Shifter (per-gear kill times), Launch Control, Clear Errors
  - **Flash Dump & Custom Firmware Flashing**: Read-only full Flash backup (`.bin`) and Bootloader (`PID 0x0503`) custom firmware programming (`.bin` / Motorola S-Record `.s19`/`.rec`), with strict `< 0x6000` bootloader sector protection and read-modify-write preservation of RW/manufacturing Flash sectors.
- **Built-in Yamaha FZ6 `PC6-22014` Hardware Simulator** (`--sim` or `[SIM]` in the device dropdown) for safe offline testing.
- **USB V3 Wire Trace & Raw Flash/FRAM Hex Inspector** (see [PROTOCOL.md](PROTOCOL.md)).
- **Read-Only Wireshark-Style Firmware Inspector**: Load any dumped `.bin` Flash backup (or read live Flash over USB) to browse a clickable structure/field tree alongside a color-coded, scroll-synced Hex + ASCII dump with bidirectional click-to-highlight for `DefaultAddressTable`, `Manufacturing`, `ROFlash` (`SystemInfo`, `EX` limits), `RWFlash` (`Device Config`), Bootloader, and Main Application regions.

## Build

Requires a C++17 compiler (`g++` or `x86_64-w64-mingw32-g++`), `cmake`, and `libx11-dev` on Linux. FLTK 1.4.5 is fetched and statically linked automatically.

```bash
# Native Linux single binary -> build/openpc6
make

# Cross-compile static Windows x64 single binary -> build/openpc6.exe
make win64

# Run unit & simulator end-to-end protocol tests
make test
```

Or build directly with CMake (uses `FetchContent` for FLTK `release-1.4.5`):

```bash
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake -j
ctest --test-dir build/cmake --output-on-failure
```

## Linux USB Permissions (Non-Root)

```bash
sudo cp udev/99-dynojet-pc6.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## Usage

```bash
# Launch the native FLTK 1.4 tuning studio
./build/openpc6

# Launch pre-connected to the built-in Yamaha FZ6 PC6-22014 simulator
./build/openpc6 --sim

# Open directly to a specific tab (map, telemetry, device, debug, firmware)
./build/openpc6 --sim --tab telemetry

# CLI commands (headless)
./build/openpc6 probe
./build/openpc6 info
./build/openpc6 read-map backup_fz6.p6m
./build/openpc6 write-map tuned_fz6.p6m
./build/openpc6 inspect M410-001.djm
./build/openpc6 convert M410-001.djm fz6_converted.p6m
./build/openpc6 base-map fz6_base.p6m
./build/openpc6 dump-flash pc6_flash_backup.bin
./build/openpc6 flash-firmware custom_fw.s19
./build/openpc6 live

# Tip: place any local default.p6m or default.djm next to openpc6 to auto-load it on startup.
```

## Safety Notice

Always back up your existing map (`openpc6 read-map backup.p6m`) before flashing changes to your motorcycle. Note that while OpenPC6 lets you edit the full DS8 fuel (`-100%` to `+250%`) and ignition (`-25°` to `+25°`) ranges (with an optional **Clamp EX** checkbox), EPA/EX Power Commander 6 firmware may still enforce `±15%` fuel / `±8°` ignition limits internally on the hardware. Never flash while the engine is running.
