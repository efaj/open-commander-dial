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

GestureSlot* CommanderEngine::find_or_alloc_gesture(FieldKind kind, uint8_t seat, uint8_t sub, uint64_t now_ms) {
    GestureSlot* free_slot = nullptr;
    GestureSlot* oldest_slot = &gestures_[0];

    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        GestureSlot& g = gestures_[i];
        if (g.active && (now_ms - g.last_input_ms) > kGestureLockMs) {
            g.active = false;
        }
        if (g.active && g.kind == kind && g.seat == seat && g.sub == sub) {
            return &g;
        }
        if (!g.active && free_slot == nullptr) {
            free_slot = &g;
        }
        if (g.last_input_ms < oldest_slot->last_input_ms) {
            oldest_slot = &g;
        }
    }
    return (free_slot != nullptr) ? free_slot : oldest_slot;
}

void CommanderEngine::clear_all_gestures() {
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        gestures_[i] = GestureSlot{};
    }
}

void CommanderEngine::record_life_preview(uint8_t seat, int16_t applied_delta, uint64_t now_ms) {
    if (seat >= kMaxSeats || applied_delta == 0) {
        return;
    }
    DeltaPreview& p = life_previews_[seat];
    if (p.delta != 0 && (now_ms - p.last_edit_ms) > kDeltaPreviewMs) {
        p.delta = 0;
    }
    p.delta = static_cast<int16_t>(std::clamp<int32_t>(p.delta + applied_delta, -999, 999));
    p.last_edit_ms = now_ms;
}

int32_t CommanderEngine::apply_anchored_delta(FieldKind kind, uint8_t seat, uint8_t sub, int16_t delta, uint64_t now_ms) {
    const uint8_t eff_seat = (kind == FieldKind::Storm) ? 0U : seat;
    if (eff_seat >= kMaxSeats || sub >= kMaxSeats || delta == 0) {
        return 0;
    }
    ensure_active_epoch();
    const int32_t prev_val = read_field_value(kind, eff_seat, sub);
    GestureSlot* slot = find_or_alloc_gesture(kind, eff_seat, sub, now_ms);
    const bool reusing = (slot->active && slot->kind == kind && slot->seat == eff_seat && slot->sub == sub);
    int32_t prev_local_target = prev_val;
    if (!reusing) {
        slot->active = true;
        slot->kind = kind;
        slot->seat = eff_seat;
        slot->sub = sub;
        slot->anchor_value = prev_val;
        slot->pending_delta = 0;
    } else {
        prev_local_target = clamp_field_value(kind, slot->anchor_value + slot->pending_delta);
    }
    slot->pending_delta += delta;
    const int32_t raw_target = slot->anchor_value + slot->pending_delta;
    const int32_t clamped_target = clamp_field_value(kind, raw_target);
    // Keep pending_delta aligned with clamped bounds so overshooting past bounds reverses immediately
    slot->pending_delta = clamped_target - slot->anchor_value;
    slot->last_input_ms = now_ms;
    const int32_t local_step = clamped_target - prev_local_target;

    if (clamped_target != prev_val) {
        write_field_value(kind, eff_seat, sub, clamped_target);
        log_field_coalesced(kind, eff_seat, sub, prev_val, clamped_target, now_ms);
        dirty_sync_ = true;
    }
    return local_step;
}

void CommanderEngine::adjust_life(uint8_t seat, int16_t delta, uint64_t now_ms) {
    const int32_t applied = apply_anchored_delta(FieldKind::Life, seat, 0, delta, now_ms);
    record_life_preview(seat, static_cast<int16_t>(applied), now_ms);
    clear_lethal_suppression_if_recovered(seat);
}

void CommanderEngine::adjust_cmdr_damage(uint8_t target_seat, uint8_t source_seat, bool is_partner,
                                          int16_t delta, uint64_t now_ms) {
    if (target_seat >= kMaxSeats || source_seat >= kMaxSeats || delta == 0) {
        return;
    }
    const FieldKind k = is_partner ? FieldKind::CmdPartner : FieldKind::CmdPrimary;
    const int32_t applied_dmg = apply_anchored_delta(k, target_seat, source_seat, delta, now_ms);
    if (counters_[target_seat].auto_cmdr_life_sub && applied_dmg != 0) {
        const int32_t applied_life = apply_anchored_delta(
            FieldKind::Life, target_seat, 0, static_cast<int16_t>(-applied_dmg), now_ms);
        record_life_preview(target_seat, static_cast<int16_t>(applied_life), now_ms);
    }
    clear_lethal_suppression_if_recovered(target_seat);
}

void CommanderEngine::adjust_counter(uint8_t seat, FieldKind counter_kind, int16_t delta, uint64_t now_ms) {
    switch (counter_kind) {
        case FieldKind::TaxPrimary:
        case FieldKind::TaxPartner:
        case FieldKind::Poison:
        case FieldKind::Energy:
        case FieldKind::Rad:
        case FieldKind::Experience:
        case FieldKind::RingTier:
        case FieldKind::Speed:
        case FieldKind::Storm:
            apply_anchored_delta(counter_kind, seat, 0, delta, now_ms);
            if (counter_kind == FieldKind::Poison) {
                clear_lethal_suppression_if_recovered(seat);
            }
            break;
        default:
            break;
    }
}

void CommanderEngine::adjust_storm(int16_t delta, uint64_t now_ms) {
    apply_anchored_delta(FieldKind::Storm, 0, 0, delta, now_ms);
}

void CommanderEngine::set_life_target(uint8_t seat, int16_t target_life, uint64_t now_ms) {
    if (seat >= kMaxSeats) {
        return;
    }
    ensure_active_epoch();
    const int16_t prev = life_[seat].value;
    const int32_t clamped = clamp_field_value(FieldKind::Life, target_life);
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        if (gestures_[i].active && gestures_[i].kind == FieldKind::Life && gestures_[i].seat == seat) {
            gestures_[i].active = false;
        }
    }
    if (clamped == prev) {
        return;
    }
    write_field_value(FieldKind::Life, seat, 0, clamped);
    record_life_preview(seat, static_cast<int16_t>(clamped - prev), now_ms);
    log_field_coalesced(FieldKind::Life, seat, 0, prev, clamped, now_ms);
    clear_lethal_suppression_if_recovered(seat);
    dirty_sync_ = true;
}

void CommanderEngine::set_cmdr_damage_target(uint8_t target_seat, uint8_t source_seat, bool is_partner,
                                             uint8_t target_dmg, bool apply_auto_life, uint64_t now_ms) {
    if (target_seat >= kMaxSeats || source_seat >= kMaxSeats) {
        return;
    }
    ensure_active_epoch();
    const FieldKind k = is_partner ? FieldKind::CmdPartner : FieldKind::CmdPrimary;
    const int32_t prev_dmg = read_field_value(k, target_seat, source_seat);
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        if (gestures_[i].active && gestures_[i].kind == k &&
            gestures_[i].seat == target_seat && gestures_[i].sub == source_seat) {
            gestures_[i].active = false;
        }
    }
    if (static_cast<int32_t>(target_dmg) == prev_dmg) {
        return;
    }
    write_field_value(k, target_seat, source_seat, target_dmg);
    log_field_coalesced(k, target_seat, source_seat, prev_dmg, target_dmg, now_ms);
    const int32_t diff = static_cast<int32_t>(target_dmg) - prev_dmg;
    if (apply_auto_life && counters_[target_seat].auto_cmdr_life_sub && diff != 0) {
        const int16_t prev_life = life_[target_seat].value;
        const int32_t new_life = clamp_field_value(FieldKind::Life, prev_life - diff);
        if (new_life != prev_life) {
            write_field_value(FieldKind::Life, target_seat, 0, new_life);
            record_life_preview(target_seat, static_cast<int16_t>(new_life - prev_life), now_ms);
            log_field_coalesced(FieldKind::Life, target_seat, 0, prev_life, new_life, now_ms);
        }
    }
    clear_lethal_suppression_if_recovered(target_seat);
    dirty_sync_ = true;
}

void CommanderEngine::set_counter_target(uint8_t seat, FieldKind counter_kind, uint8_t target_val, uint64_t now_ms) {
    if (counter_kind == FieldKind::Storm) {
        set_storm_target(target_val, now_ms);
        return;
    }
    if (seat >= kMaxSeats) {
        return;
    }
    switch (counter_kind) {
        case FieldKind::TaxPrimary:
        case FieldKind::TaxPartner:
        case FieldKind::Poison:
        case FieldKind::Energy:
        case FieldKind::Rad:
        case FieldKind::Experience:
        case FieldKind::RingTier:
        case FieldKind::Speed: {
            ensure_active_epoch();
            for (uint8_t i = 0; i < kMaxGestures; ++i) {
                if (gestures_[i].active && gestures_[i].kind == counter_kind && gestures_[i].seat == seat) {
                    gestures_[i].active = false;
                }
            }
            const int32_t prev = read_field_value(counter_kind, seat, 0);
            const int32_t clamped = clamp_field_value(counter_kind, target_val);
            if (clamped == prev) {
                return;
            }
            write_field_value(counter_kind, seat, 0, clamped);
            log_field_coalesced(counter_kind, seat, 0, prev, clamped, now_ms);
            if (counter_kind == FieldKind::Poison) {
                clear_lethal_suppression_if_recovered(seat);
            }
            dirty_sync_ = true;
            break;
        }
        default:
            break;
    }
}

void CommanderEngine::set_storm_target(uint8_t target_val, uint64_t now_ms) {
    ensure_active_epoch();
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        if (gestures_[i].active && gestures_[i].kind == FieldKind::Storm) {
            gestures_[i].active = false;
        }
    }
    const int32_t prev = storm_.count;
    const int32_t clamped = clamp_field_value(FieldKind::Storm, target_val);
    if (clamped == prev) {
        return;
    }
    write_field_value(FieldKind::Storm, 0, 0, clamped);
    log_field_coalesced(FieldKind::Storm, 0, 0, prev, clamped, now_ms);
    dirty_sync_ = true;
}

void CommanderEngine::toggle_partner(uint8_t seat, uint64_t now_ms) {
    if (seat < kMaxSeats) {
        set_partner(seat, !counters_[seat].has_partner, now_ms);
    }
}

void CommanderEngine::set_partner(uint8_t seat, bool enabled, uint64_t /*now_ms*/) {
    if (seat >= kMaxSeats || counters_[seat].has_partner == enabled) {
        return;
    }
    ensure_active_epoch();
    counters_[seat].has_partner = enabled;
    counters_[seat].stamp = next_stamp(counters_[seat].stamp);
    dirty_sync_ = true;
}

void CommanderEngine::toggle_auto_cmdr_life(uint8_t seat, uint64_t now_ms) {
    if (seat < kMaxSeats) {
        set_auto_cmdr_life(seat, !counters_[seat].auto_cmdr_life_sub, now_ms);
    }
}

void CommanderEngine::set_auto_cmdr_life(uint8_t seat, bool enabled, uint64_t /*now_ms*/) {
    if (seat >= kMaxSeats || counters_[seat].auto_cmdr_life_sub == enabled) {
        return;
    }
    ensure_active_epoch();
    counters_[seat].auto_cmdr_life_sub = enabled;
    counters_[seat].stamp = next_stamp(counters_[seat].stamp);
    dirty_sync_ = true;
}

void CommanderEngine::toggle_monarch(uint8_t seat, uint64_t now_ms) {
    if (seat >= kMaxSeats) {
        return;
    }
    ensure_active_epoch();
    const uint8_t prev = monarch_.seat;
    monarch_.seat = (monarch_.seat == seat) ? kNoSeat : seat;
    monarch_.stamp = next_stamp(monarch_.stamp);
    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::MonarchChange, monarch_.seat, 0,
                                    prev == kNoSeat ? -1 : static_cast<int16_t>(prev),
                                    monarch_.seat == kNoSeat ? -1 : static_cast<int16_t>(monarch_.seat),
                                    now_ms);
    }
    dirty_sync_ = true;
}

void CommanderEngine::toggle_initiative(uint8_t seat, uint64_t now_ms) {
    if (seat >= kMaxSeats) {
        return;
    }
    ensure_active_epoch();
    const uint8_t prev = initiative_.seat;
    initiative_.seat = (initiative_.seat == seat) ? kNoSeat : seat;
    initiative_.stamp = next_stamp(initiative_.stamp);
    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::InitiativeChange, initiative_.seat, 0,
                                    prev == kNoSeat ? -1 : static_cast<int16_t>(prev),
                                    initiative_.seat == kNoSeat ? -1 : static_cast<int16_t>(initiative_.seat),
                                    now_ms);
    }
    dirty_sync_ = true;
}

void CommanderEngine::toggle_citys_blessing(uint8_t seat, uint64_t now_ms) {
    if (seat < kMaxSeats) {
        set_citys_blessing(seat, !counters_[seat].citys_blessing, now_ms);
    }
}

void CommanderEngine::set_citys_blessing(uint8_t seat, bool enabled, uint64_t now_ms) {
    if (seat >= kMaxSeats || counters_[seat].citys_blessing == enabled) {
        return;
    }
    ensure_active_epoch();
    const bool prev = counters_[seat].citys_blessing;
    counters_[seat].citys_blessing = enabled;
    counters_[seat].stamp = next_stamp(counters_[seat].stamp);
    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::CitysBlessing, seat, 0, prev ? 1 : 0, enabled ? 1 : 0, now_ms);
    }
    dirty_sync_ = true;
}

void CommanderEngine::cycle_day_night(uint64_t now_ms) {
    const DayNight next = (day_night_.state == DayNight::None)
                              ? DayNight::Day
                              : (day_night_.state == DayNight::Day ? DayNight::Night : DayNight::Day);
    set_day_night(next, now_ms);
}

void CommanderEngine::set_day_night(DayNight state, uint64_t now_ms) {
    if (day_night_.state == state) {
        return;
    }
    ensure_active_epoch();
    const DayNight prev = day_night_.state;
    day_night_.state = state;
    day_night_.stamp = next_stamp(day_night_.stamp);
    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::DayNightChange, kNoSeat, 0,
                                    static_cast<int16_t>(prev), static_cast<int16_t>(state), now_ms);
    }
    dirty_sync_ = true;
}

void CommanderEngine::pass_turn(uint64_t now_ms) {
    ensure_active_epoch();
    if (event_log_ != nullptr) {
        event_log_->flush_all(now_ms);
    }
    const uint8_t prev_seat = turn_.active_seat;
    const uint16_t ended_sec = live_turn_elapsed_sec(now_ms);

    const uint8_t count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    uint8_t next = static_cast<uint8_t>((turn_.active_seat + 1U) % count);
    // Skip KO'd seats if at least one living seat remains
    for (uint8_t tries = 0; tries < count; ++tries) {
        if (!counters_[next].is_ko) {
            break;
        }
        next = static_cast<uint8_t>((next + 1U) % count);
    }
    turn_.active_seat = next;
    turn_.base_elapsed_sec = 0;
    turn_.is_paused = false;
    turn_.stamp = next_stamp(turn_.stamp);
    local_turn_anchor_ms_ = now_ms;

    // Auto-reset Storm count on Pass Turn
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        if (gestures_[i].active && gestures_[i].kind == FieldKind::Storm) {
            gestures_[i].active = false;
        }
    }
    if (storm_.count != 0) {
        storm_.count = 0;
        storm_.stamp = next_stamp(storm_.stamp);
    }

    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::TurnPass, turn_.active_seat, prev_seat,
                                    static_cast<int16_t>(std::min<uint16_t>(ended_sec, 32767U)),
                                    static_cast<int16_t>(turn_.active_seat), now_ms);
    }
    checkpoint_dirty_ = true;
    dirty_sync_ = true;
}

void CommanderEngine::toggle_pause_clock(uint64_t now_ms) {
    ensure_active_epoch();
    if (!turn_.is_paused) {
        turn_.base_elapsed_sec = live_turn_elapsed_sec(now_ms);
        turn_.is_paused = true;
    } else {
        local_turn_anchor_ms_ = now_ms;
        turn_.is_paused = false;
    }
    turn_.stamp = next_stamp(turn_.stamp);
    dirty_sync_ = true;
}

void CommanderEngine::pick_random_first_player(uint32_t entropy, uint64_t now_ms, uint8_t actor_seat) {
    ensure_active_epoch();
    const uint8_t resolved_actor = (actor_seat < kMaxSeats) ? actor_seat : home_seat_;
    const uint8_t count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    const uint32_t mixed = entropy ^ static_cast<uint32_t>(now_ms * 2654435761UL) ^ node_id_ ^
                           (static_cast<uint32_t>(stamp_seq(turn_.stamp) + 1U) * 0x9E3779B9U);
    const uint8_t prev_seat = turn_.active_seat;
    turn_.active_seat = static_cast<uint8_t>(mixed % count);
    turn_.base_elapsed_sec = 0;
    turn_.is_paused = false;
    turn_.picker_nonce = static_cast<uint8_t>((turn_.picker_nonce + 1U) & 0x1FU);
    if (turn_.picker_nonce == 0) {
        turn_.picker_nonce = 1;
    }
    turn_.stamp = next_stamp(turn_.stamp);
    local_turn_anchor_ms_ = now_ms;

    rng_.actor_seat = resolved_actor;
    rng_.kind = RngKind::FirstPlayer;
    rng_.result = turn_.active_seat;
    rng_.stamp = next_stamp(rng_.stamp);

    if (event_log_ != nullptr) {
        event_log_->record_discrete(LogEventKind::FirstPlayer, turn_.active_seat, resolved_actor,
                                    static_cast<int16_t>(prev_seat), static_cast<int16_t>(turn_.active_seat), now_ms);
    }
    dirty_sync_ = true;
}

uint8_t CommanderEngine::trigger_rng(uint8_t actor_seat, RngKind kind, uint32_t entropy, uint64_t now_ms) {
    if (kind == RngKind::FirstPlayer) {
        pick_random_first_player(entropy, now_ms, actor_seat);
        return turn_.active_seat;
    }
    if (kind == RngKind::None) {
        return 0;
    }
    ensure_active_epoch();
    const uint8_t resolved_actor = (actor_seat < kMaxSeats) ? actor_seat : home_seat_;
    const uint32_t mixed = entropy ^ static_cast<uint32_t>(now_ms * 2654435761UL) ^ node_id_ ^
                           (static_cast<uint32_t>(stamp_seq(rng_.stamp) + 1U) * 0x9E3779B9U);

    uint8_t res = 0;
    if (kind == RngKind::Coin) {
        res = static_cast<uint8_t>(mixed & 0x01U);
    } else if (kind == RngKind::D6) {
        res = static_cast<uint8_t>((mixed % 6U) + 1U);
    } else if (kind == RngKind::D20) {
        res = static_cast<uint8_t>((mixed % 20U) + 1U);
    }

    rng_.actor_seat = resolved_actor;
    rng_.kind = kind;
    rng_.result = res;
    rng_.stamp = next_stamp(rng_.stamp);

    if (event_log_ != nullptr) {
        if (kind == RngKind::Coin) {
            event_log_->record_discrete(LogEventKind::CoinFlip, resolved_actor, 0, 0, res, now_ms);
        } else {
            const uint8_t sides = (kind == RngKind::D6) ? 6U : 20U;
            event_log_->record_discrete(LogEventKind::DiceRoll, resolved_actor, sides, 0, res, now_ms);
        }
    }
    dirty_sync_ = true;
    return res;
}

void CommanderEngine::set_table_config(uint8_t seat_count, int16_t starting_life, uint64_t now_ms) {
    const uint8_t clamped_seats = std::clamp(seat_count, kMinSeats, kMaxSeats);
    const int16_t clamped_life = normalize_starting_life(starting_life);
    if (table_cfg_.seat_count == clamped_seats && table_cfg_.starting_life == clamped_life) {
        return;
    }
    ensure_active_epoch();
    table_cfg_.seat_count = clamped_seats;
    table_cfg_.starting_life = clamped_life;
    table_cfg_.stamp = next_stamp(table_cfg_.stamp);
    if (turn_.active_seat >= table_cfg_.seat_count) {
        turn_.active_seat = 0;
        turn_.stamp = next_stamp(turn_.stamp);
    }
    update_victory_state(now_ms);
    dirty_sync_ = true;
}

void CommanderEngine::reset_new_game(uint8_t seat_count, int16_t starting_life, uint64_t now_ms) {
    game_epoch_ = next_nonzero_epoch(game_epoch_);
    max_observed_seq_ = 0;
    local_turn_anchor_ms_ = now_ms;
    reset_registers(seat_count, starting_life);
    checkpoint_dirty_ = false;
    if (nvs_ != nullptr) {
        (void)nvs_->clear_match_checkpoint();
    }
    if (owner_cfg_.active_deck_slot >= 0 && owner_cfg_.active_deck_slot < static_cast<int8_t>(kMaxDeckPresets)) {
        const DeckPreset& d = owner_cfg_.decks[owner_cfg_.active_deck_slot];
        if (d.used) {
            set_partner(home_seat_, d.partner_enabled, now_ms);
            set_auto_cmdr_life(home_seat_, d.auto_cmdr_life, now_ms);
        }
    }
    recompute_effective_colors();
    if (event_log_ != nullptr) {
        event_log_->clear(now_ms);
        event_log_->record_discrete(LogEventKind::GameReset, table_cfg_.seat_count, 0,
                                    0, table_cfg_.starting_life, now_ms);
    }
    dirty_sync_ = true;
}

void CommanderEngine::set_seat_ko(uint8_t seat, bool ko, bool manual_scoop, uint64_t now_ms) {
    const uint8_t count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    if (seat >= count || counters_[seat].is_ko == ko) {
        return;
    }
    ensure_active_epoch();
    if (event_log_ != nullptr) {
        event_log_->flush_all(now_ms);
    }
    const bool prev_ko = counters_[seat].is_ko;
    counters_[seat].is_ko = ko;
    counters_[seat].stamp = next_stamp(counters_[seat].stamp);
    if (!ko) {
        clear_lethal_suppression_if_recovered(seat);
    }
    if (event_log_ != nullptr) {
        if (ko) {
            event_log_->record_discrete(LogEventKind::PlayerEliminated, seat, manual_scoop ? 1U : 0U,
                                        prev_ko ? 1 : 0, 1, now_ms);
        } else {
            event_log_->record_discrete(LogEventKind::PlayerRevived, seat, 2U,
                                        prev_ko ? 1 : 0, 0, now_ms);
        }
    }
    if (ko && turn_.active_seat == seat && living_seat_count() >= 1) {
        const uint8_t prev_turn_seat = turn_.active_seat;
        const uint16_t ended_sec = live_turn_elapsed_sec(now_ms);
        uint8_t next = static_cast<uint8_t>((turn_.active_seat + 1U) % count);
        for (uint8_t tries = 0; tries < count; ++tries) {
            if (!counters_[next].is_ko) {
                break;
            }
            next = static_cast<uint8_t>((next + 1U) % count);
        }
        turn_.active_seat = next;
        turn_.base_elapsed_sec = 0;
        turn_.is_paused = false;
        turn_.stamp = next_stamp(turn_.stamp);
        local_turn_anchor_ms_ = now_ms;
        if (storm_.count != 0) {
            storm_.count = 0;
            storm_.stamp = next_stamp(storm_.stamp);
        }
        if (event_log_ != nullptr) {
            event_log_->record_discrete(LogEventKind::TurnPass, turn_.active_seat, prev_turn_seat,
                                        static_cast<int16_t>(std::min<uint16_t>(ended_sec, 32767U)),
                                        static_cast<int16_t>(turn_.active_seat), now_ms);
        }
    }
    update_victory_state(now_ms);
    checkpoint_dirty_ = true;
    dirty_sync_ = true;
}

void CommanderEngine::dismiss_lethal_prompt(uint8_t seat) {
    if (seat < kMaxSeats) {
        lethal_suppressed_mask_ |= static_cast<uint8_t>(1U << seat);
    }
}

void CommanderEngine::dismiss_victory() {
    victory_dismissed_ = true;
}

bool CommanderEngine::consume_checkpoint_dirty() {
    const bool v = checkpoint_dirty_;
    checkpoint_dirty_ = false;
    return v;
}

void CommanderEngine::clear_lethal_suppression_if_recovered(uint8_t seat) {
    if (seat < kMaxSeats && !is_seat_at_lethal(seat)) {
        lethal_suppressed_mask_ &= static_cast<uint8_t>(~(1U << seat));
    }
}

void CommanderEngine::update_victory_state(uint64_t now_ms) {
    const uint8_t count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    if (count < kMinSeats) {
        victory_latched_ = false;
        victory_winner_seat_ = kNoSeat;
        victory_dismissed_ = false;
        return;
    }
    uint8_t living = 0;
    uint8_t last_living = kNoSeat;
    for (uint8_t s = 0; s < count; ++s) {
        if (!counters_[s].is_ko) {
            ++living;
            last_living = s;
        }
    }
    if (living <= 1U) {
        const uint8_t winner = (living == 1U) ? last_living : kNoSeat;
        if (!turn_.is_paused) {
            turn_.base_elapsed_sec = live_turn_elapsed_sec(now_ms);
            turn_.is_paused = true;
            turn_.stamp = next_stamp(turn_.stamp);
        }
        if (!victory_latched_ || victory_winner_seat_ != winner) {
            victory_latched_ = true;
            victory_winner_seat_ = winner;
            victory_dismissed_ = false;
        }
    } else {
        victory_latched_ = false;
        victory_winner_seat_ = kNoSeat;
        victory_dismissed_ = false;
    }
}

void CommanderEngine::enter_discovery_standby() {
    is_host_ = false;
    game_epoch_ = 0;
    dirty_sync_ = false;
    writer_slot_ = static_cast<uint8_t>(1U + (node_id_ % (kMaxWriters - 1U)));
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        slot_leases_[i] = 0;
        slot_home_seat_[i] = kNoSeat;
    }
}

void CommanderEngine::promote_after_recovery(bool be_host, uint64_t now_ms) {
    if (be_host) {
        is_host_ = true;
        writer_slot_ = 0;
        slot_leases_[0] = node_id_;
        slot_home_seat_[0] = home_seat_;
        host_last_seen_ms_ = now_ms;
    }
    dirty_sync_ = true;
}

void CommanderEngine::decline_checkpoint_and_reset(bool be_host, uint64_t now_ms) {
    resume_pending_ = false;
    resume_decision_ = 0;
    if (nvs_ != nullptr) {
        (void)nvs_->clear_match_checkpoint();
    }
    is_host_ = be_host;
    if (be_host) {
        writer_slot_ = 0;
        slot_leases_[0] = node_id_;
        slot_home_seat_[0] = home_seat_;
        game_epoch_ = 1;
        dirty_sync_ = true;
    } else {
        writer_slot_ = static_cast<uint8_t>(1U + (node_id_ % (kMaxWriters - 1U)));
        game_epoch_ = 0;
        dirty_sync_ = false;
    }
    local_turn_anchor_ms_ = now_ms;
    host_last_seen_ms_ = now_ms;
    reset_registers(kDefaultSeats, kDefaultStartingLife);
    project_owner_to_seat(now_ms, be_host);
    if (event_log_ != nullptr) {
        event_log_->clear(now_ms);
    }
}

void CommanderEngine::submit_resume_decision(bool accept) {
    if (resume_pending_) {
        resume_decision_ = accept ? 1 : -1;
    }
}

bool CommanderEngine::consume_resume_decision(bool& out_accept) {
    if (resume_decision_ == 0) {
        return false;
    }
    out_accept = (resume_decision_ > 0);
    resume_decision_ = 0;
    return true;
}

bool CommanderEngine::restore_from_checkpoint(const StateSnapshot& snap,
                                              const SeatProfile profiles[kMaxSeats],
                                              uint64_t now_ms) {
    if (snap.game_epoch == 0) {
        return false;
    }
    game_epoch_ = snap.game_epoch;
    max_observed_seq_ = 0;
    table_cfg_ = snap.table_cfg;
    table_cfg_.seat_count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    table_cfg_.starting_life = normalize_starting_life(table_cfg_.starting_life);
    monarch_ = snap.monarch;
    initiative_ = snap.initiative;
    turn_ = snap.turn;
    storm_ = snap.storm;
    day_night_ = snap.day_night;
    rng_ = snap.rng;

    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        life_[s] = snap.life[s];
        counters_[s] = snap.counters[s];
        life_previews_[s] = DeltaPreview{};
        for (uint8_t src = 0; src < kMaxSeats; ++src) {
            cmd_dmg_[s][src] = snap.cmd_dmg[s][src];
        }
        if (profiles != nullptr) {
            seat_profiles_[s] = profiles[s];
        }
    }
    if (!turn_.is_paused) {
        const uint64_t extra_sec = (snap.live_turn_elapsed_sec >= turn_.base_elapsed_sec)
                                       ? (snap.live_turn_elapsed_sec - turn_.base_elapsed_sec)
                                       : 0ULL;
        const uint64_t extra_ms = extra_sec * 1000ULL;
        local_turn_anchor_ms_ = (now_ms > extra_ms) ? (now_ms - extra_ms) : 0ULL;
    } else {
        local_turn_anchor_ms_ = now_ms;
    }
    project_owner_to_seat(now_ms, false);
    recompute_effective_colors();
    clear_all_gestures();
    lethal_suppressed_mask_ = 0;
    update_victory_state(now_ms);
    checkpoint_dirty_ = false;
    dirty_sync_ = true;
    return true;
}

void CommanderEngine::report_protocol_mismatch(uint8_t remote_ver, uint64_t now_ms) {
    if (proto_mismatch_.active && proto_mismatch_.remote_ver == remote_ver &&
        (now_ms - proto_mismatch_.last_seen_ms) < 5000ULL) {
        return;
    }
    const bool new_ver = (!proto_mismatch_.active || proto_mismatch_.remote_ver != remote_ver);
    proto_mismatch_.active = true;
    if (new_ver) {
        proto_mismatch_.dismissed = false;
    }
    proto_mismatch_.remote_ver = remote_ver;
    proto_mismatch_.remote_is_newer = (remote_ver > 1U);
    proto_mismatch_.last_seen_ms = now_ms;
}

void CommanderEngine::dismiss_protocol_mismatch() {
    proto_mismatch_.dismissed = true;
}

void CommanderEngine::tick(uint64_t now_ms) {
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        if (gestures_[i].active && (now_ms - gestures_[i].last_input_ms) > kGestureLockMs) {
            gestures_[i].active = false;
        }
    }
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        if (life_previews_[s].delta != 0 && (now_ms - life_previews_[s].last_edit_ms) > kDeltaPreviewMs) {
            life_previews_[s].delta = 0;
        }
        clear_lethal_suppression_if_recovered(s);
    }
    if (event_log_ != nullptr) {
        event_log_->flush_settled(now_ms);
    }
    maybe_failover_host(now_ms);
}

uint16_t CommanderEngine::live_turn_elapsed_sec(uint64_t now_ms) const {
    if (turn_.is_paused || now_ms <= local_turn_anchor_ms_) {
        return turn_.base_elapsed_sec;
    }
    const uint64_t delta_sec = (now_ms - local_turn_anchor_ms_) / 1000ULL;
    const uint64_t total = static_cast<uint64_t>(turn_.base_elapsed_sec) + delta_sec;
    return static_cast<uint16_t>(std::min<uint64_t>(total, 65535ULL));
}

void CommanderEngine::update_peer_presence(uint32_t peer_id, uint8_t seat, uint8_t focus_seat,
                                            FieldKind focus_field, uint64_t now_ms) {
    if (peer_id == 0) {
        return;
    }
    int empty_idx = -1;
    int oldest_idx = 0;
    for (int i = 0; i < static_cast<int>(kMaxWriters); ++i) {
        if (peers_[i].node_id == peer_id) {
            peers_[i].last_seen_ms = now_ms;
            if (seat < kMaxSeats) {
                peers_[i].home_seat = seat;
            }
            peers_[i].focus_seat = focus_seat;
            peers_[i].focus_field = focus_field;
            return;
        }
        if (peers_[i].node_id == 0 && empty_idx < 0) {
            empty_idx = i;
        }
        if (peers_[i].last_seen_ms < peers_[oldest_idx].last_seen_ms) {
            oldest_idx = i;
        }
    }
    const int idx = (empty_idx >= 0) ? empty_idx : oldest_idx;
    peers_[idx].node_id = peer_id;
    peers_[idx].last_seen_ms = now_ms;
    peers_[idx].home_seat = (seat < kMaxSeats) ? seat : kNoSeat;
    peers_[idx].focus_seat = focus_seat;
    peers_[idx].focus_field = focus_field;
}

uint8_t CommanderEngine::assign_or_find_lease(uint32_t peer_id, uint8_t home_seat, uint64_t now_ms) {
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        if (slot_leases_[i] == peer_id) {
            if (home_seat < kMaxSeats) {
                slot_home_seat_[i] = home_seat;
            }
            return i;
        }
    }
    // Prefer slots 1..7 for peers (slot 0 reserved for initial Host)
    for (uint8_t i = 1; i < kMaxWriters; ++i) {
        if (slot_leases_[i] == 0) {
            slot_leases_[i] = peer_id;
            slot_home_seat_[i] = (home_seat < kMaxSeats) ? home_seat : kNoSeat;
            return i;
        }
    }
    // Evict stale leased peer if all 8 slots occupied
    uint8_t evict_slot = 1;
    uint64_t oldest_seen = UINT64_MAX;
    for (uint8_t i = 1; i < kMaxWriters; ++i) {
        uint64_t seen = 0;
        for (uint8_t p = 0; p < kMaxWriters; ++p) {
            if (peers_[p].node_id == slot_leases_[i]) {
                seen = peers_[p].last_seen_ms;
                break;
            }
        }
        if (seen < oldest_seen) {
            oldest_seen = seen;
            evict_slot = i;
        }
    }
    if ((now_ms - oldest_seen) > 10000ULL) {
        slot_leases_[evict_slot] = peer_id;
        slot_home_seat_[evict_slot] = (home_seat < kMaxSeats) ? home_seat : kNoSeat;
        return evict_slot;
    }
    return static_cast<uint8_t>(1U + (peer_id % (kMaxWriters - 1U)));
}

void CommanderEngine::maybe_failover_host(uint64_t now_ms) {
    if (is_host_) {
        return;
    }
    if (now_ms - host_last_seen_ms_ <= kHostTimeoutMs) {
        return;
    }
    // Determine lowest active node_id among known peers (plus ourselves)
    uint32_t lowest_id = node_id_;
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        const PeerPresence& p = peers_[i];
        if (p.node_id == 0 || p.node_id == node_id_) {
            continue;
        }
        // Exclude the dropped Host if it hasn't been seen recently
        if ((now_ms - p.last_seen_ms) <= kHostTimeoutMs && p.node_id < lowest_id) {
            lowest_id = p.node_id;
        }
    }
    if (lowest_id == node_id_) {
        is_host_ = true;
        host_last_seen_ms_ = now_ms;
        // Sticky failover: preserve all existing slot_leases_[0..7], only claim a slot if unleased
        bool found_self = false;
        for (uint8_t i = 0; i < kMaxWriters; ++i) {
            if (slot_leases_[i] == node_id_) {
                writer_slot_ = i;
                slot_home_seat_[i] = home_seat_;
                found_self = true;
                break;
            }
        }
        if (!found_self) {
            slot_leases_[0] = node_id_;
            slot_home_seat_[0] = home_seat_;
            writer_slot_ = 0;
        }
        dirty_sync_ = true;
    }
}

uint8_t CommanderEngine::seat_presence_mask() const {
    uint8_t mask = static_cast<uint8_t>(1U << home_seat_);
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        if (slot_leases_[i] != 0 && slot_home_seat_[i] < kMaxSeats) {
            mask = static_cast<uint8_t>(mask | (1U << slot_home_seat_[i]));
        }
    }
    return mask;
}

StateSnapshot CommanderEngine::export_snapshot(uint64_t now_ms) const {
    StateSnapshot s{};
    s.pod_id = pod_id_;
    s.game_epoch = game_epoch_;
    s.sender_node_id = node_id_;
    s.writer_slot = writer_slot_;
    s.sender_is_host = is_host_;
    s.focus_seat = local_focus_seat_;
    s.focus_field = local_focus_field_;
    s.seat_presence_mask = seat_presence_mask();

    s.table_cfg = table_cfg_;
    s.monarch = monarch_;
    s.initiative = initiative_;
    s.turn = turn_;
    s.live_turn_elapsed_sec = live_turn_elapsed_sec(now_ms);
    s.storm = storm_;
    s.day_night = day_night_;
    s.rng = rng_;

    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        s.life[i] = life_[i];
        s.counters[i] = counters_[i];
        for (uint8_t j = 0; j < kMaxSeats; ++j) {
            s.cmd_dmg[i][j] = cmd_dmg_[i][j];
        }
    }
    return s;
}

BeaconInfo CommanderEngine::export_beacon(uint8_t wifi_channel, uint64_t now_ms) const {
    BeaconInfo b{};
    b.pod_id = pod_id_;
    b.game_epoch = game_epoch_;
    b.host_node_id = node_id_;
    b.writer_slot = writer_slot_;
    b.wifi_channel = wifi_channel;
    b.seat_presence_mask = seat_presence_mask();
    b.live_turn_elapsed_sec = live_turn_elapsed_sec(now_ms);
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        b.slot_leases[i] = slot_leases_[i];
        b.slot_home_seat[i] = slot_home_seat_[i];
    }
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        b.seat_profile_rev[i] = seat_profiles_[i].profile_rev;
    }
    return b;
}

HelloInfo CommanderEngine::export_hello(uint8_t cap_flags) const {
    HelloInfo h{};
    h.pod_id = pod_id_;
    h.game_epoch = game_epoch_;
    h.node_id = node_id_;
    h.preferred_seat = home_seat_;
    h.capabilities_flags = cap_flags;
    return h;
}

struct CommanderEngine::RemoteSyncBaseline {
    uint8_t prev_monarch{kNoSeat};
    uint8_t prev_init{kNoSeat};
    TurnRegister prev_turn{};
    uint16_t prev_turn_elapsed_sec{0};
    uint8_t prev_storm{0};
    DayNight prev_dn{DayNight::None};
    TableRngRegister prev_rng{};
    bool prev_ko[kMaxSeats]{};
    int16_t prev_life[kMaxSeats]{};
    CountersRegister prev_ctr[kMaxSeats]{};
    CmdDmgRegister prev_cmd[kMaxSeats][kMaxSeats]{};
};

void CommanderEngine::adopt_remote_epoch(const StateSnapshot& remote, uint64_t now_ms) {
    const bool was_zero = (game_epoch_ == 0);
    game_epoch_ = remote.game_epoch;
    max_observed_seq_ = 0;
    table_cfg_ = remote.table_cfg;
    monarch_ = remote.monarch;
    initiative_ = remote.initiative;
    turn_ = remote.turn;
    storm_ = remote.storm;
    day_night_ = remote.day_night;
    rng_ = remote.rng;
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        life_[i] = remote.life[i];
        counters_[i] = remote.counters[i];
        life_previews_[i] = DeltaPreview{};
        for (uint8_t j = 0; j < kMaxSeats; ++j) {
            cmd_dmg_[i][j] = remote.cmd_dmg[i][j];
        }
    }
    clear_all_gestures();

    if (!turn_.is_paused) {
        const uint64_t extra_sec = (remote.live_turn_elapsed_sec >= turn_.base_elapsed_sec)
                                       ? (remote.live_turn_elapsed_sec - turn_.base_elapsed_sec)
                                       : 0ULL;
        const uint64_t extra_ms = extra_sec * 1000ULL;
        local_turn_anchor_ms_ = (now_ms > extra_ms) ? (now_ms - extra_ms) : 0ULL;
    } else {
        local_turn_anchor_ms_ = now_ms;
    }
    if (event_log_ != nullptr) {
        event_log_->clear(now_ms);
        if (!was_zero) {
            event_log_->record_discrete(LogEventKind::GameReset, table_cfg_.seat_count, 0,
                                        0, table_cfg_.starting_life, now_ms);
        }
    }
    if (was_zero && owner_cfg_.active_deck_slot >= 0 &&
        owner_cfg_.active_deck_slot < static_cast<int8_t>(kMaxDeckPresets)) {
        const DeckPreset& d = owner_cfg_.decks[owner_cfg_.active_deck_slot];
        if (d.used) {
            set_partner(home_seat_, d.partner_enabled, now_ms);
            set_auto_cmdr_life(home_seat_, d.auto_cmdr_life, now_ms);
        }
    }
    recompute_effective_colors();
    lethal_suppressed_mask_ = 0;
    update_victory_state(now_ms);
}

bool CommanderEngine::merge_remote_table_registers(const StateSnapshot& remote, uint64_t now_ms,
                                                   bool& cfg_updated, bool& monarch_updated,
                                                   bool& init_updated, bool& turn_updated,
                                                   bool& storm_updated, bool& dn_updated,
                                                   bool& rng_updated) {
    bool changed = false;
    cfg_updated = merge_lww_register(table_cfg_, remote.table_cfg, [](const TableConfigRegister& a, const TableConfigRegister& b) {
        return (a.seat_count != b.seat_count) ? (a.seat_count < b.seat_count) : (a.starting_life < b.starting_life);
    });
    changed |= cfg_updated;
    if (cfg_updated) {
        recompute_effective_colors();
    }
    monarch_updated = merge_lww_register(monarch_, remote.monarch, [](const FlagSeatRegister& a, const FlagSeatRegister& b) {
        return a.seat < b.seat;
    });
    changed |= monarch_updated;
    init_updated = merge_lww_register(initiative_, remote.initiative, [](const FlagSeatRegister& a, const FlagSeatRegister& b) {
        return a.seat < b.seat;
    });
    changed |= init_updated;

    turn_updated = merge_lww_register(turn_, remote.turn, [](const TurnRegister& a, const TurnRegister& b) {
        if (a.active_seat != b.active_seat) return a.active_seat < b.active_seat;
        if (a.is_paused != b.is_paused) return a.is_paused < b.is_paused;
        if (a.picker_nonce != b.picker_nonce) return a.picker_nonce < b.picker_nonce;
        return a.base_elapsed_sec < b.base_elapsed_sec;
    });
    if (turn_updated) {
        if (!turn_.is_paused) {
            const uint64_t extra_sec = (remote.live_turn_elapsed_sec >= turn_.base_elapsed_sec)
                                           ? (remote.live_turn_elapsed_sec - turn_.base_elapsed_sec)
                                           : 0ULL;
            const uint64_t extra_ms = extra_sec * 1000ULL;
            local_turn_anchor_ms_ = (now_ms > extra_ms) ? (now_ms - extra_ms) : 0ULL;
        } else {
            local_turn_anchor_ms_ = now_ms;
        }
        changed = true;
    } else if (remote.turn.stamp == turn_.stamp && !turn_.is_paused) {
        const uint16_t local_live = live_turn_elapsed_sec(now_ms);
        const int32_t diff = static_cast<int32_t>(remote.live_turn_elapsed_sec) - static_cast<int32_t>(local_live);
        if (diff > 2 || diff < -2) {
            const uint64_t extra_sec = (remote.live_turn_elapsed_sec >= turn_.base_elapsed_sec)
                                           ? (remote.live_turn_elapsed_sec - turn_.base_elapsed_sec)
                                           : 0ULL;
            const uint64_t extra_ms = extra_sec * 1000ULL;
            local_turn_anchor_ms_ = (now_ms > extra_ms) ? (now_ms - extra_ms) : 0ULL;
        }
    }

    storm_updated = merge_lww_register(storm_, remote.storm, [](const StormRegister& a, const StormRegister& b) {
        return a.count < b.count;
    });
    changed |= storm_updated;

    dn_updated = merge_lww_register(day_night_, remote.day_night, [](const DayNightRegister& a, const DayNightRegister& b) {
        return static_cast<uint8_t>(a.state) < static_cast<uint8_t>(b.state);
    });
    changed |= dn_updated;

    rng_updated = merge_lww_register(rng_, remote.rng, [](const TableRngRegister& a, const TableRngRegister& b) {
        if (a.actor_seat != b.actor_seat) return a.actor_seat < b.actor_seat;
        if (a.kind != b.kind) return static_cast<uint8_t>(a.kind) < static_cast<uint8_t>(b.kind);
        return a.result < b.result;
    });
    changed |= rng_updated;
    return changed;
}

bool CommanderEngine::merge_remote_seat_registers(const StateSnapshot& remote, uint64_t now_ms,
                                                  bool cfg_updated, const bool prev_ko[kMaxSeats]) {
    bool changed = false;
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        changed |= merge_lww_register(life_[i], remote.life[i], [](const LifeRegister& a, const LifeRegister& b) {
            return a.value < b.value;
        });
        changed |= merge_lww_register(counters_[i], remote.counters[i], [](const CountersRegister& a, const CountersRegister& b) {
            if (a.tax_primary_steps != b.tax_primary_steps) return a.tax_primary_steps < b.tax_primary_steps;
            if (a.tax_partner_steps != b.tax_partner_steps) return a.tax_partner_steps < b.tax_partner_steps;
            if (a.poison != b.poison) return a.poison < b.poison;
            if (a.auto_cmdr_life_sub != b.auto_cmdr_life_sub) return a.auto_cmdr_life_sub < b.auto_cmdr_life_sub;
            if (a.has_partner != b.has_partner) return a.has_partner < b.has_partner;
            if (a.citys_blessing != b.citys_blessing) return a.citys_blessing < b.citys_blessing;
            if (a.is_ko != b.is_ko) return a.is_ko < b.is_ko;
            if (a.energy != b.energy) return a.energy < b.energy;
            if (a.rad != b.rad) return a.rad < b.rad;
            if (a.experience != b.experience) return a.experience < b.experience;
            if (a.ring_tier != b.ring_tier) return a.ring_tier < b.ring_tier;
            return a.speed < b.speed;
        });
        for (uint8_t j = 0; j < kMaxSeats; ++j) {
            changed |= merge_lww_register(cmd_dmg_[i][j], remote.cmd_dmg[i][j], [](const CmdDmgRegister& a, const CmdDmgRegister& b) {
                if (a.primary != b.primary) return a.primary < b.primary;
                return a.partner < b.partner;
            });
        }
    }

    bool ko_changed = false;
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        clear_lethal_suppression_if_recovered(i);
        if (counters_[i].is_ko != prev_ko[i]) {
            ko_changed = true;
            checkpoint_dirty_ = true;
        }
    }
    if (ko_changed || cfg_updated) {
        update_victory_state(now_ms);
    }
    return changed;
}

void CommanderEngine::log_remote_coalesced_diffs(const RemoteSyncBaseline& prev, bool turn_updated,
                                                 bool storm_updated, uint64_t now_ms) {
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        if (life_[i].value != prev.prev_life[i]) {
            log_field_coalesced(FieldKind::Life, i, 0, prev.prev_life[i], life_[i].value, now_ms);
        }
        const auto& nc = counters_[i];
        const auto& oc = prev.prev_ctr[i];
        if (nc.poison != oc.poison) log_field_coalesced(FieldKind::Poison, i, 0, oc.poison, nc.poison, now_ms);
        if (nc.energy != oc.energy) log_field_coalesced(FieldKind::Energy, i, 0, oc.energy, nc.energy, now_ms);
        if (nc.rad != oc.rad) log_field_coalesced(FieldKind::Rad, i, 0, oc.rad, nc.rad, now_ms);
        if (nc.experience != oc.experience) log_field_coalesced(FieldKind::Experience, i, 0, oc.experience, nc.experience, now_ms);
        if (nc.tax_primary_steps != oc.tax_primary_steps) log_field_coalesced(FieldKind::TaxPrimary, i, 0, oc.tax_primary_steps, nc.tax_primary_steps, now_ms);
        if (nc.tax_partner_steps != oc.tax_partner_steps) log_field_coalesced(FieldKind::TaxPartner, i, 0, oc.tax_partner_steps, nc.tax_partner_steps, now_ms);
        if (nc.ring_tier != oc.ring_tier) log_field_coalesced(FieldKind::RingTier, i, 0, oc.ring_tier, nc.ring_tier, now_ms);
        if (nc.speed != oc.speed) log_field_coalesced(FieldKind::Speed, i, 0, oc.speed, nc.speed, now_ms);
        for (uint8_t j = 0; j < kMaxSeats; ++j) {
            if (cmd_dmg_[i][j].primary != prev.prev_cmd[i][j].primary) {
                log_field_coalesced(FieldKind::CmdPrimary, i, j, prev.prev_cmd[i][j].primary, cmd_dmg_[i][j].primary, now_ms);
            }
            if (cmd_dmg_[i][j].partner != prev.prev_cmd[i][j].partner) {
                log_field_coalesced(FieldKind::CmdPartner, i, j, prev.prev_cmd[i][j].partner, cmd_dmg_[i][j].partner, now_ms);
            }
        }
    }
    if (storm_updated && storm_.count != prev.prev_storm && !(turn_updated && storm_.count == 0)) {
        log_field_coalesced(FieldKind::Storm, 0, 0, prev.prev_storm, storm_.count, now_ms);
    }
}

void CommanderEngine::log_remote_discrete_events(const RemoteSyncBaseline& prev, bool monarch_updated,
                                                 bool init_updated, bool turn_updated, bool dn_updated,
                                                 bool rng_updated, uint64_t now_ms) {
    if (monarch_updated && monarch_.seat != prev.prev_monarch) {
        event_log_->record_discrete(LogEventKind::MonarchChange, monarch_.seat, 0,
                                    prev.prev_monarch == kNoSeat ? -1 : static_cast<int16_t>(prev.prev_monarch),
                                    monarch_.seat == kNoSeat ? -1 : static_cast<int16_t>(monarch_.seat), now_ms);
    }
    if (init_updated && initiative_.seat != prev.prev_init) {
        event_log_->record_discrete(LogEventKind::InitiativeChange, initiative_.seat, 0,
                                    prev.prev_init == kNoSeat ? -1 : static_cast<int16_t>(prev.prev_init),
                                    initiative_.seat == kNoSeat ? -1 : static_cast<int16_t>(initiative_.seat), now_ms);
    }
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        if (counters_[i].citys_blessing != prev.prev_ctr[i].citys_blessing) {
            event_log_->record_discrete(LogEventKind::CitysBlessing, i, 0,
                                        prev.prev_ctr[i].citys_blessing ? 1 : 0,
                                        counters_[i].citys_blessing ? 1 : 0, now_ms);
        }
        if (counters_[i].is_ko != prev.prev_ko[i]) {
            event_log_->record_discrete(
                counters_[i].is_ko ? LogEventKind::PlayerEliminated : LogEventKind::PlayerRevived,
                i, counters_[i].is_ko ? 0U : 2U, prev.prev_ko[i] ? 1 : 0, counters_[i].is_ko ? 1 : 0, now_ms);
        }
    }
    if (dn_updated && day_night_.state != prev.prev_dn) {
        event_log_->record_discrete(LogEventKind::DayNightChange, kNoSeat, 0,
                                    static_cast<int16_t>(prev.prev_dn), static_cast<int16_t>(day_night_.state), now_ms);
    }
    const bool rng_first = (rng_updated && rng_.stamp != prev.prev_rng.stamp && rng_.kind == RngKind::FirstPlayer);
    if (turn_updated && !rng_first) {
        const bool is_turn_pass = (turn_.active_seat != prev.prev_turn.active_seat) ||
                                  (!turn_.is_paused && turn_.is_paused == prev.prev_turn.is_paused &&
                                   turn_.base_elapsed_sec == 0 && turn_.picker_nonce == prev.prev_turn.picker_nonce);
        if (is_turn_pass) {
            event_log_->record_discrete(LogEventKind::TurnPass, turn_.active_seat, prev.prev_turn.active_seat,
                                        static_cast<int16_t>(std::min<uint16_t>(prev.prev_turn_elapsed_sec, 32767U)),
                                        static_cast<int16_t>(turn_.active_seat), now_ms);
        }
    }
    if (rng_updated && rng_.stamp != prev.prev_rng.stamp && rng_.kind != RngKind::None) {
        if (rng_.kind == RngKind::Coin) {
            event_log_->record_discrete(LogEventKind::CoinFlip, rng_.actor_seat, 0, 0, rng_.result, now_ms);
        } else if (rng_.kind == RngKind::D6 || rng_.kind == RngKind::D20) {
            const uint8_t sides = (rng_.kind == RngKind::D6) ? 6U : 20U;
            event_log_->record_discrete(LogEventKind::DiceRoll, rng_.actor_seat, sides, 0, rng_.result, now_ms);
        } else if (rng_.kind == RngKind::FirstPlayer) {
            event_log_->record_discrete(LogEventKind::FirstPlayer, rng_.result, rng_.actor_seat,
                                        static_cast<int16_t>(prev.prev_turn.active_seat),
                                        static_cast<int16_t>(rng_.result), now_ms);
        }
    }
}

void CommanderEngine::refresh_max_observed_seq() {
    auto track_seq = [this](uint16_t s) {
        const uint16_t sq = stamp_seq(s);
        if (seq_is_newer(sq, max_observed_seq_)) {
            max_observed_seq_ = sq;
        }
    };
    track_seq(table_cfg_.stamp);
    track_seq(monarch_.stamp);
    track_seq(initiative_.stamp);
    track_seq(turn_.stamp);
    track_seq(storm_.stamp);
    track_seq(day_night_.stamp);
    track_seq(rng_.stamp);
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        track_seq(life_[i].stamp);
        track_seq(counters_[i].stamp);
        for (uint8_t j = 0; j < kMaxSeats; ++j) {
            track_seq(cmd_dmg_[i][j].stamp);
        }
    }
}

bool CommanderEngine::apply_remote_sync(const StateSnapshot& remote, uint64_t now_ms) {
    if (remote.pod_id != pod_id_ || remote.sender_node_id == node_id_) {
        return false;
    }

    update_peer_presence(remote.sender_node_id, kNoSeat, remote.focus_seat, remote.focus_field, now_ms);
    if (remote.sender_is_host) {
        host_last_seen_ms_ = now_ms;
        if (is_host_ && remote.sender_node_id < node_id_) {
            is_host_ = false;
        }
    }
    if (is_host_ && remote.sender_node_id != 0) {
        assign_or_find_lease(remote.sender_node_id, kNoSeat, now_ms);
    }

    if (remote.game_epoch < game_epoch_) {
        return false;
    }

    bool changed = false;
    if (remote.game_epoch > game_epoch_) {
        adopt_remote_epoch(remote, now_ms);
        changed = true;
    } else {
        RemoteSyncBaseline prev{};
        prev.prev_monarch = monarch_.seat;
        prev.prev_init = initiative_.seat;
        prev.prev_turn = turn_;
        prev.prev_turn_elapsed_sec = live_turn_elapsed_sec(now_ms);
        prev.prev_storm = storm_.count;
        prev.prev_dn = day_night_.state;
        prev.prev_rng = rng_;
        for (uint8_t i = 0; i < kMaxSeats; ++i) {
            prev.prev_ko[i] = counters_[i].is_ko;
        }
        const bool track_log = (event_log_ != nullptr);
        if (track_log) {
            for (uint8_t i = 0; i < kMaxSeats; ++i) {
                prev.prev_life[i] = life_[i].value;
                prev.prev_ctr[i] = counters_[i];
                for (uint8_t j = 0; j < kMaxSeats; ++j) {
                    prev.prev_cmd[i][j] = cmd_dmg_[i][j];
                }
            }
        }

        bool cfg_u = false, mon_u = false, init_u = false, turn_u = false;
        bool storm_u = false, dn_u = false, rng_u = false;
        changed |= merge_remote_table_registers(remote, now_ms, cfg_u, mon_u, init_u, turn_u, storm_u, dn_u, rng_u);
        changed |= merge_remote_seat_registers(remote, now_ms, cfg_u, prev.prev_ko);

        if (track_log) {
            log_remote_coalesced_diffs(prev, turn_u, storm_u, now_ms);
            log_remote_discrete_events(prev, mon_u, init_u, turn_u, dn_u, rng_u, now_ms);
        }
    }

    refresh_max_observed_seq();
    return changed;
}

bool CommanderEngine::apply_remote_beacon(const BeaconInfo& beacon, uint64_t now_ms) {
    if (beacon.pod_id != pod_id_ || beacon.host_node_id == node_id_) {
        return false;
    }
    host_last_seen_ms_ = now_ms;
    update_peer_presence(beacon.host_node_id, beacon.slot_home_seat[beacon.writer_slot], 0x0F, FieldKind::None, now_ms);

    if (is_host_ && beacon.host_node_id < node_id_) {
        is_host_ = false;
    }

    if (!is_host_) {
        for (uint8_t i = 0; i < kMaxWriters; ++i) {
            slot_leases_[i] = beacon.slot_leases[i];
            slot_home_seat_[i] = beacon.slot_home_seat[i];
            if (beacon.slot_leases[i] == node_id_) {
                writer_slot_ = i;
            }
            if (beacon.slot_leases[i] != 0 && beacon.slot_leases[i] != node_id_) {
                update_peer_presence(beacon.slot_leases[i], beacon.slot_home_seat[i], 0x0F, FieldKind::None, now_ms);
            }
        }
    }

    if (beacon.game_epoch > game_epoch_ && game_epoch_ == 0) {
        if (!turn_.is_paused) {
            const uint64_t extra_ms = static_cast<uint64_t>(beacon.live_turn_elapsed_sec) * 1000ULL;
            local_turn_anchor_ms_ = (now_ms > extra_ms) ? (now_ms - extra_ms) : 0ULL;
        }
    }

    if (beacon.seat_profile_rev[home_seat_] != seat_profiles_[home_seat_].profile_rev) {
        dirty_profile_mask_ |= static_cast<uint8_t>(1U << home_seat_);
    }
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        if (s != home_seat_ && beacon.seat_profile_rev[s] != 0 &&
            seat_profiles_[s].profile_rev != beacon.seat_profile_rev[s]) {
            need_hello_request_ = true;
            break;
        }
    }
    return true;
}

bool CommanderEngine::apply_remote_hello(const HelloInfo& hello, uint64_t now_ms) {
    if (hello.pod_id != pod_id_ || hello.node_id == node_id_) {
        return false;
    }
    update_peer_presence(hello.node_id, hello.preferred_seat, 0x0F, FieldKind::None, now_ms);
    if (is_host_) {
        assign_or_find_lease(hello.node_id, hello.preferred_seat, now_ms);
        dirty_sync_ = true;
        for (uint8_t s = 0; s < kMaxSeats; ++s) {
            if (seat_profiles_[s].profile_rev != 0 &&
                (s != hello.preferred_seat || seat_profiles_[s].owner_node_id != 0)) {
                dirty_profile_mask_ |= static_cast<uint8_t>(1U << s);
            }
        }
    }
    return true;
}

int16_t CommanderEngine::seat_life(uint8_t seat) const {
    return (seat < kMaxSeats) ? life_[seat].value : 0;
}

int16_t CommanderEngine::seat_life_display(uint8_t seat, uint64_t now_ms) const {
    if (seat >= kMaxSeats) {
        return 0;
    }
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        const GestureSlot& g = gestures_[i];
        if (g.active && g.kind == FieldKind::Life && g.seat == seat &&
            (now_ms - g.last_input_ms) <= kGestureLockMs) {
            return static_cast<int16_t>(clamp_field_value(FieldKind::Life, g.anchor_value + g.pending_delta));
        }
    }
    return life_[seat].value;
}

int16_t CommanderEngine::seat_delta_preview(uint8_t seat, uint64_t now_ms) const {
    if (seat >= kMaxSeats) {
        return 0;
    }
    const DeltaPreview& p = life_previews_[seat];
    if (p.delta == 0 || (now_ms - p.last_edit_ms) > kDeltaPreviewMs) {
        return 0;
    }
    return p.delta;
}

const CountersRegister& CommanderEngine::seat_counters(uint8_t seat) const {
    static const CountersRegister kEmpty{};
    return (seat < kMaxSeats) ? counters_[seat] : kEmpty;
}

const CmdDmgRegister& CommanderEngine::cmd_damage(uint8_t target_seat, uint8_t source_seat) const {
    static const CmdDmgRegister kEmpty{};
    return (target_seat < kMaxSeats && source_seat < kMaxSeats) ? cmd_dmg_[target_seat][source_seat] : kEmpty;
}

uint16_t CommanderEngine::total_cmd_damage(uint8_t target_seat, uint8_t source_seat) const {
    if (target_seat >= kMaxSeats || source_seat >= kMaxSeats) {
        return 0;
    }
    const CmdDmgRegister& r = cmd_dmg_[target_seat][source_seat];
    return static_cast<uint16_t>(r.primary) + static_cast<uint16_t>(r.partner);
}

bool CommanderEngine::is_seat_lethal_cmd(uint8_t seat) const {
    if (seat >= kMaxSeats) {
        return false;
    }
    for (uint8_t src = 0; src < table_cfg_.seat_count; ++src) {
        const CmdDmgRegister& r = cmd_dmg_[seat][src];
        if (r.primary >= kLethalCmdrDamage || r.partner >= kLethalCmdrDamage) {
            return true;
        }
    }
    return false;
}

bool CommanderEngine::is_seat_at_lethal(uint8_t seat) const {
    if (seat >= table_cfg_.seat_count || seat >= kMaxSeats) {
        return false;
    }
    return life_[seat].value <= 0 || counters_[seat].poison >= kLethalPoison || is_seat_lethal_cmd(seat);
}

bool CommanderEngine::is_seat_ko(uint8_t seat) const {
    if (seat >= table_cfg_.seat_count || seat >= kMaxSeats) {
        return false;
    }
    return counters_[seat].is_ko;
}

bool CommanderEngine::is_seat_eliminated(uint8_t seat) const {
    if (seat >= kMaxSeats) {
        return true;
    }
    return counters_[seat].is_ko || is_seat_at_lethal(seat);
}

bool CommanderEngine::has_active_gesture_for_seat(uint8_t seat, uint64_t now_ms) const {
    for (uint8_t i = 0; i < kMaxGestures; ++i) {
        const GestureSlot& g = gestures_[i];
        if (g.active && g.seat == seat && (now_ms - g.last_input_ms) <= kGestureLockMs) {
            return true;
        }
    }
    return false;
}

bool CommanderEngine::seat_needs_lethal_prompt(uint8_t seat, uint64_t now_ms) const {
    if (seat >= table_cfg_.seat_count || seat >= kMaxSeats) {
        return false;
    }
    if (counters_[seat].is_ko || !is_seat_at_lethal(seat)) {
        return false;
    }
    if (has_active_gesture_for_seat(seat, now_ms)) {
        return false;
    }
    return ((lethal_suppressed_mask_ >> seat) & 1U) == 0U;
}

uint8_t CommanderEngine::living_seat_count() const {
    const uint8_t count = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);
    uint8_t living = 0;
    for (uint8_t s = 0; s < count; ++s) {
        if (!counters_[s].is_ko) {
            ++living;
        }
    }
    return living;
}

bool CommanderEngine::is_seat_remotely_edited(uint8_t seat, uint64_t now_ms) const {
    if (seat >= kMaxSeats) {
        return false;
    }
    for (uint8_t i = 0; i < kMaxWriters; ++i) {
        const PeerPresence& p = peers_[i];
        if (p.node_id != 0 && p.node_id != node_id_ &&
            p.focus_seat == seat && p.focus_field != FieldKind::None &&
            (now_ms - p.last_seen_ms) <= 1500ULL) {
            return true;
        }
    }
    return false;
}

void CommanderEngine::mark_sync_broadcasted(uint64_t now_ms) {
    dirty_sync_ = false;
    last_sync_tx_ms_ = now_ms;
}

bool CommanderEngine::should_broadcast_sync(uint64_t now_ms) const {
    return dirty_sync_ && (now_ms - last_sync_tx_ms_) >= kBroadcastThrottleMs;
}

bool CommanderEngine::should_broadcast_beacon(uint64_t now_ms) const {
    return is_host_ && (now_ms - last_beacon_tx_ms_) >= kBeaconIntervalMs;
}

void CommanderEngine::mark_beacon_broadcasted(uint64_t now_ms) {
    last_beacon_tx_ms_ = now_ms;
}

void CommanderEngine::recompute_effective_colors() {
    bool used[kMaxPaletteColors]{};
    const uint8_t sc = std::clamp(table_cfg_.seat_count, kMinSeats, kMaxSeats);

    auto assign_first_free = [&](uint8_t s) {
        const uint8_t pref = seat_profiles_[s].preferred_color_id;
        const uint8_t desired = (pref < kMaxPaletteColors) ? pref : static_cast<uint8_t>(s % kMaxPaletteColors);
        for (uint8_t off = 0; off < kMaxPaletteColors; ++off) {
            const uint8_t c = static_cast<uint8_t>((desired + off) % kMaxPaletteColors);
            if (!used[c]) {
                used[c] = true;
                effective_color_id_[s] = c;
                return;
            }
        }
        effective_color_id_[s] = desired;
    };

    // Pass 1: physical dial owners get priority among active seats
    for (uint8_t s = 0; s < sc; ++s) {
        if (seat_profiles_[s].owner_node_id != 0) {
            assign_first_free(s);
        }
    }
    // Pass 2: unclaimed / ephemeral guest active seats
    for (uint8_t s = 0; s < sc; ++s) {
        if (seat_profiles_[s].owner_node_id == 0) {
            assign_first_free(s);
        }
    }
    // Pass 3: inactive seats
    for (uint8_t s = sc; s < kMaxSeats; ++s) {
        assign_first_free(s);
    }
}

void CommanderEngine::project_owner_to_seat(uint64_t now_ms, bool apply_deck_counters) {
    if (home_seat_ >= kMaxSeats) {
        return;
    }
    SeatProfile& sp = seat_profiles_[home_seat_];
    sp = SeatProfile{};
    sp.owner_node_id = node_id_;
    sp.profile_rev = (owner_cfg_.profile_rev == 0) ? 1U : owner_cfg_.profile_rev;
    sp.is_ephemeral_guest = false;
    sp.preferred_color_id = (owner_cfg_.preferred_color_id < kMaxPaletteColors)
                                ? owner_cfg_.preferred_color_id
                                : kAutoColorId;
    sanitize_ascii_field(owner_cfg_.nickname, sp.nickname, 12, false);
    sanitize_ascii_field(owner_cfg_.arc_tag, sp.arc_tag, 4, true);
    if (sp.arc_tag[0] == '\0' && sp.nickname[0] != '\0') {
        derive_arc_tag(sp.nickname, sp.arc_tag);
    }

    if (owner_cfg_.active_deck_slot >= 0 && owner_cfg_.active_deck_slot < static_cast<int8_t>(kMaxDeckPresets)) {
        const DeckPreset& d = owner_cfg_.decks[owner_cfg_.active_deck_slot];
        if (d.used) {
            sanitize_ascii_field(d.deck_name, sp.deck_name, 16, false);
            sp.mana_mask = static_cast<uint8_t>(d.mana_mask & 0x3FU);
            sp.partner_enabled = d.partner_enabled;
            sp.auto_cmdr_life = d.auto_cmdr_life;
            sp.default_counter_focus = d.default_counter_focus;
            if (apply_deck_counters) {
                set_partner(home_seat_, d.partner_enabled, now_ms);
                set_auto_cmdr_life(home_seat_, d.auto_cmdr_life, now_ms);
            }
        } else {
            owner_cfg_.active_deck_slot = -1;
        }
    }

    recompute_effective_colors();
    dirty_profile_mask_ |= static_cast<uint8_t>(1U << home_seat_);
}

bool CommanderEngine::load_owner_from_nvs(uint64_t now_ms) {
    if (nvs_ == nullptr) {
        project_owner_to_seat(now_ms, false);
        return false;
    }
    uint8_t blob[kOwnerConfigBlobSize]{};
    size_t out_len = 0;
    if (!nvs_->load_owner_blob(blob, out_len)) {
        project_owner_to_seat(now_ms, false);
        return false;
    }
    DeviceOwnerConfig decoded{};
    if (!decode_owner_config_blob({blob, out_len}, decoded)) {
        project_owner_to_seat(now_ms, false);
        return false;
    }
    owner_cfg_ = decoded;
    project_owner_to_seat(now_ms, (is_host_ || game_epoch_ > 0));
    return true;
}

bool CommanderEngine::save_owner_to_nvs() const {
    if (nvs_ == nullptr) {
        return false;
    }
    uint8_t blob[kOwnerConfigBlobSize]{};
    const size_t n = encode_owner_config_blob(owner_cfg_, blob);
    if (n == 0) {
        return false;
    }
    return nvs_->save_owner_blob({blob, n});
}

void CommanderEngine::set_owner_config(const DeviceOwnerConfig& cfg, uint64_t now_ms, bool persist_nvs) {
    const uint8_t prev_rev = owner_cfg_.profile_rev;
    DeviceOwnerConfig clean = cfg;
    sanitize_ascii_field(cfg.nickname, clean.nickname, 12, false);
    sanitize_ascii_field(cfg.arc_tag, clean.arc_tag, 4, true);
    if (clean.arc_tag[0] == '\0' && clean.nickname[0] != '\0') {
        derive_arc_tag(clean.nickname, clean.arc_tag);
    }
    clean.preferred_color_id = (cfg.preferred_color_id < kMaxPaletteColors) ? cfg.preferred_color_id : kAutoColorId;
    clean.hw.dim.active_brightness_pct = std::clamp<uint8_t>(cfg.hw.dim.active_brightness_pct, 40U, 100U);
    clean.hw.dim.dim_brightness_pct = std::clamp<uint8_t>(cfg.hw.dim.dim_brightness_pct, 5U, 30U);
    clean.hw.adc_trim_mv = std::clamp<int16_t>(cfg.hw.adc_trim_mv, -300, 300);
    if (clean.active_deck_slot < -1 || clean.active_deck_slot >= static_cast<int8_t>(kMaxDeckPresets) ||
        (clean.active_deck_slot >= 0 && !clean.decks[clean.active_deck_slot].used)) {
        clean.active_deck_slot = -1;
    }
    for (auto& d : clean.decks) {
        sanitize_ascii_field(d.deck_name, d.deck_name, 16, false);
        d.mana_mask &= 0x3FU;
    }
    const uint8_t next_rev = (prev_rev >= 255U || prev_rev == 0U) ? 1U : static_cast<uint8_t>(prev_rev + 1U);
    clean.profile_rev = next_rev;

    owner_cfg_ = clean;
    project_owner_to_seat(now_ms, true);
    if (persist_nvs) {
        (void)save_owner_to_nvs();
    }
}

bool CommanderEngine::select_active_deck(int8_t slot, uint64_t now_ms, bool persist_nvs) {
    if (slot < -1 || slot >= static_cast<int8_t>(kMaxDeckPresets)) {
        return false;
    }
    if (slot >= 0 && !owner_cfg_.decks[slot].used) {
        return false;
    }
    owner_cfg_.active_deck_slot = slot;
    const uint8_t prev_rev = owner_cfg_.profile_rev;
    owner_cfg_.profile_rev = (prev_rev >= 255U || prev_rev == 0U) ? 1U : static_cast<uint8_t>(prev_rev + 1U);
    project_owner_to_seat(now_ms, true);
    if (persist_nvs) {
        (void)save_owner_to_nvs();
    }
    return true;
}

bool CommanderEngine::set_guest_seat_profile(uint8_t seat, const char* nickname, const char* arc_tag,
                                             uint8_t color_id, const char* deck_name, uint8_t mana_mask,
                                             uint64_t /*now_ms*/) {
    if (seat >= kMaxSeats || seat_profiles_[seat].owner_node_id != 0) {
        return false;
    }
    SeatProfile& sp = seat_profiles_[seat];
    const uint8_t prev_rev = sp.profile_rev;
    sp = SeatProfile{};
    sp.owner_node_id = 0;
    sp.is_ephemeral_guest = true;
    sp.profile_rev = (prev_rev >= 255U || prev_rev == 0U) ? 1U : static_cast<uint8_t>(prev_rev + 1U);
    sp.preferred_color_id = (color_id < kMaxPaletteColors) ? color_id : kAutoColorId;
    sp.mana_mask = static_cast<uint8_t>(mana_mask & 0x3FU);
    sanitize_ascii_field(nickname, sp.nickname, 12, false);
    sanitize_ascii_field(arc_tag, sp.arc_tag, 4, true);
    if (sp.arc_tag[0] == '\0' && sp.nickname[0] != '\0') {
        derive_arc_tag(sp.nickname, sp.arc_tag);
    }
    sanitize_ascii_field(deck_name, sp.deck_name, 16, false);

    recompute_effective_colors();
    dirty_profile_mask_ |= static_cast<uint8_t>(1U << seat);
    return true;
}

void CommanderEngine::reset_guest_profiles(uint64_t /*now_ms*/) {
    bool any = false;
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        if (seat_profiles_[s].owner_node_id == 0 &&
            (seat_profiles_[s].is_ephemeral_guest || seat_profiles_[s].profile_rev != 0)) {
            const uint8_t next_rev = (seat_profiles_[s].profile_rev >= 255U || seat_profiles_[s].profile_rev == 0U)
                                         ? 1U
                                         : static_cast<uint8_t>(seat_profiles_[s].profile_rev + 1U);
            seat_profiles_[s] = SeatProfile{};
            seat_profiles_[s].profile_rev = next_rev;
            dirty_profile_mask_ |= static_cast<uint8_t>(1U << s);
            any = true;
        }
    }
    if (any) {
        recompute_effective_colors();
    }
}

const SeatProfile& CommanderEngine::seat_profile(uint8_t seat) const {
    static const SeatProfile kEmpty{};
    return (seat < kMaxSeats) ? seat_profiles_[seat] : kEmpty;
}

uint8_t CommanderEngine::effective_seat_color(uint8_t seat) const {
    return (seat < kMaxSeats) ? effective_color_id_[seat] : 0U;
}

uint32_t CommanderEngine::effective_seat_color_hex(uint8_t seat) const {
    return kSeatPaletteHex[effective_seat_color(seat) % kMaxPaletteColors];
}

bool CommanderEngine::apply_remote_seat_profile(uint8_t seat, const SeatProfile& remote,
                                                bool /*sender_is_host*/, uint64_t /*now_ms*/) {
    if (seat >= kMaxSeats) {
        return false;
    }
    if (seat == home_seat_ && remote.owner_node_id != node_id_) {
        // Re-assert our own seat profile if another peer still holds stale info
        dirty_profile_mask_ |= static_cast<uint8_t>(1U << home_seat_);
        return false;
    }

    const SeatProfile& local = seat_profiles_[seat];
    if (local.owner_node_id != 0 && remote.owner_node_id == 0) {
        return false;
    }
    if (local.owner_node_id == remote.owner_node_id) {
        if (remote.profile_rev == local.profile_rev && local.profile_rev != 0) {
            return false;
        }
        const uint8_t diff = static_cast<uint8_t>(remote.profile_rev - local.profile_rev);
        if (local.profile_rev != 0 && (diff == 0 || diff >= 128U)) {
            return false;
        }
    }

    SeatProfile clean = remote;
    sanitize_ascii_field(remote.nickname, clean.nickname, 12, false);
    sanitize_ascii_field(remote.arc_tag, clean.arc_tag, 4, true);
    if (clean.arc_tag[0] == '\0' && clean.nickname[0] != '\0') {
        derive_arc_tag(clean.nickname, clean.arc_tag);
    }
    sanitize_ascii_field(remote.deck_name, clean.deck_name, 16, false);
    clean.preferred_color_id = (remote.preferred_color_id < kMaxPaletteColors)
                                   ? remote.preferred_color_id
                                   : kAutoColorId;
    clean.mana_mask &= 0x3FU;
    if (clean.owner_node_id != 0) {
        clean.is_ephemeral_guest = false;
    }

    seat_profiles_[seat] = clean;
    recompute_effective_colors();
    return true;
}

uint8_t CommanderEngine::next_dirty_profile_seat() const {
    for (uint8_t s = 0; s < kMaxSeats; ++s) {
        if ((dirty_profile_mask_ & (1U << s)) != 0U) {
            return s;
        }
    }
    return kNoSeat;
}

void CommanderEngine::clear_dirty_profile_seat(uint8_t seat) {
    if (seat < kMaxSeats) {
        dirty_profile_mask_ &= static_cast<uint8_t>(~(1U << seat));
    }
}

bool CommanderEngine::consume_hello_request(uint64_t now_ms) {
    if (!need_hello_request_ || (now_ms - last_hello_tx_ms_) < 500ULL) {
        return false;
    }
    need_hello_request_ = false;
    last_hello_tx_ms_ = now_ms;
    return true;
}

void CommanderEngine::observe_nearby_pod(uint16_t pod_id, uint8_t wifi_channel, uint64_t now_ms) {
    if (pod_id == pod_id_) {
        return;
    }
    const uint32_t now_sec = static_cast<uint32_t>(now_ms / 1000ULL);
    const uint8_t eff_ch = (wifi_channel >= 1 && wifi_channel <= 13)
                               ? wifi_channel
                               : offline_channel_for_pod(pod_id);

    size_t empty_idx = kMaxObservedPods;
    size_t expired_idx = kMaxObservedPods;
    size_t oldest_idx = 0;

    for (size_t i = 0; i < kMaxObservedPods; ++i) {
        ObservedPod& o = observed_pods_[i];
        if (o.active != 0 && o.pod_id == pod_id) {
            o.last_seen_sec = now_sec;
            o.wifi_channel = eff_ch;
            return;
        }
        if (o.active == 0) {
            if (empty_idx == kMaxObservedPods) empty_idx = i;
            continue;
        }
        if (now_sec >= o.last_seen_sec && (now_sec - o.last_seen_sec) > 30U && expired_idx == kMaxObservedPods) {
            expired_idx = i;
        }
        if (o.last_seen_sec < observed_pods_[oldest_idx].last_seen_sec) {
            oldest_idx = i;
        }
    }

    const size_t dst = (empty_idx < kMaxObservedPods) ? empty_idx
                       : ((expired_idx < kMaxObservedPods) ? expired_idx : oldest_idx);
    observed_pods_[dst].last_seen_sec = now_sec;
    observed_pods_[dst].pod_id = pod_id;
    observed_pods_[dst].wifi_channel = eff_ch;
    observed_pods_[dst].active = 1;
}

uint8_t CommanderEngine::nearby_pod_count(uint64_t now_ms) const {
    const uint32_t now_sec = static_cast<uint32_t>(now_ms / 1000ULL);
    uint8_t cnt = 0;
    for (const auto& o : observed_pods_) {
        if (o.active != 0 && o.pod_id != pod_id_ &&
            now_sec >= o.last_seen_sec && (now_sec - o.last_seen_sec) <= 30U) {
            ++cnt;
        }
    }
    return cnt;
}

bool CommanderEngine::is_pod_id_observed(uint16_t candidate, uint64_t now_ms) const {
    const uint32_t now_sec = static_cast<uint32_t>(now_ms / 1000ULL);
    for (const auto& o : observed_pods_) {
        if (o.active != 0 && o.pod_id == candidate &&
            now_sec >= o.last_seen_sec && (now_sec - o.last_seen_sec) <= 30U) {
            return true;
        }
    }
    return false;
}

uint16_t CommanderEngine::find_available_pod_id(uint32_t entropy, uint64_t now_ms) const {
    static constexpr uint8_t kChannels[3] = {6, 1, 11};
    const uint32_t now_sec = static_cast<uint32_t>(now_ms / 1000ULL);
    uint16_t ch_counts[3]{};

    for (const auto& o : observed_pods_) {
        if (o.active != 0 && o.pod_id != pod_id_ &&
            now_sec >= o.last_seen_sec && (now_sec - o.last_seen_sec) <= 30U) {
            const uint8_t ch = (o.wifi_channel == 1 || o.wifi_channel == 6 || o.wifi_channel == 11)
                                   ? o.wifi_channel
                                   : offline_channel_for_pod(o.pod_id);
            for (int c = 0; c < 3; ++c) {
                if (ch == kChannels[c]) {
                    ++ch_counts[c];
                    break;
                }
            }
        }
    }

    int best_idx = 0;
    for (int c = 1; c < 3; ++c) {
        if (ch_counts[c] < ch_counts[best_idx]) {
            best_idx = c;
        }
    }
    const uint8_t target_ch = kChannels[best_idx];

    uint32_t rng = entropy ^ node_id_ ^ static_cast<uint32_t>(now_ms * 2654435761UL);
    if (rng == 0U) rng = 0x9E3779B9U;

    for (uint32_t step = 0; step < 256U; ++step) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const uint16_t cand = static_cast<uint16_t>(1000U + (rng % 9000U));
        if (cand != pod_id_ && !is_pod_id_observed(cand, now_ms) && offline_channel_for_pod(cand) == target_ch) {
            return cand;
        }
    }

    for (uint32_t off = 0; off < 9000U; ++off) {
        const uint16_t cand = static_cast<uint16_t>(1000U + ((rng + off) % 9000U));
        if (cand != pod_id_ && !is_pod_id_observed(cand, now_ms) && offline_channel_for_pod(cand) == target_ch) {
            return cand;
        }
    }

    for (uint32_t off = 0; off < 9000U; ++off) {
        const uint16_t cand = static_cast<uint16_t>(1000U + ((rng + off) % 9000U));
        if (cand != pod_id_ && !is_pod_id_observed(cand, now_ms)) {
            return cand;
        }
    }
    return 1001U;
}

} // namespace core
