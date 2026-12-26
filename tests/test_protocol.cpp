#include "hid_transport.hpp"
#include "pc6_protocol.hpp"
#include "pvm_format.hpp"
#include "usbv3.hpp"

#include <cassert>
#include <cmath>
#include <iostream>

using namespace openpc6;

static void test_usbv3_framing() {
    UsbV3Message m;
    m.route = 0x12345678;
    m.command = 0x0004;
    m.data.resize(200);
    for (size_t i = 0; i < m.data.size(); ++i) m.data[i] = static_cast<uint8_t>(i & 0xFF);

    auto reports = UsbV3Session::encode_message(m);
    // 56 + 60 + 60 + 24 = 200 -> 4 reports
    assert(reports.size() == 4);
    assert(reports[0][0] == 0x78 && reports[0][3] == 0x12);
    assert(reports[0][4] == 0x04 && reports[0][5] == 0x00);
    // length = 4 + 200 = 204 = 0x00CC
    assert(reports[0][6] == 0xCC && reports[0][7] == 0x00);
    assert(reports[0][8] == 0x00 && reports[0][63] == 55);
    assert(reports[1][4] == 56 && reports[1][63] == 115);
    assert(reports[2][4] == 116 && reports[2][63] == 175);
    assert(reports[3][4] == 176 && reports[3][27] == 199);

    // Reject oversized UsbV3 payload (> 4092 bytes)
    UsbV3Message oversized;
    oversized.data.assign(4093, 0xAA);
    assert(UsbV3Session::encode_message(oversized).empty());
    std::cout << "[PASS] test_usbv3_framing\n";
}

static void test_ds8_codec() {
    for (int v = -100; v <= 60; ++v) {
        uint8_t b = encode_ds8(static_cast<float>(v), 0, 60, 2);
        float back = decode_ds8(b, 0, 60, 2);
        assert(std::fabs(back - static_cast<float>(v)) < 0.01f);
    }
    // Dual-slope above 60 (step size 2)
    for (int v = 62; v <= 200; v += 2) {
        uint8_t b = encode_ds8(static_cast<float>(v), 0, 60, 2);
        float back = decode_ds8(b, 0, 60, 2);
        assert(std::fabs(back - static_cast<float>(v)) < 0.01f);
    }
    std::cout << "[PASS] test_ds8_codec\n";
}

static void test_p6m_pvm_roundtrip() {
    PvmFile orig = create_fz6_default_map();

    // Test v5 (.p6m) round-trip
    auto bytes5 = serialize_pvm_bytes(orig, true);
    PvmFile parsed5;
    std::string err;
    assert(parse_pvm_bytes(bytes5, parsed5, err));
    assert(parsed5.version == 5);
    assert(parsed5.devices.size() == 1);
    assert(parsed5.devices[0].map_type == 22014);
    assert(parsed5.devices[0].tables.size() == orig.devices[0].tables.size());
    assert(parsed5.devices[0].tables[0].values == orig.devices[0].tables[0].values);
    assert(parsed5.devices[0].tables[1].values == orig.devices[0].tables[1].values);
    assert(!parsed5.devices[0].notes.empty() && parsed5.devices[0].notes[0].text == orig.devices[0].notes[0].text);

    // Test v2 (.pvm) round-trip
    auto bytes2 = serialize_pvm_bytes(orig, false);
    PvmFile parsed2;
    assert(parse_pvm_bytes(bytes2, parsed2, err));
    assert(parsed2.version == 2);
    assert(parsed2.devices[0].tables[0].values == orig.devices[0].tables[0].values);

    // Test CSV export/import round-trip
    std::string csv = export_table_csv(parsed5.devices[0], 0);
    PvmDeviceMap copy_dev = parsed5.devices[0];
    std::fill(copy_dev.tables[0].values.begin(), copy_dev.tables[0].values.end(), -99.0f);
    assert(import_table_csv(copy_dev, 0, csv, err));
    assert(copy_dev.tables[0].values == parsed5.devices[0].tables[0].values);

    // Test multi-position FRAM notes layout
    PvmDeviceMap multi_note_dev = parsed5.devices[0];
    multi_note_dev.notes = {{1, "Slot 1 Street"}, {2, "Slot 2 Track"}};
    FramMapBlobs blobs;
    assert(build_fram_map_blobs(multi_note_dev, 0x80005000u, blobs, err));
    assert(blobs.notes_data.size() == 512);
    assert(std::string(reinterpret_cast<const char*>(blobs.notes_data.data())) == "Slot 1 Street");
    assert(std::string(reinterpret_cast<const char*>(blobs.notes_data.data() + 256)) == "Slot 2 Track");

    // Test negative headers_off rejection (no OOB wraparound)
    std::vector<uint8_t> bad(64, 0);
    bad[0] = 5; // v5
    bad[8] = 48; // table_list_off = 48
    bad[48] = 1; // num_headers = 1
    bad[52] = 0xF0; bad[53] = 0xFF; bad[54] = 0xFF; bad[55] = 0xFF; // headers_off = -16
    PvmFile bad_out;
    assert(!parse_pvm_bytes(bad, bad_out, err));

    // Test synthetic PCIII USB .djm (v202) import
    {
        std::vector<uint8_t> djm;
        auto push16 = [&](int16_t v) { djm.push_back(v & 0xFF); djm.push_back((v >> 8) & 0xFF); };
        auto push32 = [&](int32_t v) { for (int i = 0; i < 4; ++i) djm.push_back((v >> (i * 8)) & 0xFF); };
        push32(202); // version
        push32(157); // map_type
        push16(1);   // table_count
        push16(2);   // col_count (TPS)
        push16(8);   // notes_sz
        push16(0);   // mode = Basic
        for (int i = 0; i < 8; ++i) djm.push_back(i == 1 ? 4 : 0); // cyls
        push16(250); // rpm_res
        push16(0);   // pad -> 28B header
        const char* note = "TestDJM";
        for (int i = 0; i < 8; ++i) djm.push_back(static_cast<uint8_t>(note[i]));
        push32(0); push32(100); // TPS: 0%, 100%
        djm.push_back(1); djm.push_back(0); push16(2); // Fuel, idx 0, 2 RPM rows
        for (int i = 0; i < 16; ++i) djm.push_back(0); // reserved
        push32(2000); push32(4000); // RPMs
        // Column-major: col 0 (r0=5, r1=10), col 1 (r0=20, r1=32)
        push32(5); push32(10); push32(20); push32(32);

        PvmFile djm_out;
        assert(parse_pvm_bytes(djm, djm_out, err));
        assert(djm_out.devices.size() == 1 && djm_out.devices[0].tables.size() == 1);
        const auto& t = djm_out.devices[0].tables[0];
        assert(t.nx == 2 && t.ny == 2);
        assert(t.values[0] == 5.0f && t.values[1] == 20.0f && t.values[2] == 10.0f && t.values[3] == 32.0f);
        assert(djm_out.devices[0].notes[0].text == "TestDJM");
    }

    std::cout << "[PASS] test_p6m_pvm_roundtrip\n";
}

static void test_simulator_end_to_end() {
    UsbV3Session sess(create_fz6_simulator());
    Pc6Client client(sess);
    std::string err;

    DeviceSummary sum;
    assert(client.read_device_summary(sum, err));
    assert(sum.boot.board_id == 61); // BoardID::PC6
    assert(sum.mfg.part_number == "PC6-22014");
    assert(sum.mfg.map_type == 22014);
    assert(sum.ex_cfg.present);
    assert(sum.ex_cfg.max_fuel_change == 1500 && sum.ex_cfg.min_fuel_change == -1500);
    assert(std::fabs(sum.ex_cfg.max_fuel_pct() - 15.0f) < 0.01f && std::fabs(sum.ex_cfg.min_fuel_pct() - (-15.0f)) < 0.01f);
    assert(std::fabs(sum.ex_cfg.max_ign_deg() - 8.0f) < 0.01f && std::fabs(sum.ex_cfg.min_ign_deg() - (-8.0f)) < 0.01f);
    assert(std::fabs(sum.dev_cfg.max_fuel_enrichment - 250.0f) < 0.01f && std::fabs(sum.dev_cfg.max_fuel_enleanment - (-100.0f)) < 0.01f);

    // Read live map from FRAM
    PvmFile map;
    assert(client.read_map(sum, map, err));
    assert(map.devices.size() == 1);
    assert(map.devices[0].tables.size() >= 2);

    // Edit fuel cell (0, 0) to +25 (should clamp to +15 with enforce_pc6_limits=true)
    // Edit fuel cell (1, 1) to -7
    map.devices[0].tables[0].values[0] = 25.0f;
    map.devices[0].tables[0].values[1 * map.devices[0].tables[0].nx + 1] = -7.0f;
    map.devices[0].notes[0].text = "FZ6 Custom Dyno Run #4";
    assert(client.write_map(sum, map.devices[0], true, err));

    // Re-read from FRAM and verify exact persistence & clamp
    PvmFile map2;
    assert(client.read_map(sum, map2, err));
    assert(std::fabs(map2.devices[0].tables[0].values[0] - 15.0f) < 0.01f);
    assert(std::fabs(map2.devices[0].tables[0].values[1 * map2.devices[0].tables[0].nx + 1] - (-7.0f)) < 0.01f);
    assert(map2.devices[0].notes[0].text == "FZ6 Custom Dyno Run #4");

    // Live telemetry
    LiveTelemetry t;
    assert(client.read_live_telemetry(t, err));
    assert(t.rpm >= 1000.0f && t.rpm <= 15000.0f);
    assert(t.tps >= 0.0f && t.tps <= 100.0f);
    assert(t.battery_volts > 10.0f && t.battery_volts < 16.0f);

    // Error status (44B) & ClearErrors (4B) contracts
    std::vector<uint8_t> errs;
    assert(client.get_error_status(errs, err));
    assert(errs.size() == 44);
    assert(client.clear_errors(err));

    // Config writes (TPS, AccelPump, QuickShift, LaunchControl, FeatureFlags)
    TpsConfig tps = sum.tps_cfg;
    tps.voltages_mv[0] = 740;
    tps.voltages_mv[1] = 4280;
    assert(client.write_tps_calibration(tps, err));

    AccelPumpConfig ap = sum.accel_pump;
    ap.mode = 0; ap.roc_trigger = 75.5f; ap.duration = 20; ap.adjustment = 7;
    assert(client.write_accel_pump(ap, err));
    assert(client.write_feature_flags(sum.feature_addrs.address, kFeatureAccelPump | kFeatureQuickShift, err));

    QuickShiftConfig qs = sum.quick_shift;
    qs.mode = 2; qs.min_rpm = 4500; qs.kill_times_ms[0] = 62.0f;
    assert(client.write_quick_shift(qs, err));

    LaunchControlConfig lc = sum.launch_ctrl;
    assert(lc.arm_switch.input_channel == 1 && lc.arm_switch.filter_time == 25);
    assert(lc.activate_switch.input_channel == 2 && lc.activate_switch.filter_time == 30);
    lc.rpm = 7200; lc.arm_mode = 1; lc.activate_timer_s = 1.5f;
    assert(client.write_launch_control(lc, err));

    // Re-read summary to verify FRAM writes persisted (including LaunchControl switch bytes 25..32)
    DeviceSummary sum2;
    assert(client.read_device_summary(sum2, err));
    assert(sum2.tps_cfg.voltages_mv[0] == 740 && sum2.tps_cfg.voltages_mv[1] == 4280);
    assert(sum2.accel_pump.mode == 0 && std::fabs(sum2.accel_pump.roc_trigger - 75.5f) < 0.05f && sum2.accel_pump.adjustment == 7);
    assert((sum2.feature_addrs.flags & (kFeatureAccelPump | kFeatureQuickShift)) == (kFeatureAccelPump | kFeatureQuickShift));
    assert(sum2.quick_shift.mode == 2 && sum2.quick_shift.min_rpm == 4500 && std::fabs(sum2.quick_shift.kill_times_ms[0] - 62.0f) < 0.05f);
    assert(sum2.launch_ctrl.rpm == 7200 && sum2.launch_ctrl.arm_mode == 1);
    assert(sum2.launch_ctrl.arm_switch.input_channel == 1 && sum2.launch_ctrl.arm_switch.filter_time == 25);
    assert(sum2.launch_ctrl.activate_switch.input_channel == 2 && sum2.launch_ctrl.activate_switch.filter_time == 30);

    // Dump Flash & Bootloader custom firmware flash end-to-end test
    {
        // 1. Dump first 0x30000 bytes (covers bootloader, DefaultAddressTable@0x5000, Serial@0x6100, Mfg@0x20000, App@0x28000)
        std::vector<uint8_t> dump;
        Pc6Client::FlashDumpReport drep;
        assert(client.dump_flash(0x000000u, 0x30000u, dump, err, nullptr, &drep));
        assert(dump.size() == 0x30000u);
        assert(drep.bytes_read == 0x30000u && drep.bytes_protected == 0);
        assert(dump[0x5000] == 24); // DefaultAddressTable size

        // 2. Build a synthetic firmware image touching protected 0x5000 (must be skipped!),
        //    partial RW sector 6 @ 0x6200 (must RMW-preserve serial @ 0x6110!), and App sector 12 @ 0x28000
        std::vector<FirmwareRegion> regs = {
            {0x005000u, {0xDE, 0xAD, 0xBE, 0xEF}}, // Protected <0x6000 -> must NOT overwrite!
            {0x006200u, {0x11, 0x22, 0x33, 0x44}}, // Partial RW sector 6 -> must preserve 0x6110 serial!
            {0x028000u, {0xAA, 0xBB, 0xCC, 0xDD}}, // App sector 12
        };
        std::vector<Pc6Client::PreparedFlashSector> plan;
        assert(client.prepare_flash_plan(regs, true, plan, err));
        assert(plan.size() == 2); // Only sectors 6 and 12 (sector 5 skipped!)
        assert(plan[0].sector_index == 6 && plan[1].sector_index == 12);

        // Execute Bootloader sequence: RunBoot -> Erase -> Write -> RunMain
        assert(client.run_boot_mode(err));
        assert(client.execute_flash_plan(plan, -1, true, err));

        // Verify bootloader <0x6000 untouched, serial @ 0x6110 preserved, new bytes written!
        std::vector<uint8_t> verify_prot, verify_rw, verify_app;
        assert(client.read_memory(0x005000u, 4, verify_prot, err));
        assert(verify_prot[0] == 24); // Bootloader / DefaultAddressTable completely untouched!
        assert(client.read_memory(0x006110u, 15, verify_rw, err));
        assert(std::string(reinterpret_cast<const char*>(verify_rw.data()), 15) == "FZ6-SIM-0022014");
        std::vector<uint8_t> verify_rw_new;
        assert(client.read_memory(0x006200u, 4, verify_rw_new, err));
        assert(verify_rw_new[0] == 0x11 && verify_rw_new[3] == 0x44);
        assert(client.read_memory(0x028000u, 4, verify_app, err));
        assert(verify_app[0] == 0xAA && verify_app[3] == 0xDD);
    }

    // Verify auto-allocation of unconfigured FRAM feature slot (stock PC6 where AccelPump ptr == 0!)
    {
        // Zero out FeatureAddressTable::AccelPumpConfigurationAddress (+28) and clear kFeatureAccelPump flag
        std::vector<uint8_t> zero4(4, 0);
        assert(client.write_fram(sum.feature_addrs.address + 28, zero4, err));
        assert(client.write_feature_flags(sum.feature_addrs.address, 0, err));

        DeviceSummary fresh;
        assert(client.read_device_summary(fresh, err));
        assert(!fresh.accel_pump.present && fresh.accel_pump.address == 0);

        AccelPumpConfig new_ap;
        new_ap.mode = 0;
        new_ap.roc_trigger = 50.0f;
        new_ap.duration = 20;
        new_ap.adjustment = 15;
        assert(client.write_or_allocate_accel_pump(fresh, new_ap, true, err));
        assert(new_ap.present && new_ap.address >= 0x80006800u && new_ap.address < 0x80007700u);

        // Re-read from device and verify it persisted cleanly with kFeatureAccelPump enabled!
        DeviceSummary verify;
        assert(client.read_device_summary(verify, err));
        assert(verify.accel_pump.present);
        assert(verify.accel_pump.address == new_ap.address);
        assert(std::fabs(verify.accel_pump.roc_trigger - 50.0f) < 0.01f);
        assert(verify.accel_pump.duration == 20 && verify.accel_pump.adjustment == 15);
        assert((verify.feature_addrs.flags & kFeatureAccelPump) != 0);
    }

    std::cout << "[PASS] test_simulator_end_to_end\n";
}

static void test_table_resample_and_import() {
    PvmFile dst = create_fz6_default_map();
    PvmFile src = create_fz6_default_map();

    // Build a coarser 2x2 source grid: TPS {0, 100}, RPM {1000, 11000}
    src.devices[0].axes[0].values = {0.0f, 100.0f};
    src.devices[0].axes[1].values = {1000.0f, 11000.0f};
    auto& st = src.devices[0].tables[0];
    st.nx = 2;
    st.ny = 2;
    st.values = {0.0f, 20.0f, 10.0f, 30.0f}; // f(tps, rpm) = 0.2*tps + 10*(rpm-1000)/10000

    std::string err;
    assert(resample_table_onto(src.devices[0], 0, dst.devices[0], 0, false, err));
    // Target axes stay intact (10 TPS cols x 28 RPM rows) and map_type stays 22014
    const auto& dt = dst.devices[0].tables[0];
    assert(dst.devices[0].map_type == 22014);
    assert(dt.nx == 10 && dt.ny == 28);
    // Check midpoint: TPS=60% (col 7), RPM=6000 (row 10) -> 0.2*60 + 5 = 17
    assert(std::fabs(dt.values[10 * dt.nx + 7] - 17.0f) < 0.01f);
    // Check EX clamp mode caps +30 -> +15
    assert(resample_table_onto(src.devices[0], 0, dst.devices[0], 0, true, err));
    assert(std::fabs(dt.values[20 * dt.nx + 9] - 15.0f) < 0.01f);

    // Check replace_table_with_source replaces axes + values on active table without clobbering table 1
    assert(replace_table_with_source(src.devices[0], 0, dst.devices[0], 0, false, err));
    assert(dst.devices[0].tables[0].nx == 2 && dst.devices[0].tables[0].ny == 2);
    assert(dst.devices[0].tables[1].nx == 10 && dst.devices[0].tables[1].ny == 28);
    assert(std::fabs(dst.devices[0].tables[0].values[3] - 30.0f) < 0.01f);

    // Check batch apply_table_to_all_matching with PC6 BaseFuel subtraction across G1 & G2
    PvmFile pc6 = create_fz6_default_map();
    pc6.devices[0].tables.clear();
    auto make_tbl = [&](uint8_t cls, uint8_t gear_mask, float fill) {
        PvmTable t;
        t.position = 1; t.table_class = cls; t.dimension = 1;
        t.channel = static_cast<uint8_t>(PvmTableChannel::FuelAdjustment0);
        t.device_channels_mask = 0x03; t.gears_mask = gear_mask;
        t.x_axis_index = 0; t.y_axis_index = 1;
        t.nx = pc6.devices[0].axes[0].values.size();
        t.ny = pc6.devices[0].axes[1].values.size();
        t.values.assign(t.nx * t.ny, fill);
        return t;
    };
    pc6.devices[0].tables.push_back(make_tbl(static_cast<uint8_t>(PvmTableClass::FuelAdjustment), 0x01, 0.0f));     // G1 Fuel
    pc6.devices[0].tables.push_back(make_tbl(static_cast<uint8_t>(PvmTableClass::FuelAdjustment), 0x02, 0.0f));     // G2 Fuel
    pc6.devices[0].tables.push_back(make_tbl(static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment), 0x01, 10.0f));// G1 Base (+10)
    pc6.devices[0].tables.push_back(make_tbl(static_cast<uint8_t>(PvmTableClass::BaseFuelAdjustment), 0x02, 14.0f));// G2 Base (+14)

    // Check multiplicative fuel & additive ignition combine/uncombine helpers
    assert(std::fabs(combine_pc6_base_and_user(12.0f, 12.0f, false) - 25.44f) < 0.01f);
    assert(std::fabs(uncombine_pc6_target_from_base(24.0f, 12.0f, false) - 10.7143f) < 0.01f);
    assert(std::fabs(combine_pc6_base_and_user(2.0f, 3.0f, true) - 5.0f) < 0.01f);
    assert(std::fabs(uncombine_pc6_target_from_base(5.0f, 2.0f, true) - 3.0f) < 0.01f);

    size_t updated = 0;
    // src has corner [0]=0, [3]=30 -> at (TPS=60%, RPM=6000) src=17:
    //   G1 Base=+10 -> (1.17/1.10 - 1)*100 = +6.36% -> round +6
    //   G2 Base=+14 -> (1.17/1.14 - 1)*100 = +2.63% -> round +3
    // At max (src=30):
    //   G1 Base=+10 -> (1.30/1.10 - 1)*100 = +18.18% -> clamped +15
    //   G2 Base=+14 -> (1.30/1.14 - 1)*100 = +14.04% -> round +14 (no clamp!)
    assert(apply_table_to_all_matching(src.devices[0], 0, pc6.devices[0], true, true, -15.0f, 15.0f, -8.0f, 8.0f, &updated, err));
    assert(updated == 2); // Only the 2 FuelAdjustment tables updated, BaseFuel tables untouched!
    assert(std::fabs(pc6.devices[0].tables[0].values[10 * 10 + 7] - 6.0f) < 0.01f);
    assert(std::fabs(pc6.devices[0].tables[1].values[10 * 10 + 7] - 3.0f) < 0.01f);
    assert(std::fabs(pc6.devices[0].tables[0].values[27 * 10 + 9] - 15.0f) < 0.01f);
    assert(std::fabs(pc6.devices[0].tables[1].values[27 * 10 + 9] - 14.0f) < 0.01f);
    assert(std::fabs(pc6.devices[0].tables[2].values[0] - 10.0f) < 0.01f); // Base G1 untouched!
    assert(std::fabs(pc6.devices[0].tables[3].values[0] - 14.0f) < 0.01f); // Base G2 untouched!

    std::cout << "[PASS] test_table_resample_and_import\n";
}

int main() {
    test_usbv3_framing();
    test_ds8_codec();
    test_p6m_pvm_roundtrip();
    test_simulator_end_to_end();
    test_table_resample_and_import();
    std::cout << "All OpenPC6 protocol and file format tests passed!\n";
    return 0;
}
