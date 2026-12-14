#include "posix_ws_server.hpp"
#include "web/json_bridge.hpp"
#include "web/web_assets.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

namespace sim {

namespace {

// Minimal RFC 3174 SHA-1 for RFC 6455 WebSocket handshake
struct Sha1 {
    uint32_t h[5]{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    uint64_t len{0};
    uint8_t buf[64]{};
    size_t idx{0};

    static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

    void transform(const uint8_t blk[64]) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) |
                   (uint32_t(blk[i * 4 + 2]) << 8) | uint32_t(blk[i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999U; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1U; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6U; }
            const uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void update(const uint8_t* data, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            buf[idx++] = data[i];
            len += 8;
            if (idx == 64) { transform(buf); idx = 0; }
        }
    }

    void finish(uint8_t out[20]) {
        buf[idx++] = 0x80;
        if (idx > 56) {
            while (idx < 64) buf[idx++] = 0;
            transform(buf);
            idx = 0;
        }
        while (idx < 56) buf[idx++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf[idx++] = static_cast<uint8_t>((len >> (i * 8)) & 0xFFU);
        }
        transform(buf);
        for (int i = 0; i < 5; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24) & 0xFFU);
            out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFU);
            out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFU);
            out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFU);
        }
    }
};

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0U;
        const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0U;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(triple >> 18) & 0x3FU]);
        out.push_back(kTbl[(triple >> 12) & 0x3FU]);
        out.push_back((i + 1 < len) ? kTbl[(triple >> 6) & 0x3FU] : '=');
        out.push_back((i + 2 < len) ? kTbl[triple & 0x3FU] : '=');
    }
    return out;
}

std::string ws_accept_key(std::string_view client_key) {
    static constexpr char kGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    Sha1 sha;
    sha.update(reinterpret_cast<const uint8_t*>(client_key.data()), client_key.size());
    sha.update(reinterpret_cast<const uint8_t*>(kGuid), sizeof(kGuid) - 1);
    uint8_t digest[20]{};
    sha.finish(digest);
    return base64_encode(digest, 20);
}
} // namespace
} // namespace sim
