#include "hal/board_entry.hpp"
#include "hal/battery_monitor.h"
#include "hal/directional_pulse_decoder.h"

#include "driver/gpio.h"
#if __has_include("driver/gpio_filter.h")
#include "driver/gpio_filter.h"
#endif
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st77916.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "nvs.h"
#include "soc/soc_caps.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace {

constexpr const char* kTag = "jc3636f118_s31";

// Verified JC3636F118C pinout
constexpr gpio_num_t kRotCwPin = GPIO_NUM_6;
constexpr gpio_num_t kRotCcwPin = GPIO_NUM_7;
constexpr gpio_num_t kBatAdcPin = GPIO_NUM_55;
constexpr gpio_num_t kI2cSda = GPIO_NUM_11;
constexpr gpio_num_t kI2cScl = GPIO_NUM_10;
constexpr gpio_num_t kTouchInt = GPIO_NUM_8;
constexpr uint8_t kCst816sAddr = 0x15;
constexpr uint8_t kDrv2605lAddr = 0x5A;

constexpr gpio_num_t kLcdCs = GPIO_NUM_14;
constexpr gpio_num_t kLcdClk = GPIO_NUM_13;
constexpr gpio_num_t kLcdD0 = GPIO_NUM_15;
constexpr gpio_num_t kLcdD1 = GPIO_NUM_16;
constexpr gpio_num_t kLcdD2 = GPIO_NUM_17;
constexpr gpio_num_t kLcdD3 = GPIO_NUM_18;
constexpr gpio_num_t kLcdRst = GPIO_NUM_21;
constexpr gpio_num_t kLcdBl = GPIO_NUM_47;

portMUX_TYPE g_rot_mux = portMUX_INITIALIZER_UNLOCKED;
hal::DirectionalPulseDecoder g_rot_decoder;
i2c_master_dev_handle_t g_touch_dev = nullptr;
i2c_master_dev_handle_t g_haptic_dev = nullptr;
esp_lcd_panel_handle_t g_panel = nullptr;

// Bidirectional pulse encoder ISR (CW pulses kRotCwPin; CCW pulses kRotCcwPin)
void IRAM_ATTR rot_cw_isr(void*) {
    const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
    portENTER_CRITICAL_ISR(&g_rot_mux);
    (void)g_rot_decoder.on_cw_edge(now_us);
    portEXIT_CRITICAL_ISR(&g_rot_mux);
}
void IRAM_ATTR rot_ccw_isr(void*) {
    const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
    portENTER_CRITICAL_ISR(&g_rot_mux);
    (void)g_rot_decoder.on_ccw_edge(now_us);
    portEXIT_CRITICAL_ISR(&g_rot_mux);
}

void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    if (g_panel != nullptr) {
        esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px_map);
    }
    lv_display_flush_ready(disp);
}

class Jc3636F118Hal final : public hal::IBoardHal {
public:
    Jc3636F118Hal() {
        caps_.board_id = "jc3636f118_s31";
        caps_.isa_name = "riscv32";
        caps_.chip_name = "esp32s31";
        caps_.screen_width = 360;
        caps_.screen_height = 360;
        caps_.is_round = true;
        caps_.has_psram = true;
        caps_.has_rotary_encoder = true;
        caps_.has_physical_button = false;
        caps_.has_haptics = true;
        caps_.has_battery_monitor = true;
    }
} // namespace
} // namespace hal
