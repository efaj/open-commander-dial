#include "core/ota_manifest.hpp"
#include "open_dial_version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace core {

namespace {

constexpr uint32_t kWifiBlobMagic = 0x574F5441U; // 'WOTA'
constexpr uint8_t kWifiBlobVersion = 1U;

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

void copy_fixed_cstr(const char* src, char* dst, size_t cap) {
    if (cap == 0) return;
    dst[0] = '\0';
    if (src == nullptr) return;
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out + 1 < cap; ++i) {
        const char ch = src[i];
        if (ch >= 0x20 && ch <= 0x7E) {
            dst[out++] = ch;
        }
    }
    dst[out] = '\0';
}

} // namespace
} // namespace core
