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

    // State readouts
    int16_t seat_life(uint8_t seat) const;
    int16_t seat_life_display(uint8_t seat, uint64_t now_ms) const;
    int16_t seat_delta_preview(uint8_t seat, uint64_t now_ms) const;
    const CountersRegister& seat_counters(uint8_t seat) const;
    const CmdDmgRegister& cmd_damage(uint8_t target_seat, uint8_t source_seat) const;
    uint16_t total_cmd_damage(uint8_t target_seat, uint8_t source_seat) const;
    bool is_seat_lethal_cmd(uint8_t seat) const;
    bool is_seat_at_lethal(uint8_t seat) const;
    bool is_seat_ko(uint8_t seat) const;
    bool is_seat_eliminated(uint8_t seat) const;
    bool has_active_gesture_for_seat(uint8_t seat, uint64_t now_ms) const;
    bool seat_needs_lethal_prompt(uint8_t seat, uint64_t now_ms) const;
    uint8_t living_seat_count() const;
    bool is_victory_active() const { return victory_latched_ && !victory_dismissed_; }
    uint8_t victory_winner_seat() const { return victory_winner_seat_; }

    const TableConfigRegister& table_config() const { return table_cfg_; }
    uint8_t seat_count() const { return table_cfg_.seat_count; }
    uint8_t monarch_seat() const { return monarch_.seat; }
    uint8_t initiative_seat() const { return initiative_.seat; }
    const TurnRegister& turn() const { return turn_; }
    uint8_t storm_count() const { return storm_.count; }
    DayNight day_night() const { return day_night_.state; }
    const TableRngRegister& table_rng() const { return rng_; }
    uint16_t live_turn_elapsed_sec(uint64_t now_ms) const;
    uint8_t seat_presence_mask() const;

    uint32_t slot_lease(uint8_t slot) const { return slot < kMaxWriters ? slot_leases_[slot] : 0; }
    bool is_seat_remotely_edited(uint8_t seat, uint64_t now_ms) const;

    // Nearby pod discovery & collision-free channel-aware PIN selection
    void observe_nearby_pod(uint16_t pod_id, uint8_t wifi_channel, uint64_t now_ms);
    uint8_t nearby_pod_count(uint64_t now_ms) const;
    bool is_pod_id_observed(uint16_t candidate, uint64_t now_ms) const;
    uint16_t find_available_pod_id(uint32_t entropy, uint64_t now_ms) const;

    bool needs_sync_broadcast() const { return dirty_sync_; }
    void mark_sync_broadcasted(uint64_t now_ms);
    bool should_broadcast_sync(uint64_t now_ms) const;
    bool should_broadcast_beacon(uint64_t now_ms) const;
    void mark_beacon_broadcasted(uint64_t now_ms);

private:
    void reset_registers(uint8_t seat_count, int16_t starting_life);
    void ensure_active_epoch();
    uint16_t next_stamp(uint16_t current_stamp);
    int32_t read_field_value(FieldKind kind, uint8_t seat, uint8_t sub) const;
    void write_field_value(FieldKind kind, uint8_t seat, uint8_t sub, int32_t value);
    int32_t clamp_field_value(FieldKind kind, int32_t raw) const;
    int32_t apply_anchored_delta(FieldKind kind, uint8_t seat, uint8_t sub, int16_t delta, uint64_t now_ms);
    void record_life_preview(uint8_t seat, int16_t applied_delta, uint64_t now_ms);
    void log_field_coalesced(FieldKind kind, uint8_t seat, uint8_t sub,
                             int32_t prev_val, int32_t new_val, uint64_t now_ms);
    GestureSlot* find_or_alloc_gesture(FieldKind kind, uint8_t seat, uint8_t sub, uint64_t now_ms);
    void clear_all_gestures();

    void update_peer_presence(uint32_t peer_id, uint8_t seat, uint8_t focus_seat, FieldKind focus_field, uint64_t now_ms);
    uint8_t assign_or_find_lease(uint32_t peer_id, uint8_t home_seat, uint64_t now_ms);
    void maybe_failover_host(uint64_t now_ms);
    void project_owner_to_seat(uint64_t now_ms, bool apply_deck_counters);
    void recompute_effective_colors();
    void clear_lethal_suppression_if_recovered(uint8_t seat);
    void update_victory_state(uint64_t now_ms);

    struct RemoteSyncBaseline;
    void adopt_remote_epoch(const StateSnapshot& remote, uint64_t now_ms);
    bool merge_remote_table_registers(const StateSnapshot& remote, uint64_t now_ms,
                                      bool& cfg_updated, bool& monarch_updated, bool& init_updated,
                                      bool& turn_updated, bool& storm_updated, bool& dn_updated,
                                      bool& rng_updated);
    bool merge_remote_seat_registers(const StateSnapshot& remote, uint64_t now_ms,
                                     bool cfg_updated, const bool prev_ko[kMaxSeats]);
    void log_remote_coalesced_diffs(const RemoteSyncBaseline& prev, bool turn_updated,
                                    bool storm_updated, uint64_t now_ms);
    void log_remote_discrete_events(const RemoteSyncBaseline& prev, bool monarch_updated,
                                    bool init_updated, bool turn_updated, bool dn_updated,
                                    bool rng_updated, uint64_t now_ms);
    void refresh_max_observed_seq();

    uint32_t node_id_{1};
    uint16_t pod_id_{0};
    uint16_t game_epoch_{0};
    uint16_t max_observed_seq_{0};
    uint8_t home_seat_{0};
    uint8_t writer_slot_{0};
    bool is_host_{false};
    bool dirty_sync_{false};
    bool need_hello_request_{false};
    uint8_t dirty_profile_mask_{0};
    uint8_t lethal_suppressed_mask_{0};
    uint8_t victory_winner_seat_{kNoSeat};
    bool victory_latched_{false};
    bool victory_dismissed_{false};
    bool checkpoint_dirty_{false};
    bool resume_pending_{false};
    int8_t resume_decision_{0};
    ProtocolMismatchState proto_mismatch_{};

    uint8_t local_focus_seat_{0};
    FieldKind local_focus_field_{FieldKind::Life};

    uint64_t local_turn_anchor_ms_{0};
    uint64_t host_last_seen_ms_{0};
    uint64_t last_sync_tx_ms_{0};
    uint64_t last_beacon_tx_ms_{0};
    uint64_t last_hello_tx_ms_{0};

    TableConfigRegister table_cfg_{};
    FlagSeatRegister monarch_{};
    FlagSeatRegister initiative_{};
    TurnRegister turn_{};
    StormRegister storm_{};
    DayNightRegister day_night_{};
    TableRngRegister rng_{};

    LifeRegister life_[kMaxSeats]{};
    CountersRegister counters_[kMaxSeats]{};
    CmdDmgRegister cmd_dmg_[kMaxSeats][kMaxSeats]{};

    DeviceOwnerConfig owner_cfg_{};
    SeatProfile seat_profiles_[kMaxSeats]{};
    uint8_t effective_color_id_[kMaxSeats]{0, 1, 2, 3, 4, 5};

    GestureSlot gestures_[kMaxGestures]{};
    DeltaPreview life_previews_[kMaxSeats]{};

    uint32_t slot_leases_[kMaxWriters]{};
    uint8_t slot_home_seat_[kMaxWriters]{kNoSeat, kNoSeat, kNoSeat, kNoSeat,
                                       kNoSeat, kNoSeat, kNoSeat, kNoSeat};
    PeerPresence peers_[kMaxWriters]{};
    ObservedPod observed_pods_[kMaxObservedPods]{};

    GameEventLog* event_log_{nullptr};
    hal::INvsStore* nvs_{nullptr};
};

static_assert(sizeof(CommanderEngine) <= 4096, "CommanderEngine must fit within 4KB static SRAM budget");

} // namespace core
