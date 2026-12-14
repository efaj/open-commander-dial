#include "core/commander_types.hpp"

#include <algorithm>
#include <cstring>

namespace core {

namespace {

constexpr uint32_t kOwnerBlobMagic = 0x4F574E52U; // 'OWNR'
constexpr uint8_t kOwnerBlobVersion = 1U;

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

bool is_alnum_ascii(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}

char to_upper_ascii(char ch) {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

} // namespace

void sanitize_ascii_field(const char* src, char* dst, size_t max_chars, bool uppercase) {
    if (dst == nullptr || max_chars == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out < max_chars; ++i) {
        char ch = src[i];
        if (ch < 0x20 || ch > 0x7E || ch == '"' || ch == '\\') {
            continue;
        }
        if (out == 0 && ch == ' ') {
            continue;
        }
        if (uppercase) {
            ch = to_upper_ascii(ch);
        }
        dst[out++] = ch;
    }
    while (out > 0 && dst[out - 1] == ' ') {
        --out;
    }
    dst[out] = '\0';
}

void derive_arc_tag(const char* nickname, char out_tag[5]) {
    if (out_tag == nullptr) {
        return;
    }
    out_tag[0] = '\0';
    if (nickname == nullptr) {
        return;
    }
    size_t out = 0;
    for (size_t i = 0; nickname[i] != '\0' && out < 4; ++i) {
        if (is_alnum_ascii(nickname[i])) {
            out_tag[out++] = to_upper_ascii(nickname[i]);
        }
    }
    out_tag[out] = '\0';
}

size_t encode_owner_config_blob(const DeviceOwnerConfig& cfg, std::span<uint8_t> out_buf) {
    if (out_buf.size() < kOwnerConfigBlobSize) {
        return 0;
    }
    std::fill_n(out_buf.data(), kOwnerConfigBlobSize, 0U);
    uint8_t* b = out_buf.data();
    size_t pos = 0;

    // Header (6 B)
    write_le32(b + pos, kOwnerBlobMagic); pos += 4;
    b[pos++] = kOwnerBlobVersion;
    b[pos++] = (cfg.profile_rev == 0) ? 1U : cfg.profile_rev;

    // Identity & Theme (20 B)
    char nick[13]{};
    char tag[5]{};
    sanitize_ascii_field(cfg.nickname, nick, 12, false);
    sanitize_ascii_field(cfg.arc_tag, tag, 4, true);
    if (tag[0] == '\0' && nick[0] != '\0') {
        derive_arc_tag(nick, tag);
    }
    std::memcpy(b + pos, nick, 12); pos += 12;
    std::memcpy(b + pos, tag, 4); pos += 4;
    b[pos++] = (cfg.preferred_color_id < kMaxPaletteColors) ? cfg.preferred_color_id : kAutoColorId;
    b[pos++] = static_cast<uint8_t>(cfg.theme.style);
    b[pos++] = cfg.theme.ambient_turn_pulse ? 0x01U : 0x00U;
    b[pos++] = static_cast<uint8_t>(cfg.active_deck_slot);

    // Hardware QoL (8 B)
    b[pos++] = static_cast<uint8_t>(cfg.hw.rotation);
    b[pos++] = std::clamp<uint8_t>(cfg.hw.dim.active_brightness_pct, 40U, 100U);
    b[pos++] = std::clamp<uint8_t>(cfg.hw.dim.dim_brightness_pct, 5U, 30U);
    write_le16(b + pos, cfg.hw.dim.dim_timeout_sec); pos += 2;
    b[pos++] = static_cast<uint8_t>(cfg.hw.haptic_level);
    b[pos++] = static_cast<uint8_t>(
        (cfg.hw.turn_alert_haptic ? 0x01U : 0x00U) |
        (cfg.hw.rotary.invert_direction ? 0x02U : 0x00U) |
        (cfg.hw.rotary.fast_spin_accel ? 0x04U : 0x00U));
    b[pos++] = 0U;

    // 6 Deck Presets (6 * 20 = 120 B)
    for (uint8_t i = 0; i < kMaxDeckPresets; ++i) {
        const DeckPreset& d = cfg.decks[i];
        char dname[17]{};
        sanitize_ascii_field(d.deck_name, dname, 16, false);
        b[pos++] = static_cast<uint8_t>(
            (d.used ? 0x01U : 0x00U) |
            (d.partner_enabled ? 0x02U : 0x00U) |
            (d.auto_cmdr_life ? 0x04U : 0x00U));
        b[pos++] = static_cast<uint8_t>(d.mana_mask & 0x3FU);
        b[pos++] = static_cast<uint8_t>(d.default_counter_focus);
        std::memcpy(b + pos, dname, 16); pos += 16;
        b[pos++] = 0U;
    }

    // Bytes 154..155: adc_trim_mv (int16 LE, -300..+300 mV)
    const int16_t clamped_trim = std::clamp<int16_t>(cfg.hw.adc_trim_mv, -300, 300);
    write_le16(b + pos, static_cast<uint16_t>(clamped_trim));
    pos += 2;

    // Bytes 156..181 reserved zero, trailing 2-byte CRC16-CCITT at 182..183
    const uint16_t crc = calc_crc16_ccitt({b, kOwnerConfigBlobSize - 2});
    write_le16(b + (kOwnerConfigBlobSize - 2), crc);
    return kOwnerConfigBlobSize;
}
} // namespace core
