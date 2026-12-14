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

esp_err_t handle_owner_post(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    if (req->content_len <= 0 || req->content_len >= static_cast<int>(sizeof(g_ctx.owner_buf))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Body size invalid");
        return ESP_FAIL;
    }
    int pos = 0;
    while (pos < req->content_len) {
        const int r = httpd_req_recv(req, g_ctx.owner_buf + pos, static_cast<size_t>(req->content_len - pos));
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return ESP_FAIL;
        }
        pos += r;
    }
    core::DeviceOwnerConfig cfg = g_ctx.engine->owner_config();
    if (!web::apply_owner_config_json(cfg, std::string_view(g_ctx.owner_buf, static_cast<size_t>(pos)))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid owner JSON");
        return ESP_FAIL;
    }
    g_ctx.engine->set_owner_config(cfg, monotonic_ms(), true);
    if (g_ctx.hal != nullptr) {
        g_ctx.hal->set_battery_trim_mv(g_ctx.engine->owner_config().hw.adc_trim_mv);
    }
    g_ctx.mutated.store(true);
    const size_t n = web::format_owner_config_json(g_ctx.engine->owner_config(), g_ctx.owner_buf);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, g_ctx.owner_buf, static_cast<ssize_t>(n));
}

esp_err_t handle_wifi_get(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    if (g_ctx.wifi_cfg == nullptr) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Wi-Fi cfg missing");
        return ESP_FAIL;
    }
    char buf[384];
    const size_t n = web::format_wifi_ota_json(*g_ctx.wifi_cfg, buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, buf, static_cast<ssize_t>(n));
}

esp_err_t handle_wifi_post(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    if (g_ctx.wifi_cfg == nullptr || req->content_len <= 0 || req->content_len >= 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Body size invalid");
        return ESP_FAIL;
    }
    char body[512]{};
    int pos = 0;
    while (pos < req->content_len) {
        const int r = httpd_req_recv(req, body + pos, static_cast<size_t>(req->content_len - pos));
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return ESP_FAIL;
        }
        pos += r;
    }
    if (!web::apply_wifi_ota_json(*g_ctx.wifi_cfg, std::string_view(body, static_cast<size_t>(pos)))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Wi-Fi JSON");
        return ESP_FAIL;
    }
    if (g_ctx.nvs != nullptr) {
        uint8_t blob[core::kWifiOtaBlobSize]{};
        const size_t blen = core::encode_wifi_ota_blob(*g_ctx.wifi_cfg, blob);
        if (blen > 0) (void)g_ctx.nvs->save_wifi_blob({blob, blen});
    }
    char resp[384];
    const size_t n = web::format_wifi_ota_json(*g_ctx.wifi_cfg, resp);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, static_cast<ssize_t>(n));
}

esp_err_t handle_ota_status_get(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    core::OtaStatusSnapshot st{};
    if (g_ctx.ota_status != nullptr) st = *g_ctx.ota_status;
    char buf[256];
    const size_t n = web::format_ota_status_json(st, buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, buf, static_cast<ssize_t>(n));
}

esp_err_t handle_ota_check_post(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    g_ctx.req_ota_check.store(true);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"queued\":\"check\"}");
}

esp_err_t handle_ota_install_post(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    g_ctx.req_ota_install.store(true);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"queued\":\"install\"}");
}
} // namespace
} // namespace esp_net
