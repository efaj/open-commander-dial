#include "core/commander_engine.hpp"

#include <algorithm>
#include <cstring>

namespace core {

namespace {

constexpr int32_t kMinLife = -999;
constexpr int32_t kMaxLife = 999;

template <typename T, typename LessTieFn>
bool merge_lww_register(T& local, const T& remote, LessTieFn&& remote_strictly_smaller_val) {
    const int cmp = stamp_compare(remote.stamp, local.stamp);
    if (cmp > 0) {
        local = remote;
        return true;
    }
    if (cmp == 0 && remote_strictly_smaller_val(remote, local)) {
        local = remote;
        return true;
    }
    return false;
}

uint16_t next_nonzero_epoch(uint16_t cur) {
    return (cur == 0xFFFFU) ? 1U : static_cast<uint16_t>(cur + 1U);
}

} // namespace

void CommanderEngine::init(uint32_t node_id, uint8_t home_seat, uint16_t pod_id, bool start_as_host, uint64_t now_ms) {
    node_id_ = (node_id == 0) ? 1U : node_id;
    home_seat_ = (home_seat < kMaxSeats) ? home_seat : 0U;
    pod_id_ = pod_id;
    is_host_ = start_as_host;
    writer_slot_ = 0;
    game_epoch_ = start_as_host ? 1U : 0U;
    max_observed_seq_ = 0;
    dirty_sync_ = start_as_host;
    need_hello_request_ = false;
    dirty_profile_mask_ = 0;
    lethal_suppressed_mask_ = 0;
    victory_winner_seat_ = kNoSeat;
    victory_latched_ = false;
    victory_dismissed_ = false;
    checkpoint_dirty_ = false;
    resume_pending_ = false;
    resume_decision_ = 0;
    proto_mismatch_ = ProtocolMismatchState{};
    local_focus_seat_ = home_seat_;
    local_focus_field_ = FieldKind::Life;
    local_turn_anchor_ms_ = now_ms;
    host_last_seen_ms_ = now_ms;
    last_sync_tx_ms_ = 0;
    last_beacon_tx_ms_ = 0;
    last_hello_tx_ms_ = 0;

    owner_cfg_ = DeviceOwnerConfig{};
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        seat_profiles_[s] = SeatProfile{};
        effective_color_id_[s] = s;
    }

    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        slot_leases_[i] = 0;
        slot_home_seat_[i] = kNoSeat;
        peers_[i] = PeerPresence{};
    }
    if (is_host_) {
        slot_leases_[0] = node_id_;
        slot_home_seat_[0] = home_seat_;
    } else {
        // Fallback deterministic slot until Host Beacon assigns a lease
        writer_slot_ = static_cast<uint8_t>(1U + (node_id_ % (kMaxWriters - 1U)));
    }
    update_peer_presence(node_id_, home_seat_, local_focus_seat_, local_focus_field_, now_ms);
    reset_registers(kDefaultSeats, kDefaultStartingLife);
    (void)load_owner_from_nvs(now_ms);
    if (event_log_ != nullptr) {
        event_log_->clear(now_ms);
    }
}

void CommanderEngine::set_pod_id(uint16_t pod_id, uint64_t now_ms) {
    if (pod_id_ == pod_id) {
        return;
    }
    pod_id_ = pod_id;
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        slot_leases_[i] = 0;
        slot_home_seat_[i] = kNoSeat;
        peers_[i] = PeerPresence{};
    }
    if (is_host_) {
        writer_slot_ = 0;
        slot_leases_[0] = node_id_;
        slot_home_seat_[0] = home_seat_;
    } else {
        writer_slot_ = static_cast<uint8_t>(1U + (node_id_ % (kMaxWriters - 1U)));
    }
    update_peer_presence(node_id_, home_seat_, local_focus_seat_, local_focus_field_, now_ms);
    host_last_seen_ms_ = now_ms;
    dirty_sync_ = true;
}

void CommanderEngine::set_home_seat(uint8_t seat) {
    if (seat >= kMaxSeats) {
        return;
    }
    const uint8_t old_seat = home_seat_;
    home_seat_ = seat;
    if (writer_slot_ < kMaxWriters && slot_leases_[writer_slot_] == node_id_) {
        slot_home_seat_[writer_slot_] = home_seat_;
    }
    if (seat != old_seat) {
        if (seat_profiles_[old_seat].owner_node_id == node_id_) {
            seat_profiles_[old_seat] = SeatProfile{};
        }
        project_owner_to_seat(local_turn_anchor_ms_, false);
    }
}
} // namespace core
