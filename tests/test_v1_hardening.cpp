#include "headless_pod_harness.hpp"
#include "core/match_checkpoint.hpp"
#include "hal/battery_monitor.h"
#include "hal/directional_pulse_decoder.h"
#include "wire/crc16.hpp"
#include "wire/match_recovery.hpp"
#include "wire/packets.hpp"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace test_harness;

static void patch_packet_version_and_crc(std::array<uint8_t, wire::kMaxWirePacketSize>& buf,
                                         size_t len,
                                         uint8_t new_ver,
                                         bool recompute_crc) {
    assert(len >= 8);
    // Byte 2 holds (ver << 4) | (type & 0x0F)
    buf[2] = static_cast<uint8_t>(((new_ver & 0x0FU) << 4) | (buf[2] & 0x0FU));
    if (recompute_crc) {
        const uint16_t crc = wire::crc16_ccitt({buf.data(), len - 2});
        buf[len - 2] = static_cast<uint8_t>(crc & 0xFFU);
        buf[len - 1] = static_cast<uint8_t>((crc >> 8) & 0xFFU);
    }
}

static void test_simultaneous_counter_pack_and_owner_trim() {
    // Verify ring_tier=4 + speed=4 + is_ko=true pack together without bit bleed
    core::StateSnapshot src{};
    src.pod_id = 1234;
    src.game_epoch = 2;
    src.sender_node_id = 0xAABBCCDD;
    src.writer_slot = 1;
    src.counters[2].ring_tier = 4;
    src.counters[2].speed = 4;
    src.counters[2].is_ko = true;
    src.counters[2].citys_blessing = true;
    src.counters[2].experience = 63;
    src.counters[2].poison = 10;
    src.counters[2].stamp = core::pack_stamp(42, 1);

    uint8_t pkt[wire::kMaxWirePacketSize]{};
    const size_t n = wire::encode_state_sync(src, pkt);
    assert(n > 0 && n <= wire::kMaxWirePacketSize);

    core::StateSnapshot dst{};
    assert(wire::decode_state_sync({pkt, n}, dst));
    assert(dst.counters[2].ring_tier == 4);
    assert(dst.counters[2].speed == 4);
    assert(dst.counters[2].is_ko);
    assert(dst.counters[2].citys_blessing);
    assert(dst.counters[2].experience == 63);
    assert(dst.counters[2].poison == 10);

    // Verify adc_trim_mv NVS owner blob round-trip
    core::DeviceOwnerConfig osrc{};
    std::snprintf(osrc.nickname, sizeof(osrc.nickname), "%s", "Bringup");
    std::snprintf(osrc.arc_tag, sizeof(osrc.arc_tag), "%s", "BRNG");
    osrc.hw.adc_trim_mv = -150;
    uint8_t obuf[core::kOwnerConfigBlobSize]{};
    const size_t olen = core::encode_owner_config_blob(osrc, obuf);
    assert(olen == core::kOwnerConfigBlobSize);

    core::DeviceOwnerConfig odst{};
    assert(core::decode_owner_config_blob({obuf, olen}, odst));
    assert(odst.hw.adc_trim_mv == -150);

    std::printf("Test 0 (Simultaneous ring/speed/is_ko & adc_trim_mv blob): PASSED\n");
}

static void test_ko_lethal_turn_skip_and_victory() {
    HeadlessPod pod(100000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // 1. P1 takes -40 lethal life loss via encoder; must NOT prompt KO while <750ms gesture lock holds
    pod.inject_encoder(1, -40, 20);
    pod.advance_time_ms(300);
    assert(pod.node(1).engine.seat_life(1) == 0);
    assert(!pod.node(1).ui.is_lethal_prompt_visible());
    assert(!pod.node(1).engine.is_seat_ko(1));

    // After 750ms gesture settle, KO? prompt surfaces cleanly
    pod.advance_time_ms(500);
    assert(pod.node(1).ui.is_lethal_prompt_visible());

    // 2. P2 hits Poison == 10 -> Platinum Angel ("Still Alive") suppresses nagging until recovered & re-crossed
    pod.node(2).engine.adjust_counter(2, core::FieldKind::Poison, 10, pod.now_ms());
    pod.advance_time_ms(800);
    assert(pod.node(2).ui.is_lethal_prompt_visible());
    pod.node(2).ui.trigger_lethal_still_alive(pod.now_ms());
    pod.advance_time_ms(40);
    assert(!pod.node(2).ui.is_lethal_prompt_visible());
    assert(!pod.node(2).engine.is_seat_ko(2));

    // Even after waiting, Platinum Angel stays suppressed until healed & re-crossed
    pod.advance_time_ms(800);
    assert(!pod.node(2).ui.is_lethal_prompt_visible());
    pod.node(2).engine.adjust_counter(2, core::FieldKind::Poison, -1, pod.now_ms()); // 9
    pod.advance_time_ms(800);
    assert(!pod.node(2).ui.is_lethal_prompt_visible());
    pod.node(2).engine.adjust_counter(2, core::FieldKind::Poison, +1, pod.now_ms()); // 10 again
    pod.advance_time_ms(800);
    assert(pod.node(2).ui.is_lethal_prompt_visible());

    // 3. P3 hits 21 single-source Commander damage -> lethal prompt surfaces
    pod.node(3).engine.adjust_cmdr_damage(3, 0, false, 21, pod.now_ms());
    pod.advance_time_ms(800);
    assert(pod.node(3).ui.is_lethal_prompt_visible());

    // 4. Confirm KO on P1 & P2 simultaneously (test independent LWW convergence + 2-seat consecutive skip)
    pod.node(1).ui.trigger_lethal_confirm(pod.now_ms());
    pod.node(2).ui.trigger_lethal_confirm(pod.now_ms());
    pod.advance_time_ms(60);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.is_seat_ko(1));
        assert(pod.node(i).engine.is_seat_ko(2));
        assert(!pod.node(i).engine.is_seat_ko(0));
        assert(!pod.node(i).engine.is_seat_ko(3));
    }

    // Turn is on P0; Pass Turn MUST skip P1 and P2 and land directly on P3!
    assert(pod.node(0).engine.turn().active_seat == 0);
    pod.node(0).engine.pass_turn(pod.now_ms());
    pod.advance_time_ms(40);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.turn().active_seat == 3);
    }

    // 5. Active turn seat P3 confirms KO -> auto-advances turn to P0, <= 1 living seat remains, triggering Victory & pausing clock!
    pod.node(3).ui.trigger_lethal_confirm(pod.now_ms());
    pod.advance_time_ms(40);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.is_seat_ko(3));
        assert(pod.node(i).engine.turn().active_seat == 0);
        assert(pod.node(i).engine.is_victory_active());
        assert(pod.node(i).engine.victory_winner_seat() == 0);
        assert(pod.node(i).engine.turn().is_paused);
        assert(pod.node(i).ui.is_victory_overlay_active());
    }

    // 6. Revive P1 & P3 -> clears victory, pass turn P0 -> P1, then active-player self-KO auto-advances past P1 & P2 -> P3
    pod.node(0).engine.set_seat_ko(3, false, false, pod.now_ms());
    pod.node(0).engine.set_seat_ko(1, false, false, pod.now_ms());
    pod.advance_time_ms(40);
    assert(!pod.node(0).engine.is_victory_active());
    assert(!pod.node(0).ui.is_victory_overlay_active());
    assert(pod.node(0).engine.turn().active_seat == 0);

    pod.node(0).engine.pass_turn(pod.now_ms()); // P0 -> P1
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.turn().active_seat == 1);

    // P1 scoops while holding turn -> active_turn_seat auto-advances skipping KO'd P2 onto P3
    pod.node(1).engine.set_seat_ko(1, true, true, pod.now_ms());
    pod.advance_time_ms(40);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.turn().active_seat == 3);
    }

    std::printf("Test 1 (KO, Platinum Angel, 2-Seat Skip, Self-KO Auto-Advance & Victory): PASSED\n");
}

static void test_nvs_checkpoint_and_boot_arbitration() {
    // Part A: Low-wear NVS trigger verification (50 rotary detents = 0 writes; PassTurn + <=5% bat write)
    HeadlessPod pod(200000ULL);
    pod.add_node(0, 360, 1234, true, true, true);
    pod.advance_time_ms(40);

    wire::MatchRecoveryController rec0;
    assert(!rec0.begin_boot_probe(pod.node(0).engine, &pod.node(0).nvs, true, pod.now_ms()));
    assert(pod.node(0).nvs.ckpt_write_count() == 0);

    // 50 rotary detents + wait > 4s delta commit -> MUST perform 0 NVS checkpoint writes
    for (int k = 0; k < 50; ++k) {
        pod.inject_encoder(0, -1, 20);
        rec0.tick(pod.node(0).engine, &pod.node(0).nvs, &pod.node(0).hal, pod.now_ms());
    }
    for (int t = 0; t < 225; ++t) { // 4500 ms
        pod.advance_time_ms(20);
        rec0.tick(pod.node(0).engine, &pod.node(0).nvs, &pod.node(0).hal, pod.now_ms());
    }
    assert(pod.node(0).engine.seat_life(0) == -10 || pod.node(0).engine.seat_life(0) == 40 - 50);
    // Use seat 1 life delta within normal positive range as well, reset clean for snapshot fidelity
    pod.node(0).engine.adjust_life(0, +25, pod.now_ms()); // 40 - 50 + 25 = 15
    pod.advance_time_ms(40);
    rec0.tick(pod.node(0).engine, &pod.node(0).nvs, &pod.node(0).hal, pod.now_ms());
    assert(pod.node(0).nvs.ckpt_write_count() == 0);

    // Customize ephemeral guest seat 1 in RAM
    assert(pod.node(0).engine.set_guest_seat_profile(
        1, "Aria", "ARIA", 4, "Atraxa", core::kManaW | core::kManaU | core::kManaB | core::kManaG, pod.now_ms()));

    // Trigger Pass Turn -> writes checkpoint once
    pod.node(0).engine.pass_turn(pod.now_ms());
    pod.advance_time_ms(20);
    rec0.tick(pod.node(0).engine, &pod.node(0).nvs, &pod.node(0).hal, pod.now_ms());
    assert(pod.node(0).nvs.ckpt_write_count() == 1);

    // Trigger <=5% low-battery -> writes checkpoint a second time
    pod.node(0).hal.trigger_low_battery_ckpt_for_test();
    rec0.tick(pod.node(0).engine, &pod.node(0).nvs, &pod.node(0).hal, pod.now_ms());
    assert(pod.node(0).nvs.ckpt_write_count() == 2);
    const std::vector<uint8_t> saved_ckpt = pod.node(0).nvs.ckpt_blob();
    assert(!saved_ckpt.empty());

    // Part B: Solo cold boot with valid checkpoint -> 500ms discovery -> "Resume Match?" -> Resume restores state + guests
    HeadlessPod solo_pod(300000ULL);
    solo_pod.add_node(0, 360, 1234, true, true, true);
    solo_pod.node(0).nvs.set_ckpt_blob(saved_ckpt);
    wire::MatchRecoveryController rec_solo;
    assert(rec_solo.begin_boot_probe(solo_pod.node(0).engine, &solo_pod.node(0).nvs, true, solo_pod.now_ms()));
    assert(solo_pod.node(0).engine.game_epoch() == 0);
    solo_pod.node(0).ui.update(solo_pod.now_ms());

    // At +300 ms (< 500 ms discovery window), prompt must not yet show
    for (int i = 0; i < 15; ++i) {
        solo_pod.advance_time_ms(20);
        rec_solo.tick(solo_pod.node(0).engine, &solo_pod.node(0).nvs, &solo_pod.node(0).hal, solo_pod.now_ms());
        solo_pod.node(0).ui.update(solo_pod.now_ms());
    }
    assert(!solo_pod.node(0).ui.is_resume_prompt_active());

    // Cross 500 ms discovery window -> "Resume Match?" prompt activates
    for (int i = 0; i < 13; ++i) {
        solo_pod.advance_time_ms(20);
        rec_solo.tick(solo_pod.node(0).engine, &solo_pod.node(0).nvs, &solo_pod.node(0).hal, solo_pod.now_ms());
        solo_pod.node(0).ui.update(solo_pod.now_ms());
    }
    assert(solo_pod.node(0).engine.is_resume_prompt_pending());
    assert(solo_pod.node(0).ui.is_resume_prompt_active());

    // Tap Resume -> restores seat 0 life (15), active_turn_seat (1), and ephemeral guest "Aria"
    solo_pod.node(0).ui.trigger_resume_accept(solo_pod.now_ms());
    rec_solo.tick(solo_pod.node(0).engine, &solo_pod.node(0).nvs, &solo_pod.node(0).hal, solo_pod.now_ms());
    solo_pod.advance_time_ms(20);
    assert(!solo_pod.node(0).ui.is_resume_prompt_active());
    assert(solo_pod.node(0).engine.game_epoch() >= 1);
    assert(solo_pod.node(0).engine.seat_life(0) == 15);
    assert(solo_pod.node(0).engine.turn().active_seat == 1);
    assert(std::strcmp(solo_pod.node(0).engine.seat_profile(1).nickname, "Aria") == 0);
    assert(std::strcmp(solo_pod.node(0).engine.seat_profile(1).arc_tag, "ARIA") == 0);

    // New Game / Reset MUST erase match checkpoint from NVS
    solo_pod.node(0).engine.reset_new_game(4, 40, solo_pod.now_ms());
    uint8_t check_buf[core::kMatchCheckpointBlobSize]{};
    size_t check_len = 0;
    assert(!solo_pod.node(0).nvs.load_match_checkpoint(check_buf, check_len));

    // Part C: Live Pod Arbitration -> cold-booted dial with stale NVS checkpoint joins active mesh silently without prompting
    HeadlessPod live_pod(400000ULL);
    live_pod.add_node(0, 360, 1234, true, true, true);
    live_pod.add_node(1, 360, 1234, false, true, true);
    live_pod.advance_time_ms(60);
    live_pod.node(0).engine.adjust_life(0, -15, live_pod.now_ms()); // live seat 0 = 25 (checkpoint has 15!)
    live_pod.advance_time_ms(40);
    assert(live_pod.node(1).engine.seat_life(0) == 25);

    live_pod.add_node(2, 240, 1234, false, true, true);
    live_pod.node(2).nvs.set_ckpt_blob(saved_ckpt);
    wire::MatchRecoveryController rec2;
    assert(rec2.begin_boot_probe(live_pod.node(2).engine, &live_pod.node(2).nvs, false, live_pod.now_ms()));

    for (int i = 0; i < 30; ++i) {
        live_pod.advance_time_ms(20);
        rec2.tick(live_pod.node(2).engine, &live_pod.node(2).nvs, &live_pod.node(2).hal, live_pod.now_ms());
        live_pod.node(2).ui.update(live_pod.now_ms());
    }
    assert(!live_pod.node(2).ui.is_resume_prompt_active());
    assert(!live_pod.node(2).engine.is_resume_prompt_pending());
    assert(live_pod.node(2).engine.game_epoch() >= 1);
    assert(live_pod.node(2).engine.seat_life(0) == 25);

    std::printf("Test 2 (Solo NVS Checkpoint vs Live Pod Arbitration): PASSED\n");
}

static void test_wire_version_mismatch_guard() {
    HeadlessPod pod(500000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.advance_time_ms(60);

    // 1. Valid CRC packet carrying future protocol_version = kWireVersion + 1
    core::StateSnapshot snap = pod.node(1).engine.export_snapshot(pod.now_ms());
    snap.life[0].value = 11;
    snap.life[0].stamp = core::pack_stamp(99, 1);

    std::array<uint8_t, wire::kMaxWirePacketSize> buf{};
    const size_t len = wire::encode_state_sync(snap, buf);
    assert(len > 8);
    patch_packet_version_and_crc(buf, len, static_cast<uint8_t>(wire::kWireVersion + 1U), true);

    // Confirm inspect_packet classifies it as VersionMismatch
    wire::PacketType pt{};
    uint16_t pid = 0;
    uint8_t wver = 0;
    assert(wire::inspect_packet({buf.data(), len}, pt, pid, wver) == wire::InspectResult::VersionMismatch);
    assert(wver == wire::kWireVersion + 1U);

    // Inject onto wire -> P0 MUST NOT corrupt life (stays 40) and MUST latch mismatch banner
    pod.node(1).transport.broadcast({buf.data(), len});
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.seat_life(0) == 40);
    assert(pod.node(0).engine.protocol_mismatch().active);
    assert(pod.node(0).engine.protocol_mismatch().remote_ver == wire::kWireVersion + 1U);
    assert(pod.node(0).engine.protocol_mismatch().remote_is_newer);
    assert(pod.node(0).ui.is_protocol_mismatch_visible());

    pod.node(0).engine.dismiss_protocol_mismatch();
    pod.advance_time_ms(20);
    assert(!pod.node(0).ui.is_protocol_mismatch_visible());

    // 2. Corrupt-CRC future-version packet on a fresh node -> silent drop, NO false mismatch alert!
    HeadlessPod clean_pod(510000ULL);
    clean_pod.add_node(0, 360, 0, true, true, true);
    clean_pod.add_node(1, 360, 0, false, true, true);
    clean_pod.advance_time_ms(60);

    buf[10] ^= 0x55U; // corrupt payload without updating trailing CRC16
    assert(wire::inspect_packet({buf.data(), len}, pt, pid, wver) == wire::InspectResult::Invalid);
    clean_pod.node(1).transport.broadcast({buf.data(), len});
    clean_pod.advance_time_ms(40);
    assert(!clean_pod.node(0).engine.protocol_mismatch().active);
    assert(!clean_pod.node(0).ui.is_protocol_mismatch_visible());
    assert(clean_pod.node(0).engine.seat_life(0) == 40);

    std::printf("Test 3 (CRC-Verified Wire Version Mismatch Guard): PASSED\n");
}

static void test_silicon_signal_filters() {
    // 1. DirectionalPulseDecoder: 10 CW detents with 1.5ms contact bounce + 4ms opposite rebound noise
    hal::DirectionalPulseDecoder dec;
    uint64_t t = 100000ULL;
    for (int i = 0; i < 10; ++i) {
        assert(dec.on_cw_edge(t) == 1);
        assert(dec.on_cw_edge(t + 400ULL) == 0);   // < 2500 us bounce deadband
        assert(dec.on_cw_edge(t + 1500ULL) == 0);  // < 2500 us bounce deadband
        assert(dec.on_ccw_edge(t + 4000ULL) == 0); // < 8000 us opposite spring rebound
        t += 20000ULL;
    }
    assert(dec.accepted_steps() == 10);
    assert(dec.cw_steps() == 10);
    assert(dec.ccw_steps() == 0);
    assert(dec.take_pending_delta() == 10);
    assert(dec.rejected_glitches() == 30);

    // Legitimate reversal after > 8000 us window
    assert(dec.on_ccw_edge(t + 12000ULL) == -1);
    assert(dec.ccw_steps() == 1);
    assert(dec.take_pending_delta() == -1);

    // 2. BatteryMonitor: 5-sample median + 1/8 EMA, 2% hysteresis, trim_mv, single-fire <=5% trigger
    hal::BatteryMonitor bat(5U, 2U); // 15k/10k divider (2.50x)
    // Check divider math: 1580 mV ADC * 2.5 = 3950 mV VBAT (~70% SoC)
    for (int i = 0; i < 5; ++i) {
        bat.update_adc_mv(1580U);
    }
    const uint8_t base_soc = bat.soc_percent();
    assert(base_soc >= 68U && base_soc <= 72U);

    // Inject transient 3400 mV Wi-Fi TX sag spikes interleaved with 3950 mV -> median rejects spikes!
    bat.update_vbat_mv(3400U);
    bat.update_vbat_mv(3950U);
    bat.update_vbat_mv(3400U);
    bat.update_vbat_mv(3950U);
    assert(bat.filtered_mv() >= 3940U);
    assert(bat.soc_percent() == base_soc);

    // NVS trim calibration shifts filtered voltage immediately
    const uint16_t before_trim = bat.filtered_mv();
    bat.set_trim_mv(+100);
    assert(bat.filtered_mv() == before_trim + 100U);
    bat.set_trim_mv(0);

    // Walk voltage down <= 3450 mV (<= 3..5% SoC): single-fire low-battery checkpoint trigger
    for (int i = 0; i < 24; ++i) {
        bat.update_vbat_mv(3420U);
    }
    assert(bat.soc_percent() <= 5U);
    assert(bat.is_low_battery());
    assert(bat.consume_low_battery_checkpoint_trigger());
    // Subsequent samples staying <= 5% must NOT re-fire (flash-wear protection!)
    bat.update_vbat_mv(3410U);
    assert(!bat.consume_low_battery_checkpoint_trigger());

    // Recover >= 10% SoC (3650 mV) re-arms, then dropping <= 5% fires once again
    for (int i = 0; i < 20; ++i) {
        bat.update_vbat_mv(3650U);
    }
    assert(bat.soc_percent() >= 10U);
    assert(!bat.consume_low_battery_checkpoint_trigger());
    for (int i = 0; i < 24; ++i) {
        bat.update_vbat_mv(3400U);
    }
    assert(bat.soc_percent() <= 5U);
    assert(bat.consume_low_battery_checkpoint_trigger());

    std::printf("Test 4 (DirectionalPulseDecoder & BatteryMonitor Signal Filters): PASSED\n");
}

int main() {
    test_simultaneous_counter_pack_and_owner_trim();
    test_ko_lethal_turn_skip_and_victory();
    test_nvs_checkpoint_and_boot_arbitration();
    test_wire_version_mismatch_guard();
    test_silicon_signal_filters();
    std::printf("test_v1_hardening: ALL TESTS PASSED\n");
    return 0;
}
