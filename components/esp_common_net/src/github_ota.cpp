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

bool GithubOtaManager::check_manifest(const core::WifiOtaConfig& wifi_cfg,
                                      const hal::BoardCapabilities& caps,
                                      EspNowTransport& transport,
                                      core::OtaManifestResult& out_manifest,
                                      core::OtaStatusSnapshot& out_status) {
    out_manifest = core::OtaManifestResult{};
    out_status = core::OtaStatusSnapshot{};
    out_status.status = core::OtaCheckStatus::Checking;
    std::snprintf(out_status.current_version, sizeof(out_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);

    if (!ensure_sta_internet(wifi_cfg, transport, out_status)) {
        return false;
    }

    const char* url = wifi_cfg.manifest_url[0] ? wifi_cfg.manifest_url : OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL;
    esp_http_client_config_t cfg{};
    cfg.url = url;
    cfg.timeout_ms = 12000;
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 4096;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "HTTP init failed");
        return false;
    }

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "HTTP open failed");
        return false;
    }

    const int64_t content_len = esp_http_client_fetch_headers(client);
    const int status_code = esp_http_client_get_status_code(client);
    if (status_code != 200 || (content_len > 2048)) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "HTTP %d (len=%lld)", status_code,
                      static_cast<long long>(content_len));
        return false;
    }

    static char manifest_buf[2048];
    size_t total = 0;
    while (total + 1 < sizeof(manifest_buf)) {
        const int r = esp_http_client_read(client, manifest_buf + total, static_cast<int>(sizeof(manifest_buf) - 1U - total));
        if (r < 0) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            out_status.status = core::OtaCheckStatus::Error;
            std::snprintf(out_status.message, sizeof(out_status.message), "Manifest read err");
            return false;
        }
        if (r == 0) break;
        total += static_cast<size_t>(r);
    }
    manifest_buf[total] = '\0';
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (!core::parse_ota_manifest_for_board(std::string_view(manifest_buf, total),
                                            caps.board_id ? caps.board_id : "",
                                            out_manifest)) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "Bad manifest JSON");
        return false;
    }

    return core::evaluate_ota_manifest(out_manifest, caps, OPEN_DIAL_VERSION_STRING, out_status);
}
} // namespace esp_net
