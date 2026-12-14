#pragma once

#include "core/commander_types.hpp"
#include "core/event_log.hpp"
#include "hal/nvs_store.hpp"
#include <cstdint>

namespace core {

class CommanderEngine {
public:
    static constexpr uint8_t kMaxGestures = 8;
    static constexpr uint8_t kMaxObservedPods = 48;

    void attach_event_log(GameEventLog* log) { event_log_ = log; }
    const GameEventLog* event_log() const { return event_log_; }
    GameEventLog* event_log() { return event_log_; }
    void attach_nvs(hal::INvsStore* nvs) { nvs_ = nvs; }
    hal::INvsStore* nvs() const { return nvs_; }

    void init(uint32_t node_id, uint8_t home_seat, uint16_t pod_id, bool start_as_host, uint64_t now_ms);

    // Per-dial NVS Owner Config & Ephemeral RAM Guest Profiles
    bool load_owner_from_nvs(uint64_t now_ms);
    bool save_owner_to_nvs() const;
    const DeviceOwnerConfig& owner_config() const { return owner_cfg_; }
    void set_owner_config(const DeviceOwnerConfig& cfg, uint64_t now_ms, bool persist_nvs = true);
    bool select_active_deck(int8_t slot, uint64_t now_ms, bool persist_nvs = true);

    bool set_guest_seat_profile(uint8_t seat, const char* nickname, const char* arc_tag,
                                uint8_t color_id, const char* deck_name, uint8_t mana_mask, uint64_t now_ms);
    void reset_guest_profiles(uint64_t now_ms);
    const SeatProfile& seat_profile(uint8_t seat) const;
    uint8_t effective_seat_color(uint8_t seat) const;
    uint32_t effective_seat_color_hex(uint8_t seat) const;

    // Identity & pod configuration
    void set_pod_id(uint16_t pod_id, uint64_t now_ms);
    uint16_t pod_id() const { return pod_id_; }
    uint32_t node_id() const { return node_id_; }
    uint8_t home_seat() const { return home_seat_; }
    void set_home_seat(uint8_t seat);
    uint8_t writer_slot() const { return writer_slot_; }
    bool is_host() const { return is_host_; }
    uint16_t game_epoch() const { return game_epoch_; }

    // Local focus hint (broadcast in StateSyncPacket aux byte)
    void set_local_focus(uint8_t seat, FieldKind field);
    uint8_t local_focus_seat() const { return local_focus_seat_; }
    FieldKind local_focus_field() const { return local_focus_field_; }

    // Spin-anchored relative input mutations
    void adjust_life(uint8_t seat, int16_t delta, uint64_t now_ms);
    void adjust_cmdr_damage(uint8_t target_seat, uint8_t source_seat, bool is_partner, int16_t delta, uint64_t now_ms);
    void adjust_counter(uint8_t seat, FieldKind counter_kind, int16_t delta, uint64_t now_ms);
    void adjust_storm(int16_t delta, uint64_t now_ms);

    // Absolute target-value mutations (e.g., from Host-proxied smartphone JSON)
    void set_life_target(uint8_t seat, int16_t target_life, uint64_t now_ms);
    void set_cmdr_damage_target(uint8_t target_seat, uint8_t source_seat, bool is_partner,
                                uint8_t target_dmg, bool apply_auto_life, uint64_t now_ms);
    void set_counter_target(uint8_t seat, FieldKind counter_kind, uint8_t target_val, uint64_t now_ms);
    void set_storm_target(uint8_t target_val, uint64_t now_ms);

    // Toggleable flags & table actions
    void toggle_partner(uint8_t seat, uint64_t now_ms);
    void set_partner(uint8_t seat, bool enabled, uint64_t now_ms);
    void toggle_auto_cmdr_life(uint8_t seat, uint64_t now_ms);
    void set_auto_cmdr_life(uint8_t seat, bool enabled, uint64_t now_ms);
    void toggle_monarch(uint8_t seat, uint64_t now_ms);
    void toggle_initiative(uint8_t seat, uint64_t now_ms);
    void toggle_citys_blessing(uint8_t seat, uint64_t now_ms);
    void set_citys_blessing(uint8_t seat, bool enabled, uint64_t now_ms);
    void cycle_day_night(uint64_t now_ms);
    void set_day_night(DayNight state, uint64_t now_ms);

    // Event-only Turn / Clock / RNG / New Game / KO & Victory
    void pass_turn(uint64_t now_ms);
    void toggle_pause_clock(uint64_t now_ms);
    void pick_random_first_player(uint32_t entropy, uint64_t now_ms, uint8_t actor_seat = kNoSeat);
    uint8_t trigger_rng(uint8_t actor_seat, RngKind kind, uint32_t entropy, uint64_t now_ms);
    void reset_new_game(uint8_t seat_count, int16_t starting_life, uint64_t now_ms);
    void set_table_config(uint8_t seat_count, int16_t starting_life, uint64_t now_ms);

    void set_seat_ko(uint8_t seat, bool ko, bool manual_scoop, uint64_t now_ms);
    void dismiss_lethal_prompt(uint8_t seat);
    void dismiss_victory();
    void request_checkpoint_save() { checkpoint_dirty_ = true; }
    bool consume_checkpoint_dirty();

    // Checkpoint restore & Wire Version Mismatch Guard
    void enter_discovery_standby();
    void promote_after_recovery(bool be_host, uint64_t now_ms);
    void decline_checkpoint_and_reset(bool be_host, uint64_t now_ms);
    bool restore_from_checkpoint(const StateSnapshot& snap, const SeatProfile profiles[kMaxSeats], uint64_t now_ms);
    void set_resume_prompt_pending(bool pending) { resume_pending_ = pending; }
    bool is_resume_prompt_pending() const { return resume_pending_; }
    void submit_resume_decision(bool accept);
    bool consume_resume_decision(bool& out_accept);
    void report_protocol_mismatch(uint8_t remote_ver, uint64_t now_ms);
    void dismiss_protocol_mismatch();
    const ProtocolMismatchState& protocol_mismatch() const { return proto_mismatch_; }

    // Periodic maintenance (delta preview expiry, gesture lock expiry, log flush, host failover)
    void tick(uint64_t now_ms);

    // Network serialization / CRDT merge
    StateSnapshot export_snapshot(uint64_t now_ms) const;
    BeaconInfo export_beacon(uint8_t wifi_channel, uint64_t now_ms) const;
    HelloInfo export_hello(uint8_t cap_flags) const;

    bool apply_remote_sync(const StateSnapshot& remote, uint64_t now_ms);
    bool apply_remote_beacon(const BeaconInfo& beacon, uint64_t now_ms);
    bool apply_remote_hello(const HelloInfo& hello, uint64_t now_ms);
    bool apply_remote_seat_profile(uint8_t seat, const SeatProfile& remote, bool sender_is_host, uint64_t now_ms);

    uint8_t next_dirty_profile_seat() const;
    void clear_dirty_profile_seat(uint8_t seat);
    bool consume_hello_request(uint64_t now_ms);

};
} // namespace core
