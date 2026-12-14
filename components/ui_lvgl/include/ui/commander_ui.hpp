#pragma once

#include "core/commander_engine.hpp"
#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"
#include "ui/radial_layout.hpp"
#include "ui/vector_icons.hpp"
#include "lvgl.h"

#include <cstdint>
#include <string_view>

namespace ui {

enum class ScreenMode : uint8_t {
    MainLife = 0,
    CmdrDamage = 1,
    Counters = 2,
    TurnDice = 3,
    PodQr = 4,
    DeckSelect = 5,
    OwnerSettings = 6,
    NewGame = 7,
    OtaUpdate = 8,
    Diagnostics = 9,
    ResumeMatch = 10
};

class CommanderUi {
public:
    static constexpr uint64_t kRngTumbleMs = 350ULL;
    static constexpr uint64_t kRngAutoDismissMs = 5000ULL;
    static constexpr uint64_t kResetHoldMs = 1500ULL;

    void init(hal::IBoardHal& hal, core::CommanderEngine& engine, hal::INvsStore* nvs,
              uint64_t now_ms, lv_display_t* disp = nullptr);
    void set_join_url(const char* url);
    void set_ota_status(const core::OtaStatusSnapshot& st);
    bool consume_ota_check_request() {
        const bool v = req_ota_check_;
        req_ota_check_ = false;
        return v;
    }
    bool consume_ota_install_request() {
        const bool v = req_ota_install_;
        req_ota_install_ = false;
        return v;
    }
    void set_screen_mode(ScreenMode mode, uint64_t now_ms);
    void start_pin_edit(uint64_t now_ms);
    ScreenMode screen_mode() const { return mode_; }
    bool is_editing_pin() const { return editing_pin_; }
    uint8_t pin_digit_cursor() const { return pin_digit_cursor_; }
    void set_counter_page(uint8_t page, uint64_t now_ms);
    uint8_t counter_page() const { return ctr_page_; }
    core::FieldKind selected_counter() const { return selected_counter_; }
    core::ScreenRotation screen_rotation() const {
        return engine_ ? engine_->owner_config().hw.rotation : core::ScreenRotation::Rot0;
    }
    bool is_dimmed() const { return is_dimmed_; }
    bool is_phone_setup_mode() const { return phone_setup_mode_; }
    uint8_t settings_page() const { return settings_page_; }
    bool consume_rotation_changed() {
        const bool ch = rotation_changed_;
        rotation_changed_ = false;
        return ch;
    }

    void update(uint64_t now_ms);

    // Inspection & headless test helpers
    uint8_t editing_seat() const { return editing_seat_; }
    uint8_t cmdr_source_seat() const { return cmdr_src_seat_; }
    std::string_view current_qr_url() const { return qr_rendered_url_; }
    bool is_proxy_edit_active() const;
    bool is_delta_badge_visible() const;
    bool is_dock_visible() const;
    std::string_view delta_badge_text() const;
    std::string_view life_label_text() const;
    std::string_view header_label_text() const;
    std::string_view sub_title_text() const;
    std::string_view sub_value_text() const;

    bool is_rng_overlay_active() const { return rng_overlay_active_; }
    bool is_rng_overlay_settled() const { return rng_overlay_active_ && rng_settled_; }
    std::string_view rng_overlay_title_text() const;
    bool sub_button_center(uint8_t idx, int32_t& out_x, int32_t& out_y) const;

    bool is_lethal_prompt_visible() const;
    bool is_victory_overlay_active() const;
    bool is_resume_prompt_active() const;
    bool is_protocol_mismatch_visible() const;
    bool is_low_battery_badge_visible() const;
    void trigger_lethal_confirm(uint64_t now_ms);
    void trigger_lethal_still_alive(uint64_t now_ms);
    void trigger_resume_accept(uint64_t now_ms);
    void trigger_resume_new_game(uint64_t now_ms);

private:
    enum class TouchGestureState : uint8_t {
        Idle = 0,
        Pressed = 1,
        ScrubActive = 2
    };

    void build_widgets();
    void build_opponent_arc_widgets();
    void build_main_hub_widgets();
    void build_subview_modal_widgets();
    void build_alert_and_overlay_widgets();
    void handle_input(uint64_t now_ms);
    bool handle_rng_overlay_input(const hal::InputSnapshot& in, int32_t tx, int32_t ty, uint64_t now_ms);
    void handle_bezel_button(const hal::InputSnapshot& in, uint64_t now_ms);
    void handle_touch_gesture(const hal::InputSnapshot& in, int32_t tx, int32_t ty, uint64_t now_ms);
    void update_idle_auto_revert(uint64_t now_ms);
    void apply_rotary_steps(int16_t steps, uint64_t now_ms);
    void handle_touch_tap(int32_t x, int32_t y, uint64_t now_ms);
    void handle_touch_long_press(int32_t x, int32_t y, uint64_t now_ms);
    void handle_subview_button_press(int32_t x, int32_t y, uint64_t now_ms);
    void handle_counters_button(int hit, uint64_t now_ms);
    void handle_turn_or_newgame_button(int hit, uint64_t now_ms);
    void handle_pod_or_deck_button(int hit, uint64_t now_ms);
    void handle_owner_settings_button(int hit, uint64_t now_ms);
    void handle_ota_or_diag_button(int hit, uint64_t now_ms);
    int opponent_at_polar(float r_pct, float clock_deg) const;
    int dock_pill_at_polar(float r_pct, float clock_deg) const;

    void open_rng_overlay(uint64_t now_ms, bool touch_was_down);
    void refresh_ui(uint64_t now_ms);
    void refresh_theme_bg(uint64_t now_ms);
    void refresh_main_hub(uint64_t now_ms);
    void refresh_main_chips();
    void refresh_main_alerts(uint64_t now_ms);
    void refresh_opponent_arcs(uint64_t now_ms);
    void refresh_subview(uint64_t now_ms);
    void set_sub_button(uint8_t idx, int32_t x_off, int32_t y_off, int32_t w, int32_t h,
                        const char* txt, uint32_t bg_hex, uint32_t border_hex,
                        VectorIconKind icon = VectorIconKind::None, uint32_t icon_fg = 0xF8FAFCU);
    void refresh_counters_subview();
    void refresh_turn_or_newgame_subview(uint64_t now_ms);
    void refresh_pod_or_deck_subview(uint64_t now_ms);
    void refresh_owner_settings_subview();
    void refresh_ota_or_diag_subview();
    void refresh_rng_overlay(uint64_t now_ms);
    void refresh_victory_overlay(uint64_t now_ms);
    void update_qr_payload();
    void sync_focus_hint();
    void emit_haptic(hal::HapticEffect effect);
    void set_backlight_if_changed(uint8_t pct);
    void format_seat_short(uint8_t seat, char* out, size_t cap) const;
    void format_seat_tag(uint8_t seat, char* out, size_t cap) const;

    hal::IBoardHal* hal_{nullptr};
    core::CommanderEngine* engine_{nullptr};
    hal::INvsStore* nvs_{nullptr};
    lv_display_t* disp_{nullptr};

    uint16_t dia_{360};
    int32_t cx_{180};
    int32_t cy_{180};
    UiTypography typo_{};

    ScreenMode mode_{ScreenMode::MainLife};
    uint8_t ctr_page_{0};
    uint8_t editing_seat_{0};
    uint8_t cmdr_src_seat_{1};
    bool cmdr_partner_slot_{false};
    core::FieldKind selected_counter_{core::FieldKind::Poison};
    uint8_t pin_digit_cursor_{0};
    uint16_t draft_pin_{0};
    bool editing_pin_{false};
    uint8_t new_game_seats_{core::kDefaultSeats};
    int16_t new_game_life_{core::kDefaultStartingLife};
    int8_t deck_cursor_{-1};
    uint8_t settings_page_{0};
    bool phone_setup_mode_{false};
    uint8_t editing_text_mode_{0}; // 0=none, 1=nickname, 2=arc_tag
    uint8_t wheel_idx_{0};
    char text_draft_[13]{};
    bool is_dimmed_{false};
    bool wake_swallow_touch_{false};
    uint8_t current_bl_pct_{0xFF};
    bool rotation_changed_{false};
    core::ScreenRotation last_rot_{core::ScreenRotation::Rot0};
    bool has_prev_detent_{false};
    uint64_t last_detent_ms_{0};
    uint16_t last_turn_epoch_{0};
    uint8_t last_turn_seat_{core::kNoSeat};

    uint64_t last_activity_ms_{0};
    uint64_t reset_hint_until_ms_{0};
    bool holding_reset_{false};
    bool prev_button_pressed_{false};
    bool prev_touch_pressed_{false};

    // Motion-disambiguated touch state
    TouchGestureState touch_state_{TouchGestureState::Idle};
    int32_t press_x_{0};
    int32_t press_y_{0};
    uint64_t press_ms_{0};
    bool long_press_fired_{false};
    float scrub_last_deg_{0.0f};
    float scrub_accum_deg_{0.0f};

    // RNG full-screen takeover state
    uint16_t last_seen_rng_epoch_{0};
    uint16_t last_seen_rng_stamp_{0};
    bool rng_overlay_active_{false};
    bool rng_settled_{false};
    bool rng_wait_release_{false};
    bool rng_touch_down_{false};
    int32_t rng_press_x_{0};
    int32_t rng_press_y_{0};
    uint64_t rng_overlay_start_ms_{0};
    uint8_t rng_last_tumble_step_{0xFF};
    RngArtSpec rng_art_spec_{};

    char join_url_[96]{"http://192.168.4.1:8080/"};
    char qr_rendered_url_[112]{};

    // LVGL widgets
    lv_obj_t* root_{nullptr};
    lv_obj_t* theme_bg_obj_{nullptr};
    ThemeBgSpec theme_bg_spec_{};
    lv_obj_t* proxy_ring_{nullptr};
    lv_obj_t* header_lbl_{nullptr};
    lv_obj_t* life_lbl_{nullptr};
    lv_obj_t* delta_lbl_{nullptr};
    lv_obj_t* noenc_minus_lbl_{nullptr};
    lv_obj_t* noenc_plus_lbl_{nullptr};

    // Home active counter/designation chips
    static constexpr uint8_t kMaxHomeChips = 5;
    lv_obj_t* chips_row_{nullptr};
    lv_obj_t* chip_objs_[kMaxHomeChips]{};
    lv_obj_t* chip_icons_[kMaxHomeChips]{};
    lv_obj_t* chip_lbls_[kMaxHomeChips]{};
    VectorIconSpec chip_icon_specs_[kMaxHomeChips]{};

    // Opponent arcs (up to 5 opponents)
    static constexpr uint8_t kMaxOpponents = 5;
    lv_obj_t* opp_arcs_[kMaxOpponents]{};
    lv_obj_t* opp_labels_[kMaxOpponents]{};
    lv_obj_t* opp_edit_dots_[kMaxOpponents]{};
    uint8_t opp_seats_[kMaxOpponents]{};
    float opp_start_deg_[kMaxOpponents]{};
    float opp_end_deg_[kMaxOpponents]{};
    uint8_t opp_count_{0};

    // Bottom Mode Dock (3 pills)
    lv_obj_t* dock_pills_[3]{};
    lv_obj_t* dock_labels_[3]{};

    // Sub-view overlay panel (inside center safe circle)
    lv_obj_t* sub_panel_{nullptr};
    lv_obj_t* sub_title_{nullptr};
    lv_obj_t* sub_value_{nullptr};
    static constexpr uint8_t kMaxSubBtns = 12;
    lv_obj_t* sub_btns_[kMaxSubBtns]{};
    lv_obj_t* sub_btn_icons_[kMaxSubBtns]{};
    lv_obj_t* sub_btn_lbls_[kMaxSubBtns]{};
    VectorIconSpec sub_btn_icon_specs_[kMaxSubBtns]{};
    uint8_t active_sub_btns_{0};

    // QR, Diagnostics & OTA arc widgets inside sub_panel_
    lv_obj_t* qr_obj_{nullptr};
    lv_obj_t* ota_arc_{nullptr};
    lv_obj_t* diag_lbl_{nullptr};
    core::OtaStatusSnapshot ota_status_{};
    bool req_ota_check_{false};
    bool req_ota_install_{false};
    uint8_t diag_hap_idx_{0};
    uint8_t diag_bl_idx_{2};
    int32_t last_raw_tx_{0};
    int32_t last_raw_ty_{0};
    int32_t last_rot_tx_{0};
    int32_t last_rot_ty_{0};

    // KO prompt banner, Proxy Scoop/Revive pill & Alert/Low-Battery badge on root_
    lv_obj_t* ko_banner_{nullptr};
    lv_obj_t* ko_lbl_{nullptr};
    lv_obj_t* ko_confirm_btn_{nullptr};
    lv_obj_t* ko_alive_btn_{nullptr};
    lv_obj_t* proxy_ko_btn_{nullptr};
    lv_obj_t* proxy_ko_lbl_{nullptr};
    lv_obj_t* alert_pill_{nullptr};
    lv_obj_t* alert_lbl_{nullptr};
    bool alert_is_mismatch_{false};

    // Full-screen RNG & Victory overlays on display top layer
    lv_obj_t* victory_overlay_{nullptr};
    lv_obj_t* victory_title_lbl_{nullptr};
    lv_obj_t* victory_winner_lbl_{nullptr};
    lv_obj_t* victory_hint_lbl_{nullptr};
    lv_obj_t* rng_overlay_{nullptr};
    lv_obj_t* rng_title_lbl_{nullptr};
    lv_obj_t* rng_art_obj_{nullptr};
    lv_obj_t* rng_center_lbl_{nullptr};
    lv_obj_t* rng_sub_lbl_{nullptr};
    lv_obj_t* rng_again_btn_{nullptr};
    lv_obj_t* rng_again_lbl_{nullptr};
};

} // namespace ui
