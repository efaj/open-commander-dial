#pragma once

#include "hal/board_hal.hpp"
#include "hal/battery_monitor.h"

#include <SDL.h>
#include <cstdint>

namespace sim {

class SdlBoardHal final : public hal::IBoardHal {
public:
    SdlBoardHal(uint16_t res, bool has_encoder, bool has_psram, bool has_button, bool headless);
    ~SdlBoardHal() override;

    const hal::BoardCapabilities& capabilities() const override { return caps_; }
    hal::InputSnapshot poll_input() override;
    void play_haptic(hal::HapticEffect effect) override;
    uint8_t battery_percent() const override { return bat_mon_.soc_percent(); }
    bool is_charging() const override { return false; }
    void set_backlight(uint8_t pct) override { (void)pct; }
    void set_battery_trim_mv(int16_t trim_mv) override { bat_mon_.set_trim_mv(trim_mv); }
    bool consume_low_battery_checkpoint() override { return bat_mon_.consume_low_battery_checkpoint_trigger(); }
    hal::BoardDiagSnapshot diag_snapshot() const override;

    // SDL event pumping & framebuffer presentation
    bool process_events();
    void present_rgb565(const uint16_t* fb, uint16_t w, uint16_t h);
    void apply_bezel_mask_argb(uint32_t* argb, uint16_t w, uint16_t h) const;

private:
    hal::BoardCapabilities caps_{};
    bool headless_{false};
    SDL_Window* window_{nullptr};
    SDL_Renderer* renderer_{nullptr};
    SDL_Texture* texture_{nullptr};

    hal::InputSnapshot pending_{};
    hal::BatteryMonitor bat_mon_{5, 2};
    uint32_t cw_steps_{0};
    uint32_t ccw_steps_{0};
};

} // namespace sim
