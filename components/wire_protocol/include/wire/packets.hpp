#pragma once

#include "core/commander_types.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace wire {

inline constexpr size_t kMaxWirePacketSize = 250;  // ESP-NOW v1.0 ESP_NOW_MAX_DATA_LEN hard cap
inline constexpr uint16_t kWireMagic = 0x4344U;     // 'CD'
inline constexpr uint8_t kWireVersion = 1;

enum class PacketType : uint8_t {
    StateSync = 1,
    Beacon = 2,
    Hello = 3,
    SeatProfile = 4
};

inline constexpr size_t kHeaderSize = 14;
inline constexpr size_t kStateSyncPacketSize = 250;
inline constexpr size_t kBeaconPacketSize = 66;
inline constexpr size_t kHelloPacketSize = 18;
inline constexpr size_t kSeatProfilePacketSize = 58;

static_assert(kStateSyncPacketSize <= kMaxWirePacketSize, "StateSyncPacket exceeds 250B ESP-NOW v1.0 cap");
static_assert(kBeaconPacketSize <= kMaxWirePacketSize, "BeaconPacket exceeds 250B ESP-NOW v1.0 cap");
static_assert(kHelloPacketSize <= kMaxWirePacketSize, "HelloPacket exceeds 250B ESP-NOW v1.0 cap");
static_assert(kSeatProfilePacketSize <= kMaxWirePacketSize, "SeatProfilePacket exceeds 250B ESP-NOW v1.0 cap");

struct SeatProfileWireMsg {
    uint16_t pod_id{0};
    uint16_t game_epoch{0};
    uint32_t sender_node_id{0};
    uint8_t writer_slot{0};
    bool sender_is_host{false};
    uint8_t seat_index{0};
    core::SeatProfile profile{};
};

size_t encode_state_sync(const core::StateSnapshot& snap, std::span<uint8_t> out_buf);
bool decode_state_sync(std::span<const uint8_t> pkt, core::StateSnapshot& out_snap);

size_t encode_beacon(const core::BeaconInfo& beacon, std::span<uint8_t> out_buf);
bool decode_beacon(std::span<const uint8_t> pkt, core::BeaconInfo& out_beacon);

size_t encode_hello(const core::HelloInfo& hello, std::span<uint8_t> out_buf);
bool decode_hello(std::span<const uint8_t> pkt, core::HelloInfo& out_hello);

size_t encode_seat_profile(const SeatProfileWireMsg& msg, std::span<uint8_t> out_buf);
bool decode_seat_profile(std::span<const uint8_t> pkt, SeatProfileWireMsg& out_msg);

enum class InspectResult : uint8_t {
    Ok = 0,
    VersionMismatch = 1,
    Invalid = 2
};

InspectResult inspect_packet(std::span<const uint8_t> pkt,
                             PacketType& out_type,
                             uint16_t& out_pod_id,
                             uint8_t& out_wire_ver);
bool peek_packet_type(std::span<const uint8_t> pkt, PacketType& out_type, uint16_t& out_pod_id);

} // namespace wire
