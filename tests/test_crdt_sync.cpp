#include "core/commander_engine.hpp"
#include "wire/packets.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace core;

static uint32_t xorshift32(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static bool snapshots_equal(const StateSnapshot& a, const StateSnapshot& b) {
    if (a.game_epoch != b.game_epoch) return false;
    if (a.table_cfg.seat_count != b.table_cfg.seat_count ||
        a.table_cfg.starting_life != b.table_cfg.starting_life ||
        a.table_cfg.stamp != b.table_cfg.stamp) return false;
    if (a.monarch.seat != b.monarch.seat || a.monarch.stamp != b.monarch.stamp) return false;
    if (a.initiative.seat != b.initiative.seat || a.initiative.stamp != b.initiative.stamp) return false;
    if (a.turn.active_seat != b.turn.active_seat || a.turn.is_paused != b.turn.is_paused ||
        a.turn.picker_nonce != b.turn.picker_nonce || a.turn.base_elapsed_sec != b.turn.base_elapsed_sec ||
        a.turn.stamp != b.turn.stamp) return false;
    if (a.storm.count != b.storm.count || a.storm.stamp != b.storm.stamp) return false;
    if (a.day_night.state != b.day_night.state || a.day_night.stamp != b.day_night.stamp) return false;
    if (a.rng.actor_seat != b.rng.actor_seat || a.rng.kind != b.rng.kind ||
        a.rng.result != b.rng.result || a.rng.stamp != b.rng.stamp) return false;

    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        if (a.life[s].value != b.life[s].value || a.life[s].stamp != b.life[s].stamp) return false;
        const auto& ca = a.counters[s];
        const auto& cb = b.counters[s];
        if (ca.tax_primary_steps != cb.tax_primary_steps ||
            ca.tax_partner_steps != cb.tax_partner_steps ||
            ca.poison != cb.poison ||
            ca.auto_cmdr_life_sub != cb.auto_cmdr_life_sub ||
            ca.has_partner != cb.has_partner ||
            ca.citys_blessing != cb.citys_blessing ||
            ca.energy != cb.energy ||
            ca.rad != cb.rad ||
            ca.experience != cb.experience ||
            ca.ring_tier != cb.ring_tier ||
            ca.speed != cb.speed ||
            ca.stamp != cb.stamp) return false;
        for (uint8_t src = 0; src < kMaxSeats; ++src) {
            if (a.cmd_dmg[s][src].primary != b.cmd_dmg[s][src].primary ||
                a.cmd_dmg[s][src].partner != b.cmd_dmg[s][src].partner ||
                a.cmd_dmg[s][src].stamp != b.cmd_dmg[s][src].stamp) return false;
        }
    }
    return true;
}

static void test_six_node_fuzz_convergence() {
    constexpr uint8_t kNodes = 6;
    CommanderEngine nodes[kNodes];
    uint64_t now_ms = 1000;

    for (uint8_t i = 0; i < kNodes; ++i) {
        nodes[i].init(0xA000U + i, i, 0x1234, i == 0, now_ms);
    }
    nodes[0].set_table_config(6, 40, now_ms);

    // Exchange hellos + beacons so Host assigns sticky writer_slots 0..5
    for (uint8_t i = 1; i < kNodes; ++i) {
        uint8_t hbuf[wire::kMaxWirePacketSize];
        const size_t hlen = wire::encode_hello(nodes[i].export_hello(0x01), hbuf);
        HelloInfo h{};
        assert(wire::decode_hello({hbuf, hlen}, h));
        nodes[0].apply_remote_hello(h, now_ms);
    }
    uint8_t bbuf[wire::kMaxWirePacketSize];
    const size_t blen = wire::encode_beacon(nodes[0].export_beacon(6, now_ms), bbuf);
    BeaconInfo b{};
    assert(wire::decode_beacon({bbuf, blen}, b));
    for (uint8_t i = 1; i < kNodes; ++i) {
        nodes[i].apply_remote_beacon(b, now_ms);
        assert(nodes[i].writer_slot() == i);
    }

    struct QueuedPkt {
        uint8_t buf[wire::kMaxWirePacketSize];
        size_t len;
    };
    std::vector<QueuedPkt> in_flight;
    uint32_t rng = 0xDEADBEEFU;

    // 2500 random concurrent mutations with 40% packet drop and random out-of-order delivery
    for (int step = 0; step < 2500; ++step) {
        now_ms += (xorshift32(rng) % 120U) + 10U;
        const uint8_t actor = static_cast<uint8_t>(xorshift32(rng) % kNodes);
        const uint8_t target = static_cast<uint8_t>(xorshift32(rng) % kNodes);
        const uint8_t src = static_cast<uint8_t>(xorshift32(rng) % kNodes);
        const uint32_t op = xorshift32(rng) % 12U;

        switch (op) {
            case 0:
            case 1:
                nodes[actor].adjust_life(target, (xorshift32(rng) % 2U) ? 1 : -1, now_ms);
                break;
            case 2:
                nodes[actor].adjust_cmdr_damage(target, src, (xorshift32(rng) % 3U) == 0, 1, now_ms);
                break;
            case 3:
                nodes[actor].adjust_counter(target, FieldKind::Poison, 1, now_ms);
                break;
            case 4:
                nodes[actor].adjust_counter(target, FieldKind::TaxPrimary, 1, now_ms);
                break;
            case 5:
                nodes[actor].toggle_monarch(target, now_ms);
                break;
            case 6:
                nodes[actor].pass_turn(now_ms);
                break;
            case 7:
                nodes[actor].adjust_counter(target, FieldKind::RingTier, 1, now_ms);
                break;
            case 8:
                nodes[actor].adjust_counter(target, FieldKind::Speed, 1, now_ms);
                break;
            case 9:
                nodes[actor].toggle_citys_blessing(target, now_ms);
                break;
            case 10:
                nodes[actor].adjust_storm(1, now_ms);
                break;
            case 11:
                if ((xorshift32(rng) % 2U) == 0U) {
                    nodes[actor].cycle_day_night(now_ms);
                } else {
                    nodes[actor].trigger_rng(actor, RngKind::D20, rng, now_ms);
                }
                break;
        }

        if ((xorshift32(rng) % 10U) < 6U) { // 60% enqueue (40% drop)
            QueuedPkt q{};
            q.len = wire::encode_state_sync(nodes[actor].export_snapshot(now_ms), q.buf);
            assert(q.len == wire::kStateSyncPacketSize);
            in_flight.push_back(q);
            // Duplicate 15% of packets
            if ((xorshift32(rng) % 100U) < 15U) {
                in_flight.push_back(q);
            }
        }

        // Deliver a random subset out-of-order
        for (int d = 0; d < 2 && !in_flight.empty(); ++d) {
            const size_t idx = xorshift32(rng) % in_flight.size();
            const uint8_t recv = static_cast<uint8_t>(xorshift32(rng) % kNodes);
            StateSnapshot snap{};
            assert(wire::decode_state_sync({in_flight[idx].buf, in_flight[idx].len}, snap));
            nodes[recv].apply_remote_sync(snap, now_ms);
            if ((xorshift32(rng) % 2U) == 0U) {
                in_flight[idx] = in_flight.back();
                in_flight.pop_back();
            }
        }
    }

    // Drain remaining packets and do 2 full-mesh gossip rounds
    now_ms += 2000;
    for (const auto& q : in_flight) {
        StateSnapshot snap{};
        assert(wire::decode_state_sync({q.buf, q.len}, snap));
        for (uint8_t r = 0; r < kNodes; ++r) {
            nodes[r].apply_remote_sync(snap, now_ms);
        }
    }
    for (int round = 0; round < 2; ++round) {
        for (uint8_t tx = 0; tx < kNodes; ++tx) {
            uint8_t pkt[wire::kMaxWirePacketSize];
            const size_t len = wire::encode_state_sync(nodes[tx].export_snapshot(now_ms), pkt);
            StateSnapshot snap{};
            assert(wire::decode_state_sync({pkt, len}, snap));
            for (uint8_t rx = 0; rx < kNodes; ++rx) {
                nodes[rx].apply_remote_sync(snap, now_ms);
            }
        }
    }

    const StateSnapshot ref = nodes[0].export_snapshot(now_ms);
    for (uint8_t i = 1; i < kNodes; ++i) {
        assert(snapshots_equal(ref, nodes[i].export_snapshot(now_ms)));
    }
}

static void test_semilattice_tie_break_and_sticky_failover() {
    CommanderEngine a;
    CommanderEngine b;
    CommanderEngine c;
    a.init(0x0010, 0, 0, true, 1000);
    b.init(0x0020, 1, 0, false, 1000);
    c.init(0x0030, 2, 0, false, 1000);

    // Host A leases slots to B(1), C(2)
    HelloInfo hb = b.export_hello(0);
    HelloInfo hc = c.export_hello(0);
    a.apply_remote_hello(hb, 1010);
    a.apply_remote_hello(hc, 1010);
    BeaconInfo beacon = a.export_beacon(6, 1020);
    b.apply_remote_beacon(beacon, 1020);
    c.apply_remote_beacon(beacon, 1020);
    assert(b.writer_slot() == 1);
    assert(c.writer_slot() == 2);

    // Exact (epoch, seq, writer_slot) tie-break resolves via std::min
    StateSnapshot s1 = a.export_snapshot(1100);
    StateSnapshot s2 = a.export_snapshot(1100);
    s1.life[0] = {27, pack_stamp(5, 1)};
    s2.life[0] = {31, pack_stamp(5, 1)};
    b.apply_remote_sync(s1, 1100);
    b.apply_remote_sync(s2, 1100);
    c.apply_remote_sync(s2, 1100);
    c.apply_remote_sync(s1, 1100);
    assert(b.seat_life(0) == 27);
    assert(c.seat_life(0) == 27);

    // RFC-1982 wraparound across 4000 -> 8000 -> 8191 -> 1 -> 2
    StateSnapshot mid1 = a.export_snapshot(1180);
    mid1.life[1] = {30, pack_stamp(4000, 0)};
    assert(b.apply_remote_sync(mid1, 1180));
    StateSnapshot mid2 = a.export_snapshot(1190);
    mid2.life[1] = {28, pack_stamp(8000, 0)};
    assert(b.apply_remote_sync(mid2, 1190));
    StateSnapshot wrap_snap = a.export_snapshot(1200);
    wrap_snap.life[1] = {22, pack_stamp(8191, 0)};
    assert(b.apply_remote_sync(wrap_snap, 1200));
    b.adjust_life(1, -3, 1250); // next_stamp wraps 8191 -> 1!
    assert(stamp_seq(b.export_snapshot(1250).life[1].stamp) == 1);
    assert(c.apply_remote_sync(b.export_snapshot(1250), 1260));
    assert(c.seat_life(1) == 19);

    // Host A drops -> B (lowest node_id 0x0020 < 0x0030) promotes to Host while keeping sticky slot_leases
    // Refresh B and C peer presence before Host timeout triggers
    c.adjust_life(2, -1, 2500);
    b.apply_remote_sync(c.export_snapshot(2500), 2500);
    c.apply_remote_sync(b.export_snapshot(2500), 2500);
    b.tick(3500);
    c.tick(3500);
    assert(b.is_host());
    assert(!c.is_host());
    assert(b.writer_slot() == 1); // Preserved sticky slot!
    assert(b.slot_lease(2) == 0x0030);
}

static void test_pod_pin_isolation() {
    CommanderEngine pod_a;
    CommanderEngine pod_b;
    pod_a.init(0x10, 0, 1234, true, 1000);
    pod_b.init(0x20, 1, 5678, false, 1000);

    pod_a.adjust_life(0, -8, 1100);
    assert(!pod_b.apply_remote_sync(pod_a.export_snapshot(1100), 1100));
    assert(pod_b.seat_life(0) == 40);
}

int main() {
    test_six_node_fuzz_convergence();
    test_semilattice_tie_break_and_sticky_failover();
    test_pod_pin_isolation();
    std::printf("test_crdt_sync: ALL PASSED\n");
    return 0;
}
