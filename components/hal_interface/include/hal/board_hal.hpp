#pragma once

#include <cstdint>

namespace hal {

struct BoardCapabilities {
    const char* board_id;       // e.g. "jc3636f118_s31"
    const char* isa_name;       // e.g. "riscv32", "xtensa", "host"
    const char* chip_name;      // e.g. "esp32s31", "esp32s3", "esp32c3", "host"
    uint16_t screen_width;      // 240, 360, 480
    uint16_t screen_height;
    bool is_round;
    bool has_psram;
    bool has_rotary_encoder;
    bool has_physical_button;
    bool has_haptics;
    bool has_battery_monitor;
};

enum class HapticEffect : uint8_t {
    TickLight = 0,
    DetentCrisp = 1,
    CommitBump = 2,
    AlertDouble = 3
};

struct InputSnapshot {
    int16_t encoder_delta;      // Signed clicks since last poll
    bool touch_pressed;
    uint16_t touch_x;
    uint16_t touch_y;
    bool button_pressed;
};

struct BoardDiagSnapshot {
    uint16_t raw_vbat_mv{0};
    uint16_t filtered_vbat_mv{0};
    uint8_t soc_pct{100};
    int16_t adc_trim_mv{0};
    uint32_t cw_steps{0};
    uint32_t ccw_steps{0};
    uint32_t rejected_glitches{0};
    uint16_t raw_touch_x{0};
    uint16_t raw_touch_y{0};
    uint16_t rot_touch_x{0};
    uint16_t rot_touch_y{0};
    bool touch_pressed{false};
    uint8_t wifi_channel{6};
    uint8_t wifi_mode{0};
    uint32_t min_free_internal_ram{0};
};

class IBoardHal {
public:
    virtual ~IBoardHal() = default;
    virtual const BoardCapabilities& capabilities() const = 0;
    virtual InputSnapshot poll_input() = 0;
    virtual void play_haptic(HapticEffect effect) = 0;
    virtual uint8_t battery_percent() const = 0;
    virtual bool is_charging() const = 0;
    virtual void set_backlight(uint8_t pct) = 0;

    virtual BoardDiagSnapshot diag_snapshot() const {
        BoardDiagSnapshot d{};
        d.soc_pct = battery_percent();
        return d;
    }
    virtual void set_battery_trim_mv(int16_t trim_mv) { (void)trim_mv; }
    virtual bool consume_low_battery_checkpoint() { return false; }
};

} // namespace hal
