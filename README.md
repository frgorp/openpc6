# OpenPC6 Studio

> [!WARNING]
> **AI-Generated Software Disclaimer**
>
> This project — including the protocol reverse engineering, C++17 implementation, web UI, tests, and documentation — was generated with the assistance of an AI coding agent. It has been tested against unit tests and a software simulator, **not yet on physical Power Commander hardware**.
>
> Flashing fuel or ignition maps to a motorcycle controller carries risk of engine damage or unsafe operation. Review the code, **always back up your existing map first**, verify reads before attempting any writes, never flash while the engine is running, and use strictly at your own risk. This project is independent and unaffiliated with Dynojet Research, Inc.

A fast, zero-dependency, single-binary open-source alternative to Dynojet Power Core / C3 Tuning for **Power Commander 6** (including Yamaha FZ6 `PC6-22014`) and **Power Commander V**.

Speaks Dynojet's native **USB V3 HID protocol** (`VID 0x10B6`, `PID 0x05F2` / `0x0502`) and reads/writes standard **`.p6m`** and **`.pvm`** map files directly — no Wine, no .NET runtime, no Electron bloat.

## Features

- **Single self-contained binary** (~400 KB Linux, ~3 MB static Windows `.exe`) with both an interactive Studio GUI (served locally to your browser) and a full CLI.
- **Native USB HID**: Linux `/dev/hidraw*` and Windows `hid.dll` + `setupapi.dll` built in.
- **2D Heatmap & Interactive 3D Surface Map Editor**:
  - Drag-select regions, keyboard navigation, direct editing, `+`/`-` nudge, `%` scaling
  - Horizontal, vertical, and **bilinear interpolation** + **3×3 Gaussian smoothing**
  - Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), TSV clipboard copy/paste (Excel & Power Core compatible), CSV export
  - **Map Compare / Diff overlay** against any baseline `.p6m`/`.pvm`
  - Enforces PC6 EX safe bounds (`±15%` fuel, `±8°` ignition) and FRAM `0x80006800` limits before flashing
- **Live Telemetry & Cell Tracing**:
  - Real-time RPM, TPS %, TPS Voltage, Gear, Wideband AFR/Lambda, Injector Duty Cycle, Fuel Adjustment, Engine Temp, Battery Voltage
  - Live engine operating point highlighted directly on both the 2D table and 3D surface
  - Scrolling strip chart + 1-click CSV data logger
- **Device & Feature Configuration**:
  - TPS Calibration (live voltage capture for Closed 0% and WOT 100%)
  - Accelerator Pump, Quick Shifter (per-gear kill times), Launch Control, Clear Errors
- **Built-in FZ6 `PC6-22014` Hardware Simulator** (`--sim` or `[SIM]` in device dropdown) for safe offline testing.
- **USB V3 Wire Trace & Raw Flash/FRAM Hex Inspector**.

## Build

Zero third-party dependencies — only a C++17 compiler (`g++` or `x86_64-w64-mingw32-g++`) and Python 3 (to embed `web/index.html` into the binary).

```bash
# Native Linux single binary -> build/openpc6
make

# Cross-compile static Windows x64 single binary -> build/openpc6.exe
make win64

# Run unit & simulator end-to-end protocol tests
make test
```

## Linux USB Permissions (Non-Root)

```bash
sudo cp udev/99-dynojet-pc6.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## Usage

```bash
# Launch the tuning studio (opens browser at http://127.0.0.1:8765)
./build/openpc6

# Launch pre-connected to the built-in Yamaha FZ6 PC6-22014 simulator
./build/openpc6 --sim

# CLI commands
./build/openpc6 probe
./build/openpc6 info
./build/openpc6 read-map backup_fz6.p6m
./build/openpc6 write-map tuned_fz6.p6m
./build/openpc6 inspect backup_fz6.p6m
./build/openpc6 live
```

## Safety Notice

Always back up your existing map (`openpc6 read-map backup.p6m`) before flashing changes to your motorcycle. Leave **PC6 EX Safe Limits** enabled unless you intentionally know your unit's limits. Never flash while the engine is running.
