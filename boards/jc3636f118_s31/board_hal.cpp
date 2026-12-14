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

    void init_peripherals() {
        if (inited_) return;
        inited_ = true;

        gpio_config_t rot_cfg{};
        rot_cfg.pin_bit_mask = (1ULL << kRotCwPin) | (1ULL << kRotCcwPin);
        rot_cfg.mode = GPIO_MODE_INPUT;
        rot_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        rot_cfg.intr_type = GPIO_INTR_NEGEDGE;
        gpio_config(&rot_cfg);
#if defined(SOC_GPIO_SUPPORT_PIN_GLITCH_FILTER) && SOC_GPIO_SUPPORT_PIN_GLITCH_FILTER && __has_include("driver/gpio_filter.h")
        auto enable_pin_glitch_filter = [](gpio_num_t pin) {
            gpio_pin_glitch_filter_config_t fcfg{};
            fcfg.clk_src = GLITCH_FILTER_CLK_SRC_DEFAULT;
            fcfg.gpio_num = pin;
            gpio_glitch_filter_handle_t fhandle = nullptr;
            if (gpio_new_pin_glitch_filter(&fcfg, &fhandle) == ESP_OK && fhandle != nullptr) {
                (void)gpio_glitch_filter_enable(fhandle);
            }
        };
        enable_pin_glitch_filter(kRotCwPin);
        enable_pin_glitch_filter(kRotCcwPin);
#endif
        (void)gpio_install_isr_service(0);
        gpio_isr_handler_add(kRotCwPin, rot_cw_isr, nullptr);
        gpio_isr_handler_add(kRotCcwPin, rot_ccw_isr, nullptr);

        // Battery ADC on GPIO 55 (15k / 10k divider -> 2.50x scale)
        adc_unit_t unit = ADC_UNIT_1;
        adc_channel_t chan = ADC_CHANNEL_0;
        if (adc_oneshot_io_to_channel(static_cast<int>(kBatAdcPin), &unit, &chan) == ESP_OK) {
            adc_oneshot_unit_init_cfg_t ucfg{};
            ucfg.unit_id = unit;
            if (adc_oneshot_new_unit(&ucfg, &adc_handle_) == ESP_OK && adc_handle_ != nullptr) {
                adc_oneshot_chan_cfg_t ccfg{};
                ccfg.atten = ADC_ATTEN_DB_12;
                ccfg.bitwidth = ADC_BITWIDTH_DEFAULT;
                if (adc_oneshot_config_channel(adc_handle_, chan, &ccfg) == ESP_OK) {
                    bat_chan_ = chan;
                    bat_adc_ready_ = true;
#if defined(ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED) && ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
                    adc_cali_curve_fitting_config_t cal_cfg{};
                    cal_cfg.unit_id = unit;
                    cal_cfg.chan = chan;
                    cal_cfg.atten = ADC_ATTEN_DB_12;
                    cal_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
                    (void)adc_cali_create_scheme_curve_fitting(&cal_cfg, &adc_cali_handle_);
#endif
                }
            }
        }

        i2c_master_bus_config_t bus_cfg{};
        bus_cfg.i2c_port = I2C_NUM_0;
        bus_cfg.sda_io_num = kI2cSda;
        bus_cfg.scl_io_num = kI2cScl;
        bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_cfg.glitch_ignore_cnt = 7;
        bus_cfg.flags.enable_internal_pullup = true;
        i2c_master_bus_handle_t bus = nullptr;
        if (i2c_new_master_bus(&bus_cfg, &bus) == ESP_OK && bus != nullptr) {
            i2c_device_config_t tcfg{};
            tcfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            tcfg.device_address = kCst816sAddr;
            tcfg.scl_speed_hz = 400000;
            (void)i2c_master_bus_add_device(bus, &tcfg, &g_touch_dev);

            i2c_device_config_t hcfg{};
            hcfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            hcfg.device_address = kDrv2605lAddr;
            hcfg.scl_speed_hz = 400000;
            if (i2c_master_bus_add_device(bus, &hcfg, &g_haptic_dev) == ESP_OK && g_haptic_dev != nullptr) {
                const uint8_t init_seq[2] = {0x01, 0x00}; // Mode: internal trigger
                (void)i2c_master_transmit(g_haptic_dev, init_seq, sizeof(init_seq), 20);
            }
        }
        (void)kTouchInt;
    }

    const hal::BoardCapabilities& capabilities() const override { return caps_; }

    hal::InputSnapshot poll_input() override {
        init_peripherals();
        hal::InputSnapshot snap{};
        portENTER_CRITICAL(&g_rot_mux);
        snap.encoder_delta = static_cast<int16_t>(g_rot_decoder.take_pending_delta());
        portEXIT_CRITICAL(&g_rot_mux);

        if (bat_adc_ready_) {
            const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000LL);
            if (!bat_sampled_ || (now_ms - last_bat_ms_) >= hal::BatteryMonitor::kDefaultSampleIntervalMs) {
                last_bat_ms_ = now_ms;
                bat_sampled_ = true;
                int raw = 0;
                if (adc_oneshot_read(adc_handle_, bat_chan_, &raw) == ESP_OK) {
                    int mv = 0;
                    if (adc_cali_handle_ != nullptr && adc_cali_raw_to_voltage(adc_cali_handle_, raw, &mv) == ESP_OK) {
                        bat_mon_.update_adc_mv(static_cast<uint16_t>(mv > 0 ? mv : 0));
                    } else {
                        const uint16_t est_mv = static_cast<uint16_t>((std::max(raw, 0) * 3300) / 4095);
                        bat_mon_.update_adc_mv(est_mv);
                    }
                }
            }
        }

        if (g_touch_dev != nullptr) {
            uint8_t reg = 0x02;
            uint8_t data[5]{};
            if (i2c_master_transmit_receive(g_touch_dev, &reg, 1, data, sizeof(data), 10) == ESP_OK) {
                const uint8_t points = data[0] & 0x0FU;
                if (points > 0) {
                    snap.touch_pressed = true;
                    snap.touch_x = static_cast<uint16_t>(((data[1] & 0x0FU) << 8) | data[2]);
                    snap.touch_y = static_cast<uint16_t>(((data[3] & 0x0FU) << 8) | data[4]);
                }
            }
        }
        last_touch_pressed_ = snap.touch_pressed;
        if (snap.touch_pressed) {
            last_touch_x_ = snap.touch_x;
            last_touch_y_ = snap.touch_y;
        }
        return snap;
    }

    void play_haptic(hal::HapticEffect effect) override {
        if (g_haptic_dev == nullptr) return;
        const uint8_t wf = (effect == hal::HapticEffect::AlertDouble) ? 14U
                         : (effect == hal::HapticEffect::CommitBump) ? 10U : 1U;
        const uint8_t seq[2] = {0x04, wf};
        const uint8_t go[2] = {0x0C, 0x01};
        (void)i2c_master_transmit(g_haptic_dev, seq, 2, 10);
        (void)i2c_master_transmit(g_haptic_dev, go, 2, 10);
    }

    uint8_t battery_percent() const override { return bat_mon_.soc_percent(); }
    bool is_charging() const override { return false; }

    void set_backlight(uint8_t pct) override {
        gpio_set_level(kLcdBl, pct > 0 ? 1 : 0);
    }

    void set_battery_trim_mv(int16_t trim_mv) override {
        bat_mon_.set_trim_mv(trim_mv);
    }

    bool consume_low_battery_checkpoint() override {
        return bat_mon_.consume_low_battery_checkpoint_trigger();
    }

    hal::BoardDiagSnapshot diag_snapshot() const override {
        hal::BoardDiagSnapshot d{};
        d.raw_vbat_mv = bat_mon_.raw_mv();
        d.filtered_vbat_mv = bat_mon_.filtered_mv();
        d.soc_pct = bat_mon_.soc_percent();
        d.adc_trim_mv = bat_mon_.trim_mv();
        portENTER_CRITICAL(&g_rot_mux);
        d.cw_steps = g_rot_decoder.cw_steps();
        d.ccw_steps = g_rot_decoder.ccw_steps();
        d.rejected_glitches = g_rot_decoder.rejected_glitches();
        portEXIT_CRITICAL(&g_rot_mux);
        d.raw_touch_x = last_touch_x_;
        d.raw_touch_y = last_touch_y_;
        d.touch_pressed = last_touch_pressed_;
        d.min_free_internal_ram = static_cast<uint32_t>(esp_get_minimum_free_heap_size());
        return d;
    }

private:
    hal::BoardCapabilities caps_{};
    bool inited_{false};
    adc_oneshot_unit_handle_t adc_handle_{nullptr};
    adc_cali_handle_t adc_cali_handle_{nullptr};
    adc_channel_t bat_chan_{ADC_CHANNEL_0};
    bool bat_adc_ready_{false};
    bool bat_sampled_{false};
    uint64_t last_bat_ms_{0};
    hal::BatteryMonitor bat_mon_{5, 2};
    uint16_t last_touch_x_{0};
    uint16_t last_touch_y_{0};
    bool last_touch_pressed_{false};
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
    static Jc3636F118Hal hal;
    return hal;
}

INvsStore& board_nvs() {
    static EspNvsStore nvs;
    return nvs;
}

bool board_init_lvgl_display() {
    spi_bus_config_t buscfg{};
    buscfg.sclk_io_num = kLcdClk;
    buscfg.data0_io_num = kLcdD0;
    buscfg.data1_io_num = kLcdD1;
    buscfg.data2_io_num = kLcdD2;
    buscfg.data3_io_num = kLcdD3;
    buscfg.max_transfer_sz = 360 * 40 * sizeof(uint16_t);
    (void)spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);

    esp_lcd_panel_io_handle_t io = nullptr;
    esp_lcd_panel_io_spi_config_t io_cfg{};
    io_cfg.cs_gpio_num = kLcdCs;
    io_cfg.dc_gpio_num = GPIO_NUM_NC;
    io_cfg.spi_mode = 0;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.trans_queue_depth = 10;
    io_cfg.lcd_cmd_bits = 32;
    io_cfg.lcd_param_bits = 8;
    io_cfg.flags.quad_mode = true;
    if (esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io) == ESP_OK) {
        st77916_vendor_config_t vendor_cfg{};
        vendor_cfg.flags.use_qspi_interface = 1;
        esp_lcd_panel_dev_config_t pcfg{};
        pcfg.reset_gpio_num = kLcdRst;
        pcfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        pcfg.bits_per_pixel = 16;
        pcfg.vendor_config = &vendor_cfg;
        if (esp_lcd_new_panel_st77916(io, &pcfg, &g_panel) == ESP_OK && g_panel != nullptr) {
            esp_lcd_panel_reset(g_panel);
            esp_lcd_panel_init(g_panel);
            esp_lcd_panel_disp_on_off(g_panel, true);
        }
    }

    gpio_set_direction(kLcdBl, GPIO_MODE_OUTPUT);
    gpio_set_level(kLcdBl, 1);

    lv_display_t* disp = lv_display_create(360, 360);
    lv_display_set_flush_cb(disp, lvgl_flush_cb);
    const size_t buf_bytes = 360U * 60U * sizeof(uint16_t);
    void* buf1 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void* buf2 = heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf1 == nullptr) buf1 = heap_caps_malloc(360U * 20U * sizeof(uint16_t), MALLOC_CAP_DMA);
    lv_display_set_buffers(disp, buf1, buf2, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    ESP_LOGI(kTag, "ST77916 360x360 display ready");
    return true;
}

} // namespace hal
