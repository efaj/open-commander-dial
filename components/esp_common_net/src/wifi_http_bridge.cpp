#include "esp_net/wifi_http_bridge.hpp"
#include "web/json_bridge.hpp"
#include "web/web_assets.hpp"

#include "sdkconfig.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace esp_net {

namespace {

constexpr const char* kTag = "wifi_http_bridge";
constexpr uint32_t kManifestMagic = 0x4F434446U; // 'OCDF'

struct BridgeCtx {
    core::CommanderEngine* engine{nullptr};
    const hal::BoardCapabilities* caps{nullptr};
    hal::INvsStore* nvs{nullptr};
    hal::IBoardHal* hal{nullptr};
    uint8_t wifi_channel{6};
    uint8_t wifi_mode{0};
    core::WifiOtaConfig* wifi_cfg{nullptr};
    const core::OtaStatusSnapshot* ota_status{nullptr};
    const char* ota_state{"valid"};
    httpd_handle_t server{nullptr};
    std::atomic<bool> mutated{false};
    std::atomic<bool> req_ota_check{false};
    std::atomic<bool> req_ota_install{false};
    char log_page_buf[4096]{};
    char owner_buf[2048]{};
};

BridgeCtx g_ctx;

uint64_t monotonic_ms() {
    return static_cast<uint64_t>(xTaskGetTickCount()) * portTICK_PERIOD_MS;
}

esp_err_t handle_index_get(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, reinterpret_cast<const char*>(web::kWebIndexHtmlGz),
                           static_cast<ssize_t>(web::kWebIndexHtmlGzLen));
}

esp_err_t handle_device_info_get(httpd_req_t* req) {
    char buf[512];
    const size_t n = web::format_device_info_json(*g_ctx.caps, g_ctx.engine->pod_id(), buf, g_ctx.ota_state);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, buf, static_cast<ssize_t>(n));
}

esp_err_t handle_log_get(httpd_req_t* req) {
    char qbuf[96]{};
    uint32_t since = 0;
    uint32_t limit = 32;
    uint16_t provided_pin = 0;
    bool has_pin = false;

    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        char vbuf[16]{};
        if (httpd_query_key_value(qbuf, "since", vbuf, sizeof(vbuf)) == ESP_OK) {
            since = static_cast<uint32_t>(std::strtoul(vbuf, nullptr, 10));
        }
        if (httpd_query_key_value(qbuf, "limit", vbuf, sizeof(vbuf)) == ESP_OK) {
            limit = static_cast<uint32_t>(std::strtoul(vbuf, nullptr, 10));
        }
        if (httpd_query_key_value(qbuf, "pin", vbuf, sizeof(vbuf)) == ESP_OK) {
            provided_pin = static_cast<uint16_t>(std::strtoul(vbuf, nullptr, 10) % 10000UL);
            has_pin = true;
        }
    }

    if (g_ctx.engine->pod_id() != 0 && (!has_pin || provided_pin != g_ctx.engine->pod_id())) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid PIN");
        return ESP_FAIL;
    }

    const size_t n = web::format_log_page_json(
        g_ctx.engine->game_epoch(), g_ctx.engine->event_log(), since, limit, g_ctx.log_page_buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, g_ctx.log_page_buf, static_cast<ssize_t>(n));
}

bool check_http_pin(httpd_req_t* req) {
    if (g_ctx.engine->pod_id() == 0) {
        return true;
    }
    char qbuf[96]{};
    char vbuf[16]{};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK &&
        httpd_query_key_value(qbuf, "pin", vbuf, sizeof(vbuf)) == ESP_OK) {
        const uint16_t provided = static_cast<uint16_t>(std::strtoul(vbuf, nullptr, 10) % 10000UL);
        if (provided == g_ctx.engine->pod_id()) {
            return true;
        }
    }
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid PIN");
    return false;
}

esp_err_t handle_owner_get(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    const size_t n = web::format_owner_config_json(g_ctx.engine->owner_config(), g_ctx.owner_buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, g_ctx.owner_buf, static_cast<ssize_t>(n));
}
} // namespace
} // namespace esp_net
