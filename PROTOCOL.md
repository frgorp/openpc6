# Dynojet Power Commander 6 / V Wire Protocol & File Format

Documented via static analysis of Dynojet Power Core (`DJ.Devices.PC5.dll`, `DJ.Devices.dll`, `DJ.Maps.dll`).

## 1. USB HID Transport (`UsbV3`)

- **Vendor ID (`DYNOJET_VID`)**: `0x10B6`
- **Product IDs**:
  - `0x05F2` — Power Commander 6 (`BoardID = 61 / 0x3D`)
  - `0x0502` — Power Commander V (`BoardID = 1`)
  - `0x05F6` — DFC 6 (`BoardID = 66 / 0x42`)
  - `0x0503` — Bootloader
  - `0x0504` — SFM, `0x0505` — IM5, `0x0506` — DFC 5
- **HID Report Size**: 64-byte payload (Windows `ReadFile`/`WriteFile` uses 65 bytes with Report ID `0x00` in byte 0; Linux `hidraw` `write()` expects leading `0x00` + 64 bytes, `read()` returns 64 bytes).

### UsbV3 Framing (64-byte payloads, Little-Endian)

First report:
```
Offset  Size  Field
0       4     Route     (int32 transaction ID echoed in response)
4       2     Command   (uint16 opcode)
6       2     Length    (uint16 = 4 + Data.Length; valid range 4..4096)
8       <=56  Data[0..min(len,56)]
```

Continuation reports (when `Data.Length > 56`):
```
Offset  Size  Field
0       4     Route     (same int32)
4       <=60  Data[next..min(rem,60)]
```

## 2. Main Application Commands (`MainUsbCommand`)

| Opcode   | Name               | Request Payload                       | Response Payload |
|----------|--------------------|---------------------------------------|------------------|
| `0x0003` | `ReadFram`         | `u32 offset`, `u16 len` (max 496B*)   | `u8 status (0=ACK)`, `u8 data[len]` |
| `0x0004` | `WriteFram`        | `u32 offset`, `u16 len` (max 475B), `data` | `u8 status (0=ACK)` |
| `0x0005` | `GetChannelStatus` | `u8 channel_ids[]`                    | Packed LE values scaled by `10^-prec` |
| `0x0006` | `ReadFlash`        | `u32 addr`, `u16 len` (max 496B*)     | `u8 status (0=ACK)`, `u8 data[len]` |
| `0x00E8` | `GetErrorStatus`   | empty                                 | Error status bytes |
| `0x00EA` | `GetBootInfo`      | empty                                 | `u8 status`, 32-byte `SystemBootInfo` |
| `0x00EB` | `GetFirmwareInfo`  | empty                                 | `u8 rev, build, min, maj`, `i32 compat` |
| `0x5000` | `UpdateDevice`     | empty                                 | `i32 status (0=ACK)` |
| `0x5001` | `ClearErrors`      | empty                                 | `u8 status (0=ACK)` |
| `0x5002` | `EnterEditMode`    | empty                                 | `u8 status (0=ACK)` |
| `0x5003` | `ExitEditMode`     | empty                                 | `u8 status (0=ACK)` |

*\*If remaining read bytes equals 497, read 495 first so the final transfer is 2 bytes.*

## 3. Address Map (Flash & FRAM)

- **Flash**: `0x00000000` – `0x001FFFFF`
  - `0x00005000` (24B): `DefaultAddressTable` (`Size`, `TableListAddress`, `ExemptTableListAddress`, `FramAddressTable`, `RWFlashAddressTable`, `ROFlashAddressTable`)
  - `0x00006100` (32B): Device `GUID` (16B) + `SerialNumber` (16B ASCII)
  - `0x00020000` (24B): `Size` (4B) + `PartNumber` (16B ASCII, e.g. `PC6-22014`) + `MapType` (`i32`)
  - `ROFlashAddressTable` -> `SystemInfo` (23B), `EX` limits (38B: min/max TPS, RPM, fuel/ignition bounds)
  - `RWFlashAddressTable` -> `Device` (24B: `DualSlopeThreshold`, `DualSlopeStepSize`, max fuel/ignition bounds)
- **FRAM**: `0x80000000` – `0x80007FFF` (wire offset = `addr - 0x80000000`)
  - `0x80000000` .. `< TableListAddress`: Table cell data arrays
  - `TableListAddress`: `[numHeaders:u32][headersAddr:u32][N * 16B PvmTableHeader][PvmAxis...]` (must stay `< 0x80006800`)
  - `0x80006800` – `0x800073FF`: `FramAddressTable` -> `FeatureAddressTable`, `TPS`, `AccelPump`, `QuickShift`, `LaunchControl`, etc.
  - `0x80007800`: Map notes (256 bytes UTF-8 NUL-terminated per map position)

### Safe Map Write Sequence (`MapWriter::Write`)
1. Verify table data and headers/axes do not collide and end `< 0x80006800`.
2. Send `EnterEditMode` (`0x5002`).
3. `WriteFram` headers+axes at `TableListAddress`, cell data at `0x80000000`, notes at `0x80007800`.
4. Send `ExitEditMode` (`0x5003`).

## 4. `.p6m` & `.pvm` File Format

- **Version 2 (`.pvm`) & Version 5 (`.p6m`)**: Single-device binary map
  - 48-byte file header: `i32 version`, `i32 mapType`, `i32 tableListOff (48)`, `i32 notesLen (256)`, `i32 notesOff`, `PvmSystemInfo (11B)`, `PvmWidebandInfo (15B)`, `2B pad`.
  - Followed by `TableHeaderList (8B)` -> `N * 16B PvmTableHeader` -> `PvmAxis[]` -> `PvmTable[]` -> `256B Notes`.
- **Version 3 (`.pvm`) & Version 4 (`.p6m`)**: Multi-device binary map
  - 20-byte header: `i32 version`, `u8 sfmMode[8]`, `i32 numDevices`, `i32 deviceHeadersOff (20)`.
  - Followed by `numDevices * 44B PvmDeviceHeader` + per-device sections.
- **Dual-Slope Fuel Encoding (`DS8`)**:
  - Decode: `v = byte - 100`; if `v > DSThreshold` (default 60), `v = DSThreshold + (v - DSThreshold) * DSSlope` (default 2).
  - Encode: inverse clamped to `[0, 255]`.
