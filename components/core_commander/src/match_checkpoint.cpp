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
} // namespace core
