#include "wire/packets.hpp"
#include "wire/byte_cursor.hpp"
#include "wire/crc16.hpp"

#include <algorithm>
#include <cstring>

namespace wire {

namespace {

constexpr uint8_t make_ver_type(PacketType type) {
    return static_cast<uint8_t>(((kWireVersion & 0x0FU) << 4) | (static_cast<uint8_t>(type) & 0x0FU));
}

bool verify_crc_and_header(std::span<const uint8_t> pkt, size_t expected_size, PacketType expected_type,
                           ByteReader& r, uint8_t& out_flags, uint16_t& out_pod_id,
                           uint16_t& out_epoch, uint32_t& out_node_id,
                           uint8_t& out_writer_slot, uint8_t& out_aux) {
    if (pkt.size() != expected_size || pkt.size() > kMaxWirePacketSize || pkt.size() < kHeaderSize + 2) {
        return false;
    }
    const uint16_t computed = crc16_ccitt(pkt.first(pkt.size() - 2));
    const uint16_t embedded = static_cast<uint16_t>(pkt[pkt.size() - 2]) |
                              static_cast<uint16_t>(pkt[pkt.size() - 1] << 8);
    if (computed != embedded) {
        return false;
    }

    const uint16_t magic = r.read_u16();
    const uint8_t ver_type = r.read_u8();
    out_flags = r.read_u8();
    out_pod_id = r.read_u16();
    out_epoch = r.read_u16();
    out_node_id = r.read_u32();
    out_writer_slot = r.read_u8();
    out_aux = r.read_u8();

    if (!r.ok() || magic != kWireMagic || ver_type != make_ver_type(expected_type)) {
        return false;
    }
    return true;
}

} // namespace

size_t encode_state_sync(const core::StateSnapshot& snap, std::span<uint8_t> out_buf) {
    if (out_buf.size() < kStateSyncPacketSize) {
        return 0;
    }
    ByteWriter w(out_buf);
    const uint8_t focus_val = static_cast<uint8_t>(snap.focus_field);
    const uint8_t flags = static_cast<uint8_t>(
        (snap.sender_is_host ? 0x01U : 0x00U) |
        ((focus_val & 0x10U) ? 0x02U : 0x00U));
    const uint8_t focus_hint = static_cast<uint8_t>(
        ((snap.focus_seat & 0x0FU) << 4) | (focus_val & 0x0FU));

    // Header (14 B)
    w.write_u16(kWireMagic);
    w.write_u8(make_ver_type(PacketType::StateSync));
    w.write_u8(flags);
    w.write_u16(snap.pod_id);
    w.write_u16(snap.game_epoch);
    w.write_u32(snap.sender_node_id);
    w.write_u8(static_cast<uint8_t>(snap.writer_slot & 0x07U));
    w.write_u8(focus_hint);

    // Table registers (24 B)
    const uint8_t seat_code = static_cast<uint8_t>(
        (std::clamp(snap.table_cfg.seat_count, core::kMinSeats, core::kMaxSeats) - core::kMinSeats) & 0x07U);
    const uint8_t life_code = core::starting_life_to_code(snap.table_cfg.starting_life);
    const uint16_t cfg_turn_packed = static_cast<uint16_t>(
        seat_code |
        ((life_code & 0x03U) << 3) |
        ((snap.seat_presence_mask & 0x3FU) << 5) |
        ((snap.turn.is_paused ? 1U : 0U) << 11) |
        ((snap.turn.active_seat & 0x07U) << 12));
    w.write_u16(cfg_turn_packed);
    w.write_u16(snap.table_cfg.stamp);

    const uint8_t monarch_nib = (snap.monarch.seat < core::kMaxSeats) ? snap.monarch.seat : 0x0FU;
    const uint8_t init_nib = (snap.initiative.seat < core::kMaxSeats) ? snap.initiative.seat : 0x0FU;
    w.write_u8(static_cast<uint8_t>(monarch_nib | (init_nib << 4)));
    w.write_u16(snap.monarch.stamp);
    w.write_u16(snap.initiative.stamp);
    w.write_u16(snap.turn.base_elapsed_sec);
    w.write_u16(snap.turn.stamp);
    w.write_u16(snap.live_turn_elapsed_sec);

    const uint8_t env_packed = static_cast<uint8_t>(
        (std::min<uint8_t>(snap.storm.count, 63U) & 0x3FU) |
        ((static_cast<uint8_t>(snap.day_night.state) & 0x03U) << 6));
    w.write_u8(env_packed);
    w.write_u16(snap.storm.stamp);
    w.write_u16(snap.day_night.stamp);

    const uint16_t rng_packed = static_cast<uint16_t>(
        (snap.rng.actor_seat & 0x07U) |
        ((static_cast<uint8_t>(snap.rng.kind) & 0x07U) << 3) |
        ((snap.rng.result & 0x1FU) << 6) |
        ((snap.turn.picker_nonce & 0x1FU) << 11));
    w.write_u16(rng_packed);
    w.write_u16(snap.rng.stamp);

    // Life (6 * 4 = 24 B)
    for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
        w.write_i16(snap.life[s].value);
        w.write_u16(snap.life[s].stamp);
    }

    // Counters (6 * 7 = 42 B): 40-bit bitfield (5 B) + stamp (2 B)
    for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
        const auto& c = snap.counters[s];
        uint64_t packed = 0;
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.tax_primary_steps, 15U) & 0x0FU);
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.tax_partner_steps, 15U) & 0x0FU) << 4;
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.poison, 31U) & 0x1FU) << 8;
        packed |= static_cast<uint64_t>(c.auto_cmdr_life_sub ? 1U : 0U) << 13;
        packed |= static_cast<uint64_t>(c.has_partner ? 1U : 0U) << 14;
        packed |= static_cast<uint64_t>(c.citys_blessing ? 1U : 0U) << 15;
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.energy, 127U) & 0x7FU) << 16;
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.rad, 31U) & 0x1FU) << 23;
        packed |= static_cast<uint64_t>(std::min<uint8_t>(c.experience, 63U) & 0x3FU) << 28;
        const uint8_t rs = static_cast<uint8_t>(
            std::min<uint8_t>(c.ring_tier, 4U) * 5U + std::min<uint8_t>(c.speed, 4U));
        packed |= static_cast<uint64_t>(rs & 0x1FU) << 34;
        packed |= static_cast<uint64_t>(c.is_ko ? 1U : 0U) << 39;
        for (int b = 0; b < 5; ++b) {
            w.write_u8(static_cast<uint8_t>((packed >> (b * 8)) & 0xFFU));
        }
        w.write_u16(c.stamp);
    }

    // Commander damage 6x6 (36 * 4 = 144 B)
    for (uint8_t t = 0; t < core::kMaxSeats; ++t) {
        for (uint8_t src = 0; src < core::kMaxSeats; ++src) {
            w.write_u8(snap.cmd_dmg[t][src].primary);
            w.write_u8(snap.cmd_dmg[t][src].partner);
            w.write_u16(snap.cmd_dmg[t][src].stamp);
        }
    }

    if (!w.ok() || w.position() != kStateSyncPacketSize - 2) {
        return 0;
    }
    const uint16_t crc = crc16_ccitt(out_buf.first(w.position()));
    w.write_u16(crc);
    return w.ok() ? w.position() : 0;
}
} // namespace wire
