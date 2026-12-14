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

bool decode_state_sync(std::span<const uint8_t> pkt, core::StateSnapshot& out_snap) {
    ByteReader r(pkt);
    uint8_t flags = 0;
    uint8_t focus_hint = 0;
    if (!verify_crc_and_header(pkt, kStateSyncPacketSize, PacketType::StateSync, r, flags,
                               out_snap.pod_id, out_snap.game_epoch, out_snap.sender_node_id,
                               out_snap.writer_slot, focus_hint)) {
        return false;
    }
    out_snap.sender_is_host = (flags & 0x01U) != 0U;
    out_snap.writer_slot &= 0x07U;
    out_snap.focus_seat = static_cast<uint8_t>((focus_hint >> 4) & 0x0FU);
    const uint8_t focus_field_raw = static_cast<uint8_t>(
        (focus_hint & 0x0FU) | ((flags & 0x02U) ? 0x10U : 0x00U));
    out_snap.focus_field = static_cast<core::FieldKind>(focus_field_raw);

    const uint16_t cfg_turn_packed = r.read_u16();
    out_snap.table_cfg.seat_count = std::clamp<uint8_t>(
        static_cast<uint8_t>((cfg_turn_packed & 0x07U) + core::kMinSeats),
        core::kMinSeats, core::kMaxSeats);
    out_snap.table_cfg.starting_life = core::code_to_starting_life(
        static_cast<uint8_t>((cfg_turn_packed >> 3) & 0x03U));
    out_snap.seat_presence_mask = static_cast<uint8_t>((cfg_turn_packed >> 5) & 0x3FU);
    out_snap.turn.is_paused = ((cfg_turn_packed >> 11) & 0x01U) != 0U;
    out_snap.turn.active_seat = static_cast<uint8_t>((cfg_turn_packed >> 12) & 0x07U);
    if (out_snap.turn.active_seat >= core::kMaxSeats) {
        out_snap.turn.active_seat = 0;
    }
    out_snap.table_cfg.stamp = r.read_u16();

    const uint8_t monarch_init_packed = r.read_u8();
    const uint8_t m_nib = static_cast<uint8_t>(monarch_init_packed & 0x0FU);
    const uint8_t i_nib = static_cast<uint8_t>((monarch_init_packed >> 4) & 0x0FU);
    out_snap.monarch.seat = (m_nib < core::kMaxSeats) ? m_nib : core::kNoSeat;
    out_snap.initiative.seat = (i_nib < core::kMaxSeats) ? i_nib : core::kNoSeat;
    out_snap.monarch.stamp = r.read_u16();
    out_snap.initiative.stamp = r.read_u16();
    out_snap.turn.base_elapsed_sec = r.read_u16();
    out_snap.turn.stamp = r.read_u16();
    out_snap.live_turn_elapsed_sec = r.read_u16();

    const uint8_t env_packed = r.read_u8();
    out_snap.storm.count = static_cast<uint8_t>(env_packed & 0x3FU);
    const uint8_t dn_raw = static_cast<uint8_t>((env_packed >> 6) & 0x03U);
    out_snap.day_night.state = (dn_raw <= static_cast<uint8_t>(core::DayNight::Night))
                                   ? static_cast<core::DayNight>(dn_raw)
                                   : core::DayNight::None;
    out_snap.storm.stamp = r.read_u16();
    out_snap.day_night.stamp = r.read_u16();

    const uint16_t rng_packed = r.read_u16();
    out_snap.rng.actor_seat = static_cast<uint8_t>(rng_packed & 0x07U);
    if (out_snap.rng.actor_seat >= core::kMaxSeats) {
        out_snap.rng.actor_seat = 0;
    }
    const uint8_t rk_raw = static_cast<uint8_t>((rng_packed >> 3) & 0x07U);
    out_snap.rng.kind = (rk_raw <= static_cast<uint8_t>(core::RngKind::FirstPlayer))
                            ? static_cast<core::RngKind>(rk_raw)
                            : core::RngKind::None;
    out_snap.rng.result = static_cast<uint8_t>((rng_packed >> 6) & 0x1FU);
    out_snap.turn.picker_nonce = static_cast<uint8_t>((rng_packed >> 11) & 0x1FU);
    out_snap.rng.stamp = r.read_u16();

    for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
        out_snap.life[s].value = r.read_i16();
        out_snap.life[s].stamp = r.read_u16();
    }

    for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
        uint64_t packed = 0;
        for (int b = 0; b < 5; ++b) {
            packed |= static_cast<uint64_t>(r.read_u8()) << (b * 8);
        }
        auto& c = out_snap.counters[s];
        c.tax_primary_steps = static_cast<uint8_t>(packed & 0x0FU);
        c.tax_partner_steps = static_cast<uint8_t>((packed >> 4) & 0x0FU);
        c.poison = static_cast<uint8_t>((packed >> 8) & 0x1FU);
        c.auto_cmdr_life_sub = ((packed >> 13) & 0x01U) != 0U;
        c.has_partner = ((packed >> 14) & 0x01U) != 0U;
        c.citys_blessing = ((packed >> 15) & 0x01U) != 0U;
        c.energy = static_cast<uint8_t>((packed >> 16) & 0x7FU);
        c.rad = static_cast<uint8_t>((packed >> 23) & 0x1FU);
        c.experience = static_cast<uint8_t>((packed >> 28) & 0x3FU);
        const uint8_t rs = static_cast<uint8_t>((packed >> 34) & 0x1FU);
        c.ring_tier = (rs <= 24U) ? static_cast<uint8_t>(rs / 5U) : 0U;
        c.speed = (rs <= 24U) ? static_cast<uint8_t>(rs % 5U) : 0U;
        c.is_ko = ((packed >> 39) & 0x01U) != 0U;
        c.stamp = r.read_u16();
    }

    for (uint8_t t = 0; t < core::kMaxSeats; ++t) {
        for (uint8_t src = 0; src < core::kMaxSeats; ++src) {
            out_snap.cmd_dmg[t][src].primary = r.read_u8();
            out_snap.cmd_dmg[t][src].partner = r.read_u8();
            out_snap.cmd_dmg[t][src].stamp = r.read_u16();
        }
    }

    (void)r.read_u16(); // CRC already verified
    return r.ok() && r.position() == kStateSyncPacketSize;
}

size_t encode_beacon(const core::BeaconInfo& beacon, std::span<uint8_t> out_buf) {
    if (out_buf.size() < kBeaconPacketSize) {
        return 0;
    }
    ByteWriter w(out_buf);
    w.write_u16(kWireMagic);
    w.write_u8(make_ver_type(PacketType::Beacon));
    w.write_u8(0x01U);  // is_host = true
    w.write_u16(beacon.pod_id);
    w.write_u16(beacon.game_epoch);
    w.write_u32(beacon.host_node_id);
    w.write_u8(static_cast<uint8_t>(beacon.writer_slot & 0x07U));
    w.write_u8(beacon.wifi_channel);

    w.write_u8(beacon.seat_presence_mask);
    w.write_u8(0);
    w.write_u16(beacon.live_turn_elapsed_sec);
    for (uint8_t i = 0; i < core::kMaxWriters; ++i) {
        w.write_u32(beacon.slot_leases[i]);
    }
    for (uint8_t i = 0; i < core::kMaxWriters; ++i) {
        w.write_u8(beacon.slot_home_seat[i]);
    }
    for (uint8_t i = 0; i < core::kMaxSeats; ++i) {
        w.write_u8(beacon.seat_profile_rev[i]);
    }

    if (!w.ok() || w.position() != kBeaconPacketSize - 2) {
        return 0;
    }
    const uint16_t crc = crc16_ccitt(out_buf.first(w.position()));
    w.write_u16(crc);
    return w.ok() ? w.position() : 0;
}

bool decode_beacon(std::span<const uint8_t> pkt, core::BeaconInfo& out_beacon) {
    ByteReader r(pkt);
    uint8_t flags = 0;
    if (!verify_crc_and_header(pkt, kBeaconPacketSize, PacketType::Beacon, r, flags,
                               out_beacon.pod_id, out_beacon.game_epoch, out_beacon.host_node_id,
                               out_beacon.writer_slot, out_beacon.wifi_channel)) {
        return false;
    }
    out_beacon.writer_slot &= 0x07U;
    out_beacon.seat_presence_mask = r.read_u8();
    (void)r.read_u8();
    out_beacon.live_turn_elapsed_sec = r.read_u16();
    for (uint8_t i = 0; i < core::kMaxWriters; ++i) {
        out_beacon.slot_leases[i] = r.read_u32();
    }
    for (uint8_t i = 0; i < core::kMaxWriters; ++i) {
        out_beacon.slot_home_seat[i] = r.read_u8();
    }
    for (uint8_t i = 0; i < core::kMaxSeats; ++i) {
        out_beacon.seat_profile_rev[i] = r.read_u8();
    }
    (void)r.read_u16();
    return r.ok() && r.position() == kBeaconPacketSize;
}

size_t encode_hello(const core::HelloInfo& hello, std::span<uint8_t> out_buf) {
    if (out_buf.size() < kHelloPacketSize) {
        return 0;
    }
    ByteWriter w(out_buf);
    w.write_u16(kWireMagic);
    w.write_u8(make_ver_type(PacketType::Hello));
    w.write_u8(0);
    w.write_u16(hello.pod_id);
    w.write_u16(hello.game_epoch);
    w.write_u32(hello.node_id);
    w.write_u8(0);
    w.write_u8(hello.preferred_seat);
    w.write_u8(hello.capabilities_flags);
    w.write_u8(0);

    if (!w.ok() || w.position() != kHelloPacketSize - 2) {
        return 0;
    }
    const uint16_t crc = crc16_ccitt(out_buf.first(w.position()));
    w.write_u16(crc);
    return w.ok() ? w.position() : 0;
}

bool decode_hello(std::span<const uint8_t> pkt, core::HelloInfo& out_hello) {
    ByteReader r(pkt);
    uint8_t flags = 0;
    uint8_t writer_slot = 0;
    if (!verify_crc_and_header(pkt, kHelloPacketSize, PacketType::Hello, r, flags,
                               out_hello.pod_id, out_hello.game_epoch, out_hello.node_id,
                               writer_slot, out_hello.preferred_seat)) {
        return false;
    }
    out_hello.capabilities_flags = r.read_u8();
    (void)r.read_u8();
    (void)r.read_u16();
    return r.ok() && r.position() == kHelloPacketSize;
}

size_t encode_seat_profile(const SeatProfileWireMsg& msg, std::span<uint8_t> out_buf) {
    if (out_buf.size() < kSeatProfilePacketSize || msg.seat_index >= core::kMaxSeats) {
        return 0;
    }
    ByteWriter w(out_buf);
    const auto& p = msg.profile;
    const uint8_t flags = static_cast<uint8_t>(
        (msg.sender_is_host ? 0x01U : 0x00U) |
        (p.is_ephemeral_guest ? 0x02U : 0x00U) |
        (p.partner_enabled ? 0x04U : 0x00U) |
        (p.auto_cmdr_life ? 0x08U : 0x00U));

    w.write_u16(kWireMagic);
    w.write_u8(make_ver_type(PacketType::SeatProfile));
    w.write_u8(flags);
    w.write_u16(msg.pod_id);
    w.write_u16(msg.game_epoch);
    w.write_u32(msg.sender_node_id);
    w.write_u8(static_cast<uint8_t>(msg.writer_slot & 0x07U));
    w.write_u8(msg.seat_index);

    w.write_u32(p.owner_node_id);
    w.write_u8(p.profile_rev);
    w.write_u8((p.preferred_color_id < core::kMaxPaletteColors) ? p.preferred_color_id : core::kAutoColorId);
    w.write_u8(static_cast<uint8_t>(p.mana_mask & 0x3FU));
    w.write_u8(static_cast<uint8_t>(p.default_counter_focus));

    auto write_fixed = [&](const char* src, size_t n) {
        size_t len = 0;
        if (src != nullptr) {
            while (len < n && src[len] != '\0') ++len;
        }
        for (size_t i = 0; i < n; ++i) {
            w.write_u8(i < len ? static_cast<uint8_t>(src[i]) : 0U);
        }
    };
    write_fixed(p.nickname, 12);
    write_fixed(p.arc_tag, 4);
    write_fixed(p.deck_name, 16);
    w.write_u8(0);
    w.write_u8(0);

    if (!w.ok() || w.position() != kSeatProfilePacketSize - 2) {
        return 0;
    }
    const uint16_t crc = crc16_ccitt(out_buf.first(w.position()));
    w.write_u16(crc);
    return w.ok() ? w.position() : 0;
}

bool decode_seat_profile(std::span<const uint8_t> pkt, SeatProfileWireMsg& out_msg) {
    ByteReader r(pkt);
    uint8_t flags = 0;
    if (!verify_crc_and_header(pkt, kSeatProfilePacketSize, PacketType::SeatProfile, r, flags,
                               out_msg.pod_id, out_msg.game_epoch, out_msg.sender_node_id,
                               out_msg.writer_slot, out_msg.seat_index)) {
        return false;
    }
    if (out_msg.seat_index >= core::kMaxSeats) {
        return false;
    }
    out_msg.sender_is_host = (flags & 0x01U) != 0U;
    out_msg.writer_slot &= 0x07U;

    auto& p = out_msg.profile;
    p = core::SeatProfile{};
    p.is_ephemeral_guest = (flags & 0x02U) != 0U;
    p.partner_enabled = (flags & 0x04U) != 0U;
    p.auto_cmdr_life = (flags & 0x08U) != 0U;
    p.owner_node_id = r.read_u32();
    p.profile_rev = r.read_u8();
    const uint8_t col = r.read_u8();
    p.preferred_color_id = (col < core::kMaxPaletteColors) ? col : core::kAutoColorId;
    p.mana_mask = static_cast<uint8_t>(r.read_u8() & 0x3FU);
    const uint8_t fk = r.read_u8();
    p.default_counter_focus = (fk <= static_cast<uint8_t>(core::FieldKind::DayNight))
                                  ? static_cast<core::FieldKind>(fk)
                                  : core::FieldKind::Poison;

    auto read_fixed = [&](char* dst, size_t n, bool upper) {
        char raw[20]{};
        for (size_t i = 0; i < n; ++i) {
            raw[i] = static_cast<char>(r.read_u8());
        }
        core::sanitize_ascii_field(raw, dst, n, upper);
    };
    read_fixed(p.nickname, 12, false);
    read_fixed(p.arc_tag, 4, true);
    read_fixed(p.deck_name, 16, false);
    (void)r.read_u8();
    (void)r.read_u8();
    (void)r.read_u16();
    return r.ok() && r.position() == kSeatProfilePacketSize;
}

InspectResult inspect_packet(std::span<const uint8_t> pkt,
                             PacketType& out_type,
                             uint16_t& out_pod_id,
                             uint8_t& out_wire_ver) {
    out_type = PacketType::StateSync;
    out_pod_id = 0;
    out_wire_ver = 0;
    if (pkt.size() < kHeaderSize + 2 || pkt.size() > kMaxWirePacketSize) {
        return InspectResult::Invalid;
    }

    ByteReader r(pkt);
    const uint16_t magic = r.read_u16();
    if (magic != kWireMagic) {
        return InspectResult::Invalid;
    }

    // Verify trailing CRC16-CCITT BEFORE checking protocol_version so RF noise cannot spoof alerts
    const uint16_t computed = crc16_ccitt(pkt.first(pkt.size() - 2));
    const uint16_t embedded = static_cast<uint16_t>(pkt[pkt.size() - 2]) |
                              static_cast<uint16_t>(pkt[pkt.size() - 1] << 8);
    if (computed != embedded) {
        return InspectResult::Invalid;
    }

    const uint8_t ver_type = r.read_u8();
    (void)r.read_u8();
    out_pod_id = r.read_u16();
    out_wire_ver = static_cast<uint8_t>((ver_type >> 4) & 0x0FU);
    if (out_wire_ver != kWireVersion) {
        return InspectResult::VersionMismatch;
    }

    const uint8_t t = static_cast<uint8_t>(ver_type & 0x0FU);
    if (t < static_cast<uint8_t>(PacketType::StateSync) || t > static_cast<uint8_t>(PacketType::SeatProfile)) {
        return InspectResult::Invalid;
    }
    out_type = static_cast<PacketType>(t);
    return InspectResult::Ok;
}

bool peek_packet_type(std::span<const uint8_t> pkt, PacketType& out_type, uint16_t& out_pod_id) {
    uint8_t ver = 0;
    return inspect_packet(pkt, out_type, out_pod_id, ver) == InspectResult::Ok;
}

} // namespace wire
