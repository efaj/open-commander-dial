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

bool GithubOtaManager::perform_ota(const core::WifiOtaConfig& wifi_cfg,
                                   const core::OtaTargetEntry& target,
                                   const hal::BoardCapabilities& caps,
                                   EspNowTransport& transport,
                                   ProgressCallback progress_cb,
                                   void* progress_ctx,
                                   core::OtaStatusSnapshot& out_status) {
    out_status.status = core::OtaCheckStatus::Downloading;
    out_status.progress_pct = 0;
    std::snprintf(out_status.current_version, sizeof(out_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);

    if (!ensure_sta_internet(wifi_cfg, transport, out_status)) {
        return false;
    }

    const esp_partition_t* update_part = esp_ota_get_next_update_partition(nullptr);
    if (update_part == nullptr) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "No OTA slot");
        return false;
    }

    esp_http_client_config_t http_cfg{};
    http_cfg.url = target.url;
    http_cfg.timeout_ms = 20000;
    http_cfg.buffer_size = 4096;
    http_cfg.buffer_size_tx = 4096;
    http_cfg.keep_alive_enable = true;
    http_cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_https_ota_config_t ota_cfg{};
    ota_cfg.http_config = &http_cfg;

    esp_https_ota_handle_t handle = nullptr;
    if (esp_https_ota_begin(&ota_cfg, &handle) != ESP_OK || handle == nullptr) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "HTTPS OTA begin failed");
        return false;
    }

    esp_app_desc_t app_desc{};
    if (esp_https_ota_get_img_desc(handle, &app_desc) == ESP_OK) {
        ESP_LOGI(kTag, "Streaming OTA %s (board=%s)", app_desc.version, caps.board_id ? caps.board_id : "?");
    }

    while (true) {
        const esp_err_t err = esp_https_ota_perform(handle);
        const int total = esp_https_ota_get_image_size(handle);
        const int read_bytes = esp_https_ota_get_image_len_read(handle);
        const int denom = (total > 0) ? total : static_cast<int>(target.size);
        if (denom > 0 && read_bytes >= 0) {
            const uint8_t pct = static_cast<uint8_t>(std::min<int>(100, (read_bytes * 100) / denom));
            out_status.progress_pct = pct;
            if (progress_cb != nullptr) progress_cb(pct, progress_ctx);
        }
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            if (err != ESP_OK) {
                esp_https_ota_abort(handle);
                out_status.status = core::OtaCheckStatus::Error;
                std::snprintf(out_status.message, sizeof(out_status.message), "Download err 0x%x", err);
                return false;
            }
            break;
        }
    }

    const int final_read = esp_https_ota_get_image_len_read(handle);
    if (target.size > 0 && final_read != static_cast<int>(target.size)) {
        esp_https_ota_abort(handle);
        out_status.status = core::OtaCheckStatus::ShaMismatch;
        std::snprintf(out_status.message, sizeof(out_status.message), "Size mismatch (%d!=%lu)",
                      final_read, static_cast<unsigned long>(target.size));
        return false;
    }

    // Verify exact SHA-256 directly from staged flash partition before committing boot partition
    out_status.status = core::OtaCheckStatus::Verifying;
    std::snprintf(out_status.message, sizeof(out_status.message), "Verifying SHA-256...");
    core::Sha256 sha;
    static uint8_t verify_buf[1024];
    const uint32_t verify_len = (target.size > 0) ? target.size : static_cast<uint32_t>(final_read);
    uint32_t off = 0;
    while (off < verify_len) {
        const size_t chunk = std::min<size_t>(sizeof(verify_buf), verify_len - off);
        if (esp_partition_read(update_part, off, verify_buf, chunk) != ESP_OK) {
            esp_https_ota_abort(handle);
            out_status.status = core::OtaCheckStatus::Error;
            std::snprintf(out_status.message, sizeof(out_status.message), "Flash read error");
            return false;
        }
        sha.update(verify_buf, chunk);
        off += static_cast<uint32_t>(chunk);
    }
    char actual_hex[65]{};
    sha.finalize_hex(actual_hex);
    if (std::strcmp(actual_hex, target.sha256) != 0) {
        esp_https_ota_abort(handle);
        out_status.status = core::OtaCheckStatus::ShaMismatch;
        std::snprintf(out_status.message, sizeof(out_status.message), "SHA-256 mismatch");
        return false;
    }

    if (esp_https_ota_finish(handle) != ESP_OK) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "OTA finish failed");
        return false;
    }

    out_status.status = core::OtaCheckStatus::InstalledPendingReboot;
    out_status.progress_pct = 100;
    std::snprintf(out_status.message, sizeof(out_status.message), "Rebooting...");
    if (progress_cb != nullptr) progress_cb(100, progress_ctx);
    return true;
}

} // namespace esp_net
