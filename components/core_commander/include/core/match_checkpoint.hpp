#pragma once

#include "core/commander_types.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace core {

inline constexpr size_t kMatchCheckpointStateSize = 250;
inline constexpr size_t kMatchCheckpointBlobSize = 520;

size_t encode_match_checkpoint_blob(uint16_t pod_id,
                                    std::span<const uint8_t> state_pkt,
                                    const SeatProfile profiles[kMaxSeats],
                                    std::span<uint8_t> out_buf);

bool decode_match_checkpoint_blob(std::span<const uint8_t> blob,
                                  uint16_t expected_pod_id,
                                  std::span<uint8_t> out_state_pkt,
                                  size_t& out_state_len,
                                  SeatProfile out_profiles[kMaxSeats]);

bool is_checkpoint_non_trivial(const StateSnapshot& snap);

} // namespace core
