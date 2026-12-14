#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace core {

inline constexpr uint8_t kMaxSeats = 6;
inline constexpr uint8_t kMinSeats = 2;
inline constexpr uint8_t kDefaultSeats = 4;
inline constexpr int16_t kDefaultStartingLife = 40;
inline constexpr uint8_t kMaxWriters = 8;
inline constexpr uint8_t kNoSeat = 0xFF;
inline constexpr uint8_t kLethalCmdrDamage = 21;
inline constexpr uint8_t kLethalPoison = 10;

inline constexpr uint8_t kMaxPaletteColors = 8;
inline constexpr uint8_t kAutoColorId = 0xFF;
inline constexpr uint8_t kMaxDeckPresets = 6;
inline constexpr size_t kOwnerConfigBlobSize = 184;

// Curated high-contrast 8-color tabletop palette
inline constexpr uint32_t kSeatPaletteHex[kMaxPaletteColors] = {
    0xF43F5EU, // 0: Coral Red
    0x10B981U, // 1: Emerald
    0x38BDF8U, // 2: Sky Blue
    0xF59E0BU, // 3: Gold Amber
    0xA855F7U, // 4: Violet
    0x06B6D4U, // 5: Cyan
    0xEC4899U, // 6: Rose Pink
    0x84CC16U  // 7: Lime
};

inline constexpr uint8_t kManaW = 1U << 0;
inline constexpr uint8_t kManaU = 1U << 1;
inline constexpr uint8_t kManaB = 1U << 2;
inline constexpr uint8_t kManaR = 1U << 3;
inline constexpr uint8_t kManaG = 1U << 4;
inline constexpr uint8_t kManaC = 1U << 5;

inline constexpr uint16_t kMaxStampSeq = 0x1FFFU;  // 13-bit Lamport seq (0..8191)

inline constexpr uint64_t kGestureLockMs = 750;
inline constexpr uint64_t kDeltaPreviewMs = 4000;
inline constexpr uint64_t kIdleRevertMs = 5500;
inline constexpr uint64_t kQrIdleRevertMs = 30000;
inline constexpr uint64_t kBroadcastThrottleMs = 30;
inline constexpr uint64_t kBeaconIntervalMs = 500;
inline constexpr uint64_t kHostTimeoutMs = 2000;

constexpr uint16_t pack_stamp(uint16_t seq, uint8_t writer_slot) {
    return static_cast<uint16_t>(((seq & kMaxStampSeq) << 3) | (writer_slot & 0x07U));
}

constexpr uint16_t stamp_seq(uint16_t stamp) {
    return static_cast<uint16_t>((stamp >> 3) & kMaxStampSeq);
}

constexpr uint8_t stamp_writer(uint16_t stamp) {
    return static_cast<uint8_t>(stamp & 0x07U);
}

// RFC-1982 13-bit modular half-space comparison (0 = untouched initial state; 1..8191 wraps 8191 -> 1)
constexpr bool seq_is_newer(uint16_t a, uint16_t b) {
    if (a == b) return false;
    if (b == 0) return true;
    if (a == 0) return false;
    const uint16_t diff = static_cast<uint16_t>((a - b) & kMaxStampSeq);
    if (diff == 4096U) return a > b;
    return diff < 4096U;
}

constexpr int stamp_compare(uint16_t a, uint16_t b) {
    const uint16_t sa = stamp_seq(a);
    const uint16_t sb = stamp_seq(b);
    if (sa != sb) {
        return seq_is_newer(sa, sb) ? 1 : -1;
    }
    const uint8_t wa = stamp_writer(a);
    const uint8_t wb = stamp_writer(b);
    if (wa != wb) {
        return (wa > wb) ? 1 : -1;
    }
    return 0;
}

constexpr int16_t normalize_starting_life(int16_t raw) {
    if (raw <= 22) return 20;
    if (raw <= 27) return 25;
    if (raw <= 34) return 30;
    return 40;
}

constexpr uint8_t starting_life_to_code(int16_t life) {
    const int16_t norm = normalize_starting_life(life);
    if (norm == 20) return 1;
    if (norm == 25) return 2;
    if (norm == 30) return 3;
    return 0;  // 40
}

constexpr int16_t code_to_starting_life(uint8_t code) {
    switch (code & 0x03U) {
        case 1: return 20;
        case 2: return 25;
        case 3: return 30;
        default: return 40;
    }
}

// Spread offline SoftAP/ESP-NOW pods across the 3 non-overlapping 2.4 GHz channels (1, 6, 11).
// Public pod_id == 0 remains on Channel 6 for backward compatibility.
constexpr uint8_t offline_channel_for_pod(uint16_t pod_id) {
    constexpr uint8_t kChannels[3] = {6, 1, 11};
    return kChannels[pod_id % 3U];
}

struct ObservedPod {
    uint32_t last_seen_sec{0};
    uint16_t pod_id{0};
    uint8_t wifi_channel{0};
    uint8_t active{0};
};
} // namespace core
