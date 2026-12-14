#include "core/commander_engine.hpp"

#include <cassert>
#include <cstdio>

using namespace core;

static void test_initial_defaults_and_bounds() {
    CommanderEngine e;
    e.init(0x1001, 0, 0x0000, true, 1000);
    assert(e.game_epoch() == 1);
    assert(e.seat_count() == 4);
    assert(e.seat_life(0) == 40);
    assert(e.seat_life(3) == 40);

    // Clamp table config 2..6
    e.set_table_config(6, 40, 1050);
    assert(e.seat_count() == 6);
    e.set_table_config(1, 40, 1060);
    assert(e.seat_count() == 2);
}

static void test_change_only_seq_and_rfc1982_wrap() {
    CommanderEngine e;
    e.init(0x2002, 0, 0, true, 1000);
    e.adjust_counter(0, FieldKind::Poison, 1, 1010);
    const uint16_t s1 = stamp_seq(e.seat_counters(0).stamp);
    assert(s1 == 1);

    // Clamped at 0 -> no change, MUST NOT bump seq or dirty_sync
    e.mark_sync_broadcasted(1010);
    e.adjust_counter(0, FieldKind::Poison, -5, 1020);
    assert(e.seat_counters(0).poison == 0);
    const uint16_t s2 = stamp_seq(e.seat_counters(0).stamp);
    assert(s2 == 2); // 1 -> 0 was a real change!

    e.mark_sync_broadcasted(1020);
    e.adjust_counter(0, FieldKind::Poison, -1, 1030);
    assert(e.seat_counters(0).poison == 0);
    assert(stamp_seq(e.seat_counters(0).stamp) == 2);
    assert(!e.needs_sync_broadcast());

    // RFC-1982 half-space wraparound checks
    assert(seq_is_newer(1, 0));
    assert(!seq_is_newer(0, 1));
    assert(seq_is_newer(1, 8191));
    assert(seq_is_newer(2, 8190));
    assert(!seq_is_newer(8191, 1));
    assert(stamp_compare(pack_stamp(1, 0), pack_stamp(8191, 7)) > 0);
}

static void test_spin_anchor_and_delta_preview() {
    CommanderEngine a;
    CommanderEngine b;
    a.init(0x1111, 0, 0, true, 1000);
    b.init(0x2222, 1, 0, false, 1000);

    // Sync initial epoch=1 to B
    assert(b.apply_remote_sync(a.export_snapshot(1000), 1000));

    // Concurrent -5 spins on Seat 0 from A and B within 750ms gesture window
    a.adjust_life(0, -1, 1100);
    b.adjust_life(0, -1, 1120);
    a.adjust_life(0, -1, 1150);
    b.adjust_life(0, -2, 1160);

    // Interleave A's mid-spin snapshot onto B -> B must NOT rebase its active gesture anchor!
    b.apply_remote_sync(a.export_snapshot(1170), 1170);
    b.adjust_life(0, -2, 1200); // B's total gesture delta = -5 -> target 35!
    assert(b.seat_life_display(0, 1200) == 35);

    a.adjust_life(0, -3, 1210); // A's total gesture delta = -5 -> target 35!
    assert(a.seat_life_display(0, 1210) == 35);

    // Merge both ways after gesture finishes -> converges to 35, NOT 30!
    a.apply_remote_sync(b.export_snapshot(2100), 2100);
    b.apply_remote_sync(a.export_snapshot(2100), 2100);
    assert(a.seat_life(0) == 35);
    assert(b.seat_life(0) == 35);

    // 4000ms delta preview badge check
    assert(a.seat_delta_preview(0, 3000) == -5);
    assert(a.seat_delta_preview(0, 5300) == 0);
}

static void test_cmdr_damage_auto_life_and_lethal() {
    CommanderEngine a;
    CommanderEngine b;
    a.init(0x1111, 0, 0, true, 1000);
    b.init(0x2222, 1, 0, false, 1000);
    b.apply_remote_sync(a.export_snapshot(1000), 1000);

    // Seat 1 takes 5 Primary + 2 Partner commander damage from Seat 0
    a.adjust_cmdr_damage(1, 0, false, 5, 1100);
    a.adjust_cmdr_damage(1, 0, true, 2, 1150);
    assert(a.cmd_damage(1, 0).primary == 5);
    assert(a.cmd_damage(1, 0).partner == 2);
    assert(a.total_cmd_damage(1, 0) == 7);
    assert(a.seat_life(1) == 33);

    // Applying packet onto B must NOT subtract life a second time!
    b.apply_remote_sync(a.export_snapshot(1200), 1200);
    assert(b.seat_life(1) == 33);
    assert(b.cmd_damage(1, 0).primary == 5);

    // Toggle auto-life off on Seat 2 -> cmdr damage doesn't change life
    a.toggle_auto_cmdr_life(2, 1300);
    a.adjust_cmdr_damage(2, 0, false, 21, 1350);
    assert(a.seat_life(2) == 40);
    assert(a.is_seat_lethal_cmd(2));
    assert(a.is_seat_eliminated(2));
}

static void test_turn_clock_and_epoch_lifecycle() {
    CommanderEngine host;
    CommanderEngine peer;
    host.init(0x01, 0, 0, true, 1000);
    peer.init(0x02, 1, 0, false, 1000);

    // Host advances clock 10 seconds, pauses, unpauses
    assert(host.live_turn_elapsed_sec(11000) == 10);
    host.toggle_pause_clock(11000);
    assert(host.live_turn_elapsed_sec(20000) == 10);
    host.toggle_pause_clock(20000);
    assert(host.live_turn_elapsed_sec(25000) == 15);

    // Peer joins at t=25000 and adopts live elapsed sec without bumping turn_stamp
    const uint16_t orig_turn_stamp = host.turn().stamp;
    peer.apply_remote_sync(host.export_snapshot(25000), 25000);
    assert(peer.turn().stamp == orig_turn_stamp);
    assert(peer.live_turn_elapsed_sec(25000) == 15);
    assert(peer.live_turn_elapsed_sec(30000) == 20);

    // Drift > 2s re-anchors without bumping stamp
    peer.apply_remote_sync(host.export_snapshot(35000), 30000); // remote says 25s, peer says 20s
    assert(peer.live_turn_elapsed_sec(30000) == 25);
    assert(peer.turn().stamp == orig_turn_stamp);

    // New game increments game_epoch and rejects stale epoch=1 packets
    host.adjust_life(0, -10, 31000);
    host.reset_new_game(4, 40, 32000);
    assert(host.game_epoch() == 2);
    assert(host.seat_life(0) == 40);
    assert(!host.apply_remote_sync(peer.export_snapshot(32000), 32000));
    assert(peer.apply_remote_sync(host.export_snapshot(32000), 32000));
    assert(peer.game_epoch() == 2);
    assert(peer.seat_life(0) == 40);
}

static void test_nearby_pod_discovery_and_channel_spread() {
    static_assert(offline_channel_for_pod(0) == 6);
    static_assert(offline_channel_for_pod(1) == 1);
    static_assert(offline_channel_for_pod(2) == 11);
    static_assert(offline_channel_for_pod(3) == 6);

    CommanderEngine host;
    host.init(0x7777, 0, 0x0000, true, 10000);
    assert(host.nearby_pod_count(10000) == 0);

    // Observe pods occupying Channels 6 and 1 (leaving Channel 11 least congested)
    host.observe_nearby_pod(1200, 6, 11000);  // ch 6
    host.observe_nearby_pod(3451, 1, 12000);  // ch 1
    host.observe_nearby_pod(6789, 6, 13000);  // ch 6
    assert(host.nearby_pod_count(14000) == 3);
    assert(host.is_pod_id_observed(3451, 14000));

    // Available PIN must avoid observed pods AND prefer least-congested channel (11 -> cand % 3 == 2)
    const uint16_t picked = host.find_available_pod_id(0xABCD1234U, 15000);
    assert(picked >= 1000 && picked <= 9999);
    assert(!host.is_pod_id_observed(picked, 15000));
    assert(offline_channel_for_pod(picked) == 11);

    // 30s expiry removes stale nearby observations
    assert(host.nearby_pod_count(45000) == 0);
}

int main() {
    test_initial_defaults_and_bounds();
    test_change_only_seq_and_rfc1982_wrap();
    test_spin_anchor_and_delta_preview();
    test_cmdr_damage_auto_life_and_lethal();
    test_turn_clock_and_epoch_lifecycle();
    test_nearby_pod_discovery_and_channel_spread();
    std::printf("test_commander_state: ALL PASSED\n");
    return 0;
}
