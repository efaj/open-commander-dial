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
    void handle_input(uint64_t now_ms);
    void apply_rotary_steps(int16_t steps, uint64_t now_ms);
    void handle_touch_tap(int32_t x, int32_t y, uint64_t now_ms);
    void handle_touch_long_press(int32_t x, int32_t y, uint64_t now_ms);
    void handle_subview_button_press(int32_t x, int32_t y, uint64_t now_ms);
    int opponent_at_polar(float r_pct, float clock_deg) const;
    int dock_pill_at_polar(float r_pct, float clock_deg) const;

    void open_rng_overlay(uint64_t now_ms, bool touch_was_down);
    void refresh_ui(uint64_t now_ms);
    void refresh_theme_bg(uint64_t now_ms);
    void refresh_main_hub(uint64_t now_ms);
    void refresh_opponent_arcs(uint64_t now_ms);
    void refresh_subview(uint64_t now_ms);
    void refresh_rng_overlay(uint64_t now_ms);
    void refresh_victory_overlay(uint64_t now_ms);
    void update_qr_payload();
    void sync_focus_hint();
    void emit_haptic(hal::HapticEffect effect);
    void set_backlight_if_changed(uint8_t pct);
    void format_seat_short(uint8_t seat, char* out, size_t cap) const;
    void format_seat_tag(uint8_t seat, char* out, size_t cap) const;

};
} // namespace ui
