#include "core/match_checkpoint.hpp"

#include <algorithm>
#include <cstring>

namespace core {

namespace {

constexpr uint32_t kCkptMagic = 0x434B5054U; // 'CKPT'
constexpr uint8_t kCkptSchemaVersion = 1U;

uint16_t calc_crc16_ccitt(std::span<const uint8_t> data) {
    uint16_t crc = 0xFFFFU;
    for (uint8_t byte : data) {
        crc ^= static_cast<uint16_t>(byte) << 8;
        for (int i = 0; i < 8; ++i) {
            if ((crc & 0x8000U) != 0U) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021U);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

void write_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFU);
}

void write_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFU);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFU);
}

uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

size_t encode_match_checkpoint_blob(uint16_t pod_id,
                                    std::span<const uint8_t> state_pkt,
                                    const SeatProfile profiles[kMaxSeats],
                                    std::span<uint8_t> out_buf) {
    if (out_buf.size() < kMatchCheckpointBlobSize || state_pkt.empty() ||
        state_pkt.size() > kMatchCheckpointStateSize) {
        return 0;
    }
    std::fill_n(out_buf.data(), kMatchCheckpointBlobSize, 0U);
    uint8_t* b = out_buf.data();
    size_t pos = 0;

    // Header (12 B)
    write_le32(b + pos, kCkptMagic); pos += 4;
    b[pos++] = kCkptSchemaVersion;
    b[pos++] = 0U;
    write_le16(b + pos, pod_id); pos += 2;
    write_le16(b + pos, static_cast<uint16_t>(state_pkt.size())); pos += 2;
    write_le16(b + pos, 0U); pos += 2;

    // Serialized StateSyncPacket (250 B)
    std::memcpy(b + pos, state_pkt.data(), state_pkt.size());
    pos += kMatchCheckpointStateSize;

    // SeatProfile[6] (6 * 42 = 252 B)
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        const SeatProfile& sp = (profiles != nullptr) ? profiles[s] : SeatProfile{};
        write_le32(b + pos, sp.owner_node_id); pos += 4;
        b[pos++] = sp.profile_rev;
        b[pos++] = static_cast<uint8_t>(
            (sp.is_ephemeral_guest ? 0x01U : 0x00U) |
            (sp.partner_enabled ? 0x02U : 0x00U) |
            (sp.auto_cmdr_life ? 0x04U : 0x00U));
        b[pos++] = (sp.preferred_color_id < kMaxPaletteColors) ? sp.preferred_color_id : kAutoColorId;
        b[pos++] = static_cast<uint8_t>(sp.mana_mask & 0x3FU);
        b[pos++] = static_cast<uint8_t>(sp.default_counter_focus);

        char nick[13]{};
        char tag[5]{};
        char deck[17]{};
        sanitize_ascii_field(sp.nickname, nick, 12, false);
        sanitize_ascii_field(sp.arc_tag, tag, 4, true);
        sanitize_ascii_field(sp.deck_name, deck, 16, false);
        std::memcpy(b + pos, nick, 12); pos += 12;
        std::memcpy(b + pos, tag, 4); pos += 4;
        std::memcpy(b + pos, deck, 16); pos += 16;
        b[pos++] = 0U;
    }

    // Remaining 4 bytes reserved zero, CRC16-CCITT at 518..519
    const uint16_t crc = calc_crc16_ccitt({b, kMatchCheckpointBlobSize - 2});
    write_le16(b + (kMatchCheckpointBlobSize - 2), crc);
    return kMatchCheckpointBlobSize;
}

bool decode_match_checkpoint_blob(std::span<const uint8_t> blob,
                                  uint16_t expected_pod_id,
                                  std::span<uint8_t> out_state_pkt,
                                  size_t& out_state_len,
                                  SeatProfile out_profiles[kMaxSeats]) {
    out_state_len = 0;
    if (blob.size() < kMatchCheckpointBlobSize || out_state_pkt.size() < kMatchCheckpointStateSize) {
        return false;
    }
    const uint8_t* b = blob.data();
    const uint16_t computed = calc_crc16_ccitt({b, kMatchCheckpointBlobSize - 2});
    const uint16_t embedded = read_le16(b + (kMatchCheckpointBlobSize - 2));
    if (computed != embedded) {
        return false;
    }
    if (read_le32(b) != kCkptMagic || b[4] != kCkptSchemaVersion) {
        return false;
    }
    const uint16_t pod_id = read_le16(b + 6);
    if (pod_id != expected_pod_id) {
        return false;
    }
    const uint16_t state_len = read_le16(b + 8);
    if (state_len == 0 || state_len > kMatchCheckpointStateSize || state_len > out_state_pkt.size()) {
        return false;
    }

    std::memcpy(out_state_pkt.data(), b + 12, state_len);
    out_state_len = state_len;

    if (out_profiles != nullptr) {
        size_t pos = 12 + kMatchCheckpointStateSize;
        for (uint8_t s = 0; s < kMaxSeats; ++s) {
            SeatProfile& sp = out_profiles[s];
            sp = SeatProfile{};
            sp.owner_node_id = read_le32(b + pos); pos += 4;
            sp.profile_rev = b[pos++];
            const uint8_t flags = b[pos++];
            sp.is_ephemeral_guest = (flags & 0x01U) != 0U;
            sp.partner_enabled = (flags & 0x02U) != 0U;
            sp.auto_cmdr_life = (flags & 0x04U) != 0U;
            const uint8_t col = b[pos++];
            sp.preferred_color_id = (col < kMaxPaletteColors) ? col : kAutoColorId;
            sp.mana_mask = static_cast<uint8_t>(b[pos++] & 0x3FU);
            const uint8_t fk = b[pos++];
            sp.default_counter_focus = (fk <= static_cast<uint8_t>(FieldKind::DayNight))
                                           ? static_cast<FieldKind>(fk)
                                           : FieldKind::Poison;

            char raw_nick[13]{};
            char raw_tag[5]{};
            char raw_deck[17]{};
            std::memcpy(raw_nick, b + pos, 12); pos += 12;
            std::memcpy(raw_tag, b + pos, 4); pos += 4;
            std::memcpy(raw_deck, b + pos, 16); pos += 16;
            sanitize_ascii_field(raw_nick, sp.nickname, 12, false);
            sanitize_ascii_field(raw_tag, sp.arc_tag, 4, true);
            if (sp.arc_tag[0] == '\0' && sp.nickname[0] != '\0') {
                derive_arc_tag(sp.nickname, sp.arc_tag);
            }
            sanitize_ascii_field(raw_deck, sp.deck_name, 16, false);
            ++pos; // reserved
        }
    }
    return true;
}

bool is_checkpoint_non_trivial(const StateSnapshot& snap) {
    if (snap.game_epoch == 0) {
        return false;
    }
    if (snap.game_epoch > 1 ||
        snap.monarch.seat != kNoSeat ||
        snap.initiative.seat != kNoSeat ||
        snap.turn.active_seat != 0 ||
        snap.live_turn_elapsed_sec > 0 ||
        snap.storm.count > 0 ||
        snap.day_night.state != DayNight::None) {
        return true;
    }
    const int16_t start_life = normalize_starting_life(snap.table_cfg.starting_life);
    const uint8_t sc = std::clamp(snap.table_cfg.seat_count, kMinSeats, kMaxSeats);
    if (sc != kDefaultSeats || start_life != kDefaultStartingLife) {
        return true;
    }
    for (uint8_t s = 0; s < sc; ++s) {
        if (snap.life[s].value != start_life) {
            return true;
        }
        const auto& c = snap.counters[s];
        if (c.poison > 0 || c.energy > 0 || c.rad > 0 || c.experience > 0 ||
            c.tax_primary_steps > 0 || c.tax_partner_steps > 0 ||
            c.ring_tier > 0 || c.speed > 0 || c.citys_blessing || c.is_ko) {
            return true;
        }
        for (uint8_t src = 0; src < sc; ++src) {
            if (snap.cmd_dmg[s][src].primary > 0 || snap.cmd_dmg[s][src].partner > 0) {
                return true;
            }
        }
    }
    return false;
}

} // namespace core
