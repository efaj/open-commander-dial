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

enum class FieldKind : uint8_t {
    None = 0,
    Life = 1,
    CmdPrimary = 2,
    CmdPartner = 3,
    TaxPrimary = 4,
    TaxPartner = 5,
    Poison = 6,
    Energy = 7,
    Rad = 8,
    Experience = 9,
    Monarch = 10,
    Initiative = 11,
    Turn = 12,
    RingTier = 13,
    Speed = 14,
    Storm = 15,
    CitysBlessing = 16,
    DayNight = 17
};

enum class DayNight : uint8_t {
    None = 0,
    Day = 1,
    Night = 2
};

enum class RngKind : uint8_t {
    None = 0,
    Coin = 1,
    D6 = 2,
    D20 = 3,
    FirstPlayer = 4
};

using CounterKind = FieldKind;

enum class ThemeStyle : uint8_t {
    OledBlack = 0,
    ManaRadialGlow = 1,
    ChronoTickRing = 2
};

enum class ScreenRotation : uint8_t {
    Rot0 = 0,
    Rot90 = 1,
    Rot180 = 2,
    Rot270 = 3
};

enum class HapticLevel : uint8_t {
    Off = 0,
    LightTick = 1,
    CrispDetent = 2
};

struct ThemeConfig {
    ThemeStyle style{ThemeStyle::OledBlack};
    bool ambient_turn_pulse{false};
};

struct DeckPreset {
    bool used{false};
    char deck_name[17]{};
    uint8_t mana_mask{0};
    bool partner_enabled{false};
    bool auto_cmdr_life{true};
    CounterKind default_counter_focus{FieldKind::Poison};
};

struct IdleDimConfig {
    uint8_t active_brightness_pct{85};
    uint8_t dim_brightness_pct{15};
    uint16_t dim_timeout_sec{60};
};

struct RotaryPrefs {
    bool invert_direction{false};
    bool fast_spin_accel{false};
};

struct HardwarePrefs {
    ScreenRotation rotation{ScreenRotation::Rot0};
    IdleDimConfig dim{};
    HapticLevel haptic_level{HapticLevel::CrispDetent};
    bool turn_alert_haptic{true};
    RotaryPrefs rotary{};
    int16_t adc_trim_mv{0};
};

struct DeviceOwnerConfig {
    char nickname[13]{};
    char arc_tag[5]{};
    uint8_t preferred_color_id{kAutoColorId};
    uint8_t profile_rev{1};
    ThemeConfig theme{};
    std::array<DeckPreset, kMaxDeckPresets> decks{};
    int8_t active_deck_slot{-1};
    HardwarePrefs hw{};
};

struct SeatProfile {
    uint32_t owner_node_id{0};
    uint8_t profile_rev{0};
    bool is_ephemeral_guest{false};
    bool partner_enabled{false};
    bool auto_cmdr_life{true};
    uint8_t preferred_color_id{kAutoColorId};
    uint8_t mana_mask{0};
    CounterKind default_counter_focus{FieldKind::Poison};
    char nickname[13]{};
    char arc_tag[5]{};
    char deck_name[17]{};
};

void sanitize_ascii_field(const char* src, char* dst, size_t max_chars, bool uppercase);
void derive_arc_tag(const char* nickname, char out_tag[5]);
size_t encode_owner_config_blob(const DeviceOwnerConfig& cfg, std::span<uint8_t> out_buf);
bool decode_owner_config_blob(std::span<const uint8_t> blob, DeviceOwnerConfig& out_cfg);

struct LifeRegister {
    int16_t value{kDefaultStartingLife};
    uint16_t stamp{0};
};

struct CountersRegister {
    uint8_t tax_primary_steps{0};  // 0..15 (+0..+30 mana)
    uint8_t tax_partner_steps{0};  // 0..15 (+0..+30 mana)
    uint8_t poison{0};             // 0..31
    bool auto_cmdr_life_sub{true};
    bool has_partner{false};
    bool citys_blessing{false};
    bool is_ko{false};
    uint8_t energy{0};             // 0..127
    uint8_t rad{0};                // 0..31
    uint8_t experience{0};         // 0..63
    uint8_t ring_tier{0};          // 0..4
    uint8_t speed{0};              // 0..4
    uint16_t stamp{0};
};

struct ProtocolMismatchState {
    bool active{false};
    bool dismissed{false};
    uint8_t remote_ver{0};
    bool remote_is_newer{false};
    uint64_t last_seen_ms{0};
};

struct CmdDmgRegister {
    uint8_t primary{0};
    uint8_t partner{0};
    uint16_t stamp{0};
};

struct TableConfigRegister {
    uint8_t seat_count{kDefaultSeats};
    int16_t starting_life{kDefaultStartingLife};
    uint16_t stamp{0};
};

struct FlagSeatRegister {
    uint8_t seat{kNoSeat};
    uint16_t stamp{0};
};

struct TurnRegister {
    uint8_t active_seat{0};
    bool is_paused{false};
    uint8_t picker_nonce{0};       // 0..31
    uint16_t base_elapsed_sec{0};
    uint16_t stamp{0};
};

struct StormRegister {
    uint8_t count{0};              // 0..63
    uint16_t stamp{0};
};

struct DayNightRegister {
    DayNight state{DayNight::None};
    uint16_t stamp{0};
};

struct TableRngRegister {
    uint8_t actor_seat{0};         // 0..5
    RngKind kind{RngKind::None};   // None, Coin, D6, D20, FirstPlayer
    uint8_t result{0};             // Coin: 0/1; D6: 1..6; D20: 1..20; FirstPlayer: 0..5
    uint16_t stamp{0};
};

struct GestureSlot {
    bool active{false};
    FieldKind kind{FieldKind::None};
    uint8_t seat{0};
    uint8_t sub{0};
    int32_t anchor_value{0};
    int32_t pending_delta{0};
    uint64_t last_input_ms{0};
};

struct DeltaPreview {
    int16_t delta{0};
    uint64_t last_edit_ms{0};
};

struct PeerPresence {
    uint32_t node_id{0};
    uint64_t last_seen_ms{0};
    uint8_t home_seat{kNoSeat};
    uint8_t focus_seat{0x0F};
    FieldKind focus_field{FieldKind::None};
};

struct StateSnapshot {
    uint16_t pod_id{0};
    uint16_t game_epoch{0};
    uint32_t sender_node_id{0};
    uint8_t writer_slot{0};
    bool sender_is_host{false};
    uint8_t focus_seat{0x0F};
    FieldKind focus_field{FieldKind::None};
    uint8_t seat_presence_mask{0};

    TableConfigRegister table_cfg{};
    FlagSeatRegister monarch{};
    FlagSeatRegister initiative{};
    TurnRegister turn{};
    uint16_t live_turn_elapsed_sec{0};
    StormRegister storm{};
    DayNightRegister day_night{};
    TableRngRegister rng{};

    LifeRegister life[kMaxSeats]{};
    CountersRegister counters[kMaxSeats]{};
    CmdDmgRegister cmd_dmg[kMaxSeats][kMaxSeats]{};
};

struct BeaconInfo {
    uint16_t pod_id{0};
    uint16_t game_epoch{0};
    uint32_t host_node_id{0};
    uint8_t writer_slot{0};
    uint8_t wifi_channel{6};
    uint8_t seat_presence_mask{0};
    uint16_t live_turn_elapsed_sec{0};
    uint32_t slot_leases[kMaxWriters]{};
    uint8_t slot_home_seat[kMaxWriters]{kNoSeat, kNoSeat, kNoSeat, kNoSeat,
                                       kNoSeat, kNoSeat, kNoSeat, kNoSeat};
    uint8_t seat_profile_rev[kMaxSeats]{};
};

struct HelloInfo {
    uint16_t pod_id{0};
    uint16_t game_epoch{0};
    uint32_t node_id{0};
    uint8_t preferred_seat{0};
    uint8_t capabilities_flags{0};
};

} // namespace core
