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
} // namespace core
