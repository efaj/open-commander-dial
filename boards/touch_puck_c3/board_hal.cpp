#include "hal/board_entry.hpp"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "lvgl.h"
#include "nvs.h"

namespace {

constexpr const char* kTag = "touch_puck_c3";
constexpr gpio_num_t kI2cSda = GPIO_NUM_4;
constexpr gpio_num_t kI2cScl = GPIO_NUM_5;
constexpr uint8_t kCst816dAddr = 0x15;
constexpr gpio_num_t kLcdCs = GPIO_NUM_10;
constexpr gpio_num_t kLcdClk = GPIO_NUM_6;
constexpr gpio_num_t kLcdMosi = GPIO_NUM_7;
constexpr gpio_num_t kLcdDc = GPIO_NUM_2;
constexpr gpio_num_t kLcdRst = GPIO_NUM_1;
constexpr gpio_num_t kLcdBl = GPIO_NUM_3;

i2c_master_dev_handle_t g_touch_dev = nullptr;
esp_lcd_panel_handle_t g_panel = nullptr;

void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    if (g_panel != nullptr) {
        esp_lcd_panel_draw_bitmap(g_panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px_map);
    }
    lv_display_flush_ready(disp);
}

class TouchPuckC3Hal final : public hal::IBoardHal {
public:
    TouchPuckC3Hal() {
        caps_.board_id = "touch_puck_c3";
        caps_.isa_name = "riscv32";
        caps_.chip_name = "esp32c3";
        caps_.screen_width = 240;
        caps_.screen_height = 240;
        caps_.is_round = true;
        caps_.has_psram = false;
        caps_.has_rotary_encoder = false; // Uses motion-disambiguated rim touch scrub + -/+ tap halves
        caps_.has_physical_button = false;
        caps_.has_haptics = false;
        caps_.has_battery_monitor = false;
    }

    const hal::BoardCapabilities& capabilities() const override { return caps_; }

    hal::InputSnapshot poll_input() override {
        if (!inited_) {
            inited_ = true;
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
                dev_cfg.device_address = kCst816dAddr;
                dev_cfg.scl_speed_hz = 400000;
                (void)i2c_master_bus_add_device(bus, &dev_cfg, &g_touch_dev);
            }
        }
        hal::InputSnapshot snap{};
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

    void play_haptic(hal::HapticEffect) override {}
    uint8_t battery_percent() const override { return 100; }
    bool is_charging() const override { return false; }
    void set_backlight(uint8_t pct) override { gpio_set_level(kLcdBl, pct > 0 ? 1 : 0); }

private:
    hal::BoardCapabilities caps_{};
    bool inited_{false};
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
    static TouchPuckC3Hal hal;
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
            esp_lcd_panel_disp_on_off(g_panel, true);
        }
    }

    gpio_set_direction(kLcdBl, GPIO_MODE_OUTPUT);
    gpio_set_level(kLcdBl, 1);

    lv_display_t* disp = lv_display_create(240, 240);
    lv_display_set_flush_cb(disp, lvgl_flush_cb);
    const size_t buf_bytes = 240U * 20U * sizeof(uint16_t);
    void* buf1 = heap_caps_malloc(buf_bytes, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    lv_display_set_buffers(disp, buf1, nullptr, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    ESP_LOGI(kTag, "Touch Puck GC9A01 240x240 display ready");
    return true;
}

} // namespace hal
