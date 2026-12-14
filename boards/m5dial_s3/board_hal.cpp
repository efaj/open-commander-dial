#include "hal/board_entry.hpp"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "lvgl.h"
#include "nvs.h"

#include <atomic>
#include <cstdint>

namespace {

constexpr const char* kTag = "m5dial_s3";

// Verified M5Stack Dial K130-V11 pinout
constexpr gpio_num_t kPowerHoldPin = GPIO_NUM_46;
constexpr gpio_num_t kBezelBtnPin = GPIO_NUM_42;
constexpr gpio_num_t kRotAPin = GPIO_NUM_40;
constexpr gpio_num_t kRotBPin = GPIO_NUM_41;
constexpr gpio_num_t kBuzzerPin = GPIO_NUM_3;
constexpr gpio_num_t kI2cSda = GPIO_NUM_11;
constexpr gpio_num_t kI2cScl = GPIO_NUM_12;
constexpr uint8_t kFt3267Addr = 0x38;

constexpr gpio_num_t kLcdCs = GPIO_NUM_7;
constexpr gpio_num_t kLcdClk = GPIO_NUM_6;
constexpr gpio_num_t kLcdMosi = GPIO_NUM_5;
constexpr gpio_num_t kLcdDc = GPIO_NUM_4;
constexpr gpio_num_t kLcdRst = GPIO_NUM_8;
constexpr gpio_num_t kLcdBl = GPIO_NUM_9;

std::atomic<int32_t> g_quad_delta{0};
uint8_t g_prev_ab = 0;
i2c_master_dev_handle_t g_touch_dev = nullptr;
esp_lcd_panel_handle_t g_panel = nullptr;

// Quadrature Gray-code transition table
constexpr int8_t kQuadTable[16] = {
    0, -1, 1, 0,
    1, 0, 0, -1,
    -1, 0, 0, 1,
    0, 1, -1, 0
};

void IRAM_ATTR quad_isr(void*) {
    const uint8_t a = static_cast<uint8_t>(gpio_get_level(kRotAPin) & 1);
    const uint8_t b = static_cast<uint8_t>(gpio_get_level(kRotBPin) & 1);
    const uint8_t cur = static_cast<uint8_t>((a << 1) | b);
    const uint8_t idx = static_cast<uint8_t>((g_prev_ab << 2) | cur);
    g_prev_ab = cur;
    g_quad_delta.fetch_add(kQuadTable[idx], std::memory_order_relaxed);
}

void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    if (g_panel != nullptr) {
        esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px_map);
    }
    lv_display_flush_ready(disp);
}

class M5DialHal final : public hal::IBoardHal {
public:
    M5DialHal() {
        caps_.board_id = "m5dial_s3";
        caps_.isa_name = "xtensa";
        caps_.chip_name = "esp32s3";
        caps_.screen_width = 240;
        caps_.screen_height = 240;
        caps_.is_round = true;
        caps_.has_psram = false; // 0 MB PSRAM (512 KB SRAM only)
        caps_.has_rotary_encoder = true;
        caps_.has_physical_button = true;
        caps_.has_haptics = true; // LEDC piezo buzzer fallback
        caps_.has_battery_monitor = false;
    }
} // namespace
} // namespace hal
