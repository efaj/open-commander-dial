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

void CommanderEngine::set_local_focus(uint8_t seat, FieldKind field) {
    local_focus_seat_ = (seat < kMaxSeats) ? seat : 0x0FU;
    local_focus_field_ = field;
}

void CommanderEngine::reset_registers(uint8_t seat_count, int16_t starting_life) {
    const uint8_t clamped_seats = std::clamp(seat_count, kMinSeats, kMaxSeats);
    const int16_t clamped_life = normalize_starting_life(starting_life);

    table_cfg_.seat_count = clamped_seats;
    table_cfg_.starting_life = clamped_life;
    table_cfg_.stamp = 0;

    monarch_ = FlagSeatRegister{kNoSeat, 0};
    initiative_ = FlagSeatRegister{kNoSeat, 0};
    turn_ = TurnRegister{0, false, 0, 0, 0};
    storm_ = StormRegister{0, 0};
    day_night_ = DayNightRegister{DayNight::None, 0};
    rng_ = TableRngRegister{0, RngKind::None, 0, 0};

    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        life_[s] = LifeRegister{clamped_life, 0};
        counters_[s] = CountersRegister{};
        life_previews_[s] = DeltaPreview{};
        for (uint8_t src = 0; src < kMaxSeats; ++src) {
            cmd_dmg_[s][src] = CmdDmgRegister{0, 0, 0};
        }
    }
    lethal_suppressed_mask_ = 0;
    victory_winner_seat_ = kNoSeat;
    victory_latched_ = false;
    victory_dismissed_ = false;
    clear_all_gestures();
}

void CommanderEngine::ensure_active_epoch() {
    if (game_epoch_ == 0) {
        game_epoch_ = 1;
    }
}

uint16_t CommanderEngine::next_stamp(uint16_t current_stamp) {
    const uint16_t cur_seq = stamp_seq(current_stamp);
    const uint16_t next = (cur_seq == 0 || cur_seq >= kMaxStampSeq)
                              ? 1U
                              : static_cast<uint16_t>(cur_seq + 1U);
    return pack_stamp(next, writer_slot_);
}

int32_t CommanderEngine::clamp_field_value(FieldKind kind, int32_t raw) const {
    switch (kind) {
        case FieldKind::Life:
            return std::clamp<int32_t>(raw, kMinLife, kMaxLife);
        case FieldKind::CmdPrimary:
        case FieldKind::CmdPartner:
            return std::clamp<int32_t>(raw, 0, 255);
        case FieldKind::TaxPrimary:
        case FieldKind::TaxPartner:
            return std::clamp<int32_t>(raw, 0, 15);
        case FieldKind::Poison:
        case FieldKind::Rad:
            return std::clamp<int32_t>(raw, 0, 31);
        case FieldKind::Energy:
            return std::clamp<int32_t>(raw, 0, 127);
        case FieldKind::Experience:
        case FieldKind::Storm:
            return std::clamp<int32_t>(raw, 0, 63);
        case FieldKind::RingTier:
        case FieldKind::Speed:
            return std::clamp<int32_t>(raw, 0, 4);
        default:
            return raw;
    }
}

int32_t CommanderEngine::read_field_value(FieldKind kind, uint8_t seat, uint8_t sub) const {
    if (kind == FieldKind::Storm) {
        return storm_.count;
    }
    if (seat >= kMaxSeats || sub >= kMaxSeats) {
        return 0;
    }
    switch (kind) {
        case FieldKind::Life:
            return life_[seat].value;
        case FieldKind::CmdPrimary:
            return cmd_dmg_[seat][sub].primary;
        case FieldKind::CmdPartner:
            return cmd_dmg_[seat][sub].partner;
        case FieldKind::TaxPrimary:
            return counters_[seat].tax_primary_steps;
        case FieldKind::TaxPartner:
            return counters_[seat].tax_partner_steps;
        case FieldKind::Poison:
            return counters_[seat].poison;
        case FieldKind::Energy:
            return counters_[seat].energy;
        case FieldKind::Rad:
            return counters_[seat].rad;
        case FieldKind::Experience:
            return counters_[seat].experience;
        case FieldKind::RingTier:
            return counters_[seat].ring_tier;
        case FieldKind::Speed:
            return counters_[seat].speed;
        default:
            return 0;
    }
}

void CommanderEngine::write_field_value(FieldKind kind, uint8_t seat, uint8_t sub, int32_t value) {
    const int32_t clamped = clamp_field_value(kind, value);
    if (kind == FieldKind::Storm) {
        storm_.count = static_cast<uint8_t>(clamped);
        storm_.stamp = next_stamp(storm_.stamp);
        return;
    }
    if (seat >= kMaxSeats || sub >= kMaxSeats) {
        return;
    }
    switch (kind) {
        case FieldKind::Life:
            life_[seat].value = static_cast<int16_t>(clamped);
            life_[seat].stamp = next_stamp(life_[seat].stamp);
            break;
        case FieldKind::CmdPrimary:
            cmd_dmg_[seat][sub].primary = static_cast<uint8_t>(clamped);
            cmd_dmg_[seat][sub].stamp = next_stamp(cmd_dmg_[seat][sub].stamp);
            break;
        case FieldKind::CmdPartner:
            cmd_dmg_[seat][sub].partner = static_cast<uint8_t>(clamped);
            cmd_dmg_[seat][sub].stamp = next_stamp(cmd_dmg_[seat][sub].stamp);
            break;
        case FieldKind::TaxPrimary:
            counters_[seat].tax_primary_steps = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::TaxPartner:
            counters_[seat].tax_partner_steps = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::Poison:
            counters_[seat].poison = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::Energy:
            counters_[seat].energy = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::Rad:
            counters_[seat].rad = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::Experience:
            counters_[seat].experience = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::RingTier:
            counters_[seat].ring_tier = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        case FieldKind::Speed:
            counters_[seat].speed = static_cast<uint8_t>(clamped);
            counters_[seat].stamp = next_stamp(counters_[seat].stamp);
            break;
        default:
            break;
    }
}

void CommanderEngine::log_field_coalesced(FieldKind kind, uint8_t seat, uint8_t sub,
                                            int32_t prev_val, int32_t new_val, uint64_t now_ms) {
    if (event_log_ == nullptr || prev_val == new_val) {
        return;
    }
    switch (kind) {
        case FieldKind::Life:
            event_log_->record_coalesced(LogEventKind::LifeChange, seat, 0,
                                         static_cast<int16_t>(prev_val), static_cast<int16_t>(new_val), now_ms);
            break;
        case FieldKind::CmdPrimary:
        case FieldKind::CmdPartner: {
            const uint8_t aux = static_cast<uint8_t>((sub & 0x7FU) | (kind == FieldKind::CmdPartner ? 0x80U : 0x00U));
            event_log_->record_coalesced(LogEventKind::CmdrDamage, seat, aux,
                                         static_cast<int16_t>(prev_val), static_cast<int16_t>(new_val), now_ms);
            break;
        }
        case FieldKind::Storm:
            event_log_->record_coalesced(LogEventKind::CounterChange, kNoSeat, static_cast<uint8_t>(FieldKind::Storm),
                                         static_cast<int16_t>(prev_val), static_cast<int16_t>(new_val), now_ms);
            break;
        case FieldKind::TaxPrimary:
        case FieldKind::TaxPartner:
        case FieldKind::Poison:
        case FieldKind::Energy:
        case FieldKind::Rad:
        case FieldKind::Experience:
        case FieldKind::RingTier:
        case FieldKind::Speed:
            event_log_->record_coalesced(LogEventKind::CounterChange, seat, static_cast<uint8_t>(kind),
                                         static_cast<int16_t>(prev_val), static_cast<int16_t>(new_val), now_ms);
            break;
        default:
            break;
    }
}
} // namespace core
