#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "web/json_bridge.hpp"
#include "wire/packets.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string_view>

using namespace core;

static void test_spin_coalescing_and_turn_flush() {
    GameEventLog log;
    CommanderEngine e;
    e.attach_event_log(&log);
    e.init(0x1001, 0, 0, true, 10000);
    assert(log.size() == 0);

    // 7 rapid -1 detents within 1s must coalesce into 1 single 40 -> 33 entry once settled
    for (int i = 0; i < 7; ++i) {
        e.adjust_life(0, -1, 10100 + static_cast<uint64_t>(i) * 40ULL);
    }
    e.tick(12000);
    assert(log.size() == 0); // Not yet settled (< 4000ms)

    e.tick(15000); // > 4000ms after last edit (10340)
    assert(log.size() == 1);
    GameLogEntry entry{};
    assert(log.get_entry(1, entry));
    assert(entry.kind == LogEventKind::LifeChange);
    assert(entry.seat == 0);
    assert(entry.old_val == 40);
    assert(entry.new_val == 33);

    // Pending spin must flush immediately before a discrete TurnPass at t=65000 (65s elapsed -> turn 55s)
    e.adjust_life(1, -4, 64000);
    assert(log.size() == 1);
    e.pass_turn(65000);
    assert(log.size() == 3);

    GameLogEntry e2{}, e3{};
    assert(log.get_entry(2, e2));
    assert(e2.kind == LogEventKind::LifeChange);
    assert(e2.seat == 1 && e2.old_val == 40 && e2.new_val == 36);
    assert(log.get_entry(3, e3));
    assert(e3.kind == LogEventKind::TurnPass);
    assert(e3.seat == 1);
    assert(e3.aux == 0);
    assert(e3.old_val == 55); // 55s turn duration recorded
}

static void test_ring_buffer_wraparound_and_epoch_reset() {
    GameEventLog log;
    CommanderEngine e;
    e.attach_event_log(&log);
    e.init(0x1001, 0, 0, true, 1000);

    for (int i = 1; i <= 305; ++i) {
        e.trigger_rng(0, RngKind::D20, static_cast<uint32_t>(i * 97), 1000 + static_cast<uint64_t>(i) * 10ULL);
    }
    assert(log.size() == 256);
    assert(log.tail_id() == 50);
    assert(log.head_id() == 305);

    GameLogEntry missing{}, first{}, last{};
    assert(!log.get_entry(49, missing));
    assert(log.get_entry(50, first));
    assert(log.get_entry(305, last));
    assert(first.id == 50);
    assert(last.id == 305);

    // Formatting WS entry fits <= 128 B and 4KB page fits capped subset with has_more
    char ws_buf[web::kMaxWsLogJsonSize]{};
    const size_t wn = web::format_log_entry_ws_json(e.game_epoch(), last, ws_buf);
    assert(wn > 0 && wn < web::kMaxWsLogJsonSize);

    char page_buf[4096]{};
    const size_t pn = web::format_log_page_json(e.game_epoch(), &log, 0, 32, page_buf);
    assert(pn > 0 && pn < sizeof(page_buf));
    std::string_view pv(page_buf, pn);
    assert(pv.find("\"has_more\":true") != std::string_view::npos);
    assert(pv.find("\"latest_id\":305") != std::string_view::npos);

    // Reset clears history cleanly and records GameReset at id=1
    e.reset_new_game(4, 40, 9000);
    assert(log.size() == 1);
    assert(log.tail_id() == 1);
    assert(log.head_id() == 1);
    GameLogEntry rst{};
    assert(log.get_entry(1, rst));
    assert(rst.kind == LogEventKind::GameReset);
    assert(rst.seat == 4);
    assert(rst.new_val == 40);
}

static void test_remote_peer_sync_logging() {
    GameEventLog host_log;
    CommanderEngine host;
    host.attach_event_log(&host_log);
    host.init(0x10, 0, 0x1234, true, 1000);

    CommanderEngine peer;
    peer.init(0x20, 1, 0x1234, false, 1000);
    peer.apply_remote_sync(host.export_snapshot(1000), 1000);

    const uint8_t rolled = peer.trigger_rng(1, RngKind::D20, 0xABCDEFU, 1500);
    assert(rolled >= 1 && rolled <= 20);
    peer.adjust_life(1, -5, 1600);

    uint8_t pkt[wire::kMaxWirePacketSize]{};
    const size_t len = wire::encode_state_sync(peer.export_snapshot(1600), pkt);
    StateSnapshot snap{};
    assert(wire::decode_state_sync({pkt, len}, snap));
    assert(host.apply_remote_sync(snap, 1620));

    // Coalesced life diff flushed by discrete DiceRoll or tick(+4100ms)
    host.tick(6000);
    assert(host_log.size() >= 2);
    bool saw_d20 = false;
    bool saw_life = false;
    for (uint32_t id = host_log.tail_id(); id <= host_log.head_id(); ++id) {
        GameLogEntry e{};
        assert(host_log.get_entry(id, e));
        if (e.kind == LogEventKind::DiceRoll && e.seat == 1 && e.aux == 20 && e.new_val == rolled) {
            saw_d20 = true;
        }
        if (e.kind == LogEventKind::LifeChange && e.seat == 1 && e.old_val == 40 && e.new_val == 35) {
            saw_life = true;
        }
    }
    assert(saw_d20 && saw_life);
}

int main() {
    test_spin_coalescing_and_turn_flush();
    test_ring_buffer_wraparound_and_epoch_reset();
    test_remote_peer_sync_logging();
    std::printf("test_event_log: ALL PASSED\n");
    return 0;
}
