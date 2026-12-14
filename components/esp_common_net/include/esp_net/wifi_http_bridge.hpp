#pragma once

#include "core/commander_engine.hpp"
#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"

#include <cstdint>

namespace esp_net {

struct FirmwareManifestHeader {
    uint32_t magic;       // 0x4F434446 ('OCDF')
    char isa[16];         // "riscv32", "xtensa"
    char chip[16];        // "esp32s31", "esp32s3", "esp32c3"
    char board_id[24];    // "jc3636f118_s31", "waveshare_18_s3", "m5dial_s3"
};

class WifiHttpBridge {
public:
    bool start(core::CommanderEngine& engine, const hal::BoardCapabilities& caps, uint16_t port = 80,
               hal::INvsStore* nvs = nullptr, core::WifiOtaConfig* wifi_cfg = nullptr,
               const core::OtaStatusSnapshot* ota_status = nullptr, const char* ota_state = "valid",
               hal::IBoardHal* hal = nullptr, uint8_t wifi_channel = 6, uint8_t wifi_mode = 0);
    void set_wifi_diag(uint8_t wifi_channel, uint8_t wifi_mode);
    void stop();
    void broadcast_state(uint64_t now_ms);
    void broadcast_logs();
    bool poll_mutated();
    bool consume_ota_check_request();
    bool consume_ota_install_request();

private:
    core::CommanderEngine* engine_{nullptr};
    const hal::BoardCapabilities* caps_{nullptr};
    void* server_{nullptr};
    uint16_t last_log_epoch_{0};
    uint32_t last_log_id_{0};
};

} // namespace esp_net
