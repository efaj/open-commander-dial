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

bool extract_json_str(std::string_view json, std::string_view key, char* out, size_t cap) {
    char pat[48];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) return false;

    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) return false;
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) {
        ++p;
    }
    if (p >= json.size() || json[p] != '"') return false;
    ++p;
    size_t out_i = 0;
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) {
            ++p;
        }
        if (out_i + 1 < cap) {
            out[out_i++] = json[p];
        }
        ++p;
    }
    out[out_i] = '\0';
    return p < json.size();
}

bool extract_json_u32(std::string_view json, std::string_view key, uint32_t& out) {
    char pat[48];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) return false;

    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) return false;
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) {
        ++p;
    }
    if (p >= json.size() || json[p] < '0' || json[p] > '9') return false;
    uint64_t acc = 0;
    while (p < json.size() && json[p] >= '0' && json[p] <= '9') {
        acc = acc * 10ULL + static_cast<uint64_t>(json[p] - '0');
        if (acc > 0xFFFFFFFFULL) return false;
        ++p;
    }
    out = static_cast<uint32_t>(acc);
    return true;
}

bool extract_json_object_slice(std::string_view json, std::string_view key, std::string_view& out_obj) {
    char pat[48];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) return false;

    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) return false;
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) {
        ++p;
    }
    if (p >= json.size() || json[p] != '{') return false;

    int depth = 0;
    bool in_str = false;
    for (size_t i = p; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"' && (i == 0 || json[i - 1] != '\\')) {
            in_str = !in_str;
        } else if (!in_str) {
            if (c == '{') {
                ++depth;
            } else if (c == '}') {
                --depth;
                if (depth == 0) {
                    out_obj = json.substr(p, i - p + 1U);
                    return true;
                }
            }
        }
    }
    return false;
}

bool is_valid_sha256_hex(std::string_view hex) {
    if (hex.size() != 64U) return false;
    for (char c : hex) {
        const bool ok = (c >= '0' && c <= '9') ||
                        (c >= 'a' && c <= 'f') ||
                        (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

constexpr uint32_t kSha256K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

} // namespace
} // namespace core
