#include "esp_net/github_ota.hpp"
#include "esp_net/esp_now_transport.hpp"
#include "open_dial_version.h"

#include "sdkconfig.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace esp_net {

namespace {

constexpr const char* kTag = "github_ota";

bool ensure_sta_internet(const core::WifiOtaConfig& wifi_cfg, EspNowTransport& transport, core::OtaStatusSnapshot& st) {
    if (wifi_cfg.ssid[0] == '\0') {
        st.status = core::OtaCheckStatus::Error;
        std::snprintf(st.message, sizeof(st.message), "No Wi-Fi SSID configured");
        return false;
    }
    if (!transport.connect_sta_for_ota(wifi_cfg.ssid, wifi_cfg.password, 15000)) {
        st.status = core::OtaCheckStatus::Error;
        std::snprintf(st.message, sizeof(st.message), "Wi-Fi connect timeout");
        return false;
    }
    return true;
}

} // namespace

const char* GithubOtaManager::current_ota_state_string() const {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK) {
        switch (state) {
            case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
            case ESP_OTA_IMG_VALID: return "valid";
            case ESP_OTA_IMG_INVALID: return "invalid";
            case ESP_OTA_IMG_ABORTED: return "aborted";
            default: break;
        }
    }
    return "valid";
}
} // namespace esp_net
