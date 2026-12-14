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

    void init_peripherals() {
        if (inited_) return;
        inited_ = true;

        // Latch battery power hold HIGH immediately on boot
        gpio_set_direction(kPowerHoldPin, GPIO_MODE_OUTPUT);
        gpio_set_level(kPowerHoldPin, 1);

        gpio_config_t btn_cfg{};
        btn_cfg.pin_bit_mask = (1ULL << kBezelBtnPin);
        btn_cfg.mode = GPIO_MODE_INPUT;
        btn_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&btn_cfg);

        gpio_config_t rot_cfg{};
        rot_cfg.pin_bit_mask = (1ULL << kRotAPin) | (1ULL << kRotBPin);
        rot_cfg.mode = GPIO_MODE_INPUT;
        rot_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        rot_cfg.intr_type = GPIO_INTR_ANYEDGE;
        gpio_config(&rot_cfg);
        g_prev_ab = static_cast<uint8_t>(((gpio_get_level(kRotAPin) & 1) << 1) | (gpio_get_level(kRotBPin) & 1));
        (void)gpio_install_isr_service(0);
        gpio_isr_handler_add(kRotAPin, quad_isr, nullptr);
        gpio_isr_handler_add(kRotBPin, quad_isr, nullptr);

        // LEDC piezo buzzer for tactile click feedback
        ledc_timer_config_t tcfg{};
        tcfg.speed_mode = LEDC_LOW_SPEED_MODE;
        tcfg.duty_resolution = LEDC_TIMER_10_BIT;
        tcfg.timer_num = LEDC_TIMER_0;
        tcfg.freq_hz = 2400;
        tcfg.clk_cfg = LEDC_AUTO_CLK;
        (void)ledc_timer_config(&tcfg);

        ledc_channel_config_t ccfg{};
        ccfg.gpio_num = kBuzzerPin;
        ccfg.speed_mode = LEDC_LOW_SPEED_MODE;
        ccfg.channel = LEDC_CHANNEL_0;
        ccfg.timer_sel = LEDC_TIMER_0;
        ccfg.duty = 0;
        (void)ledc_channel_config(&ccfg);

        i2c_master_bus_config_t bus_cfg{};
        bus_cfg.i2c_port = I2C_NUM_0;
        bus_cfg.sda_io_num = kI2cSda;
        bus_cfg.scl_io_num = kI2cScl;
        bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_cfg.glitch_ignore_cnt = 7;
        bus_cfg.flags.enable_internal_pullup = true;
        i2c_master_bus_handle_t bus = nullptr;
        if (i2c_new_master_bus(&bus_cfg, &bus) == ESP_OK && bus != nullptr) {
            i2c_device_config_t dev_cfg{};
            dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            dev_cfg.device_address = kFt3267Addr;
            dev_cfg.scl_speed_hz = 400000;
            (void)i2c_master_bus_add_device(bus, &dev_cfg, &g_touch_dev);
        }
    }

    const hal::BoardCapabilities& capabilities() const override { return caps_; }

    hal::InputSnapshot poll_input() override {
        init_peripherals();
        hal::InputSnapshot snap{};
        const int32_t raw = g_quad_delta.exchange(0, std::memory_order_relaxed);
        detent_accum_ += raw;
        snap.encoder_delta = static_cast<int16_t>(detent_accum_ / 2);
        detent_accum_ %= 2;
        snap.button_pressed = (gpio_get_level(kBezelBtnPin) == 0);

        if (g_touch_dev != nullptr) {
            uint8_t reg = 0x02;
            uint8_t data[5]{};
            if (i2c_master_transmit_receive(g_touch_dev, &reg, 1, data, sizeof(data), 10) == ESP_OK &&
                (data[0] & 0x0FU) > 0) {
                snap.touch_pressed = true;
                snap.touch_x = static_cast<uint16_t>(((data[1] & 0x0FU) << 8) | data[2]);
                snap.touch_y = static_cast<uint16_t>(((data[3] & 0x0FU) << 8) | data[4]);
            }
        }
        return snap;
    }

    void play_haptic(hal::HapticEffect effect) override {
        const uint32_t freq = (effect == hal::HapticEffect::AlertDouble) ? 1800U : 2800U;
        (void)ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, freq);
        (void)ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 128);
        (void)ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        (void)ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        (void)ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }

    uint8_t battery_percent() const override { return 100; }
    bool is_charging() const override { return false; }
    void set_backlight(uint8_t pct) override { gpio_set_level(kLcdBl, pct > 0 ? 1 : 0); }

private:
    hal::BoardCapabilities caps_{};
    bool inited_{false};
    int32_t detent_accum_{0};
};

class EspNvsStore final : public hal::INvsStore {
public:
    bool load_pod_pin(uint16_t& out_pin) override {
        nvs_handle_t h = 0;
        if (nvs_open("cmd_pod", NVS_READONLY, &h) != ESP_OK) return false;
        uint16_t val = 0;
        const esp_err_t err = nvs_get_u16(h, "pod_pin", &val);
        nvs_close(h);
        if (err != ESP_OK || val > 9999U) return false;
        out_pin = val;
        return true;
    }

    bool save_pod_pin(uint16_t pin) override {
        nvs_handle_t h = 0;
        if (nvs_open("cmd_pod", NVS_READWRITE, &h) != ESP_OK) return false;
        const esp_err_t err = nvs_set_u16(h, "pod_pin", static_cast<uint16_t>(pin % 10000U));
        if (err == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        return err == ESP_OK;
    }

    bool load_owner_blob(std::span<uint8_t> out_buf, size_t& out_len) override {
        out_len = 0;
        if (out_buf.empty()) return false;
        nvs_handle_t h = 0;
        if (nvs_open("cmd_pod", NVS_READONLY, &h) != ESP_OK) return false;
        size_t sz = out_buf.size();
        const esp_err_t err = nvs_get_blob(h, "owner_cfg", out_buf.data(), &sz);
        nvs_close(h);
        if (err != ESP_OK) return false;
        out_len = sz;
        return true;
    }

    bool save_owner_blob(std::span<const uint8_t> blob) override {
        nvs_handle_t h = 0;
        if (nvs_open("cmd_pod", NVS_READWRITE, &h) != ESP_OK) return false;
        const esp_err_t err = nvs_set_blob(h, "owner_cfg", blob.data(), blob.size());
        if (err == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        return err == ESP_OK;
    }

    bool load_wifi_blob(std::span<uint8_t> out_buf, size_t& out_len) override {
        out_len = 0;
        if (out_buf.empty()) return false;
        nvs_handle_t h = 0;
        if (nvs_open("wifi_cfg", NVS_READONLY, &h) != ESP_OK) return false;
        size_t sz = out_buf.size();
        const esp_err_t err = nvs_get_blob(h, "sta_ota", out_buf.data(), &sz);
        nvs_close(h);
        if (err != ESP_OK) return false;
        out_len = sz;
        return true;
    }

    bool save_wifi_blob(std::span<const uint8_t> blob) override {
        nvs_handle_t h = 0;
        if (nvs_open("wifi_cfg", NVS_READWRITE, &h) != ESP_OK) return false;
        const esp_err_t err = nvs_set_blob(h, "sta_ota", blob.data(), blob.size());
        if (err == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        return err == ESP_OK;
    }

    bool load_match_checkpoint(std::span<uint8_t> out_buf, size_t& out_len) override {
        out_len = 0;
        if (out_buf.empty()) return false;
        nvs_handle_t h = 0;
        if (nvs_open("match_ckpt", NVS_READONLY, &h) != ESP_OK) return false;
        size_t sz = out_buf.size();
        const esp_err_t err = nvs_get_blob(h, "state", out_buf.data(), &sz);
        nvs_close(h);
        if (err != ESP_OK) return false;
        out_len = sz;
        return true;
    }

    bool save_match_checkpoint(std::span<const uint8_t> blob) override {
        nvs_handle_t h = 0;
        if (nvs_open("match_ckpt", NVS_READWRITE, &h) != ESP_OK) return false;
        const esp_err_t err = nvs_set_blob(h, "state", blob.data(), blob.size());
        if (err == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        return err == ESP_OK;
    }

    bool clear_match_checkpoint() override {
        nvs_handle_t h = 0;
        if (nvs_open("match_ckpt", NVS_READWRITE, &h) != ESP_OK) return false;
        const esp_err_t err = nvs_erase_key(h, "state");
        if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) (void)nvs_commit(h);
        nvs_close(h);
        return err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND;
    }
};

} // namespace

namespace hal {

IBoardHal& board_hal() {
    static M5DialHal hal;
    return hal;
}

INvsStore& board_nvs() {
    static EspNvsStore nvs;
    return nvs;
}

bool board_init_lvgl_display() {
    spi_bus_config_t buscfg{};
    buscfg.sclk_io_num = kLcdClk;
    buscfg.mosi_io_num = kLcdMosi;
    buscfg.miso_io_num = GPIO_NUM_NC;
    buscfg.quadwp_io_num = GPIO_NUM_NC;
    buscfg.quadhd_io_num = GPIO_NUM_NC;
    buscfg.max_transfer_sz = 240 * 20 * sizeof(uint16_t);
    (void)spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);

    esp_lcd_panel_io_handle_t io = nullptr;
    esp_lcd_panel_io_spi_config_t io_cfg{};
    io_cfg.dc_gpio_num = kLcdDc;
    io_cfg.cs_gpio_num = kLcdCs;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.spi_mode = 0;
    io_cfg.trans_queue_depth = 10;
    if (esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io) == ESP_OK) {
        esp_lcd_panel_dev_config_t pcfg{};
        pcfg.reset_gpio_num = kLcdRst;
        pcfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
        pcfg.bits_per_pixel = 16;
        if (esp_lcd_new_panel_gc9a01(io, &pcfg, &g_panel) == ESP_OK && g_panel != nullptr) {
            esp_lcd_panel_reset(g_panel);
            esp_lcd_panel_init(g_panel);
            esp_lcd_panel_invert_color(g_panel, true);
            esp_lcd_panel_disp_on_off(g_panel, true);
        }
    }

    gpio_set_direction(kLcdBl, GPIO_MODE_OUTPUT);
    gpio_set_level(kLcdBl, 1);

    // 0-PSRAM compact partial LVGL draw buffer (width * 20 lines in internal DMA RAM)
    lv_display_t* disp = lv_display_create(240, 240);
    lv_display_set_flush_cb(disp, lvgl_flush_cb);
    const size_t buf_bytes = 240U * 20U * sizeof(uint16_t);
    void* buf1 = heap_caps_malloc(buf_bytes, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    lv_display_set_buffers(disp, buf1, nullptr, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    ESP_LOGI(kTag, "M5Dial GC9A01 240x240 (0-PSRAM) display ready");
    return true;
}

} // namespace hal
