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

esp_err_t handle_diag_get(httpd_req_t* req) {
    if (!check_http_pin(req)) return ESP_FAIL;
    hal::BoardDiagSnapshot d = g_ctx.hal ? g_ctx.hal->diag_snapshot() : hal::BoardDiagSnapshot{};
    d.adc_trim_mv = g_ctx.engine->owner_config().hw.adc_trim_mv;
    const auto rot = g_ctx.engine->owner_config().hw.rotation;
    const uint16_t w = (g_ctx.caps && g_ctx.caps->screen_width) ? g_ctx.caps->screen_width : 360U;
    const uint16_t h = (g_ctx.caps && g_ctx.caps->screen_height) ? g_ctx.caps->screen_height : 360U;
    if (rot == core::ScreenRotation::Rot90) {
        d.rot_touch_x = d.raw_touch_y;
        d.rot_touch_y = static_cast<uint16_t>((w > d.raw_touch_x) ? (w - 1U - d.raw_touch_x) : 0U);
    } else if (rot == core::ScreenRotation::Rot180) {
        d.rot_touch_x = static_cast<uint16_t>((w > d.raw_touch_x) ? (w - 1U - d.raw_touch_x) : 0U);
        d.rot_touch_y = static_cast<uint16_t>((h > d.raw_touch_y) ? (h - 1U - d.raw_touch_y) : 0U);
    } else if (rot == core::ScreenRotation::Rot270) {
        d.rot_touch_x = static_cast<uint16_t>((h > d.raw_touch_y) ? (h - 1U - d.raw_touch_y) : 0U);
        d.rot_touch_y = d.raw_touch_x;
    } else {
        d.rot_touch_x = d.raw_touch_x;
        d.rot_touch_y = d.raw_touch_y;
    }
    char buf[512];
    const size_t n = web::format_diag_json(d, g_ctx.wifi_channel, g_ctx.wifi_mode, buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, buf, static_cast<ssize_t>(n));
}

esp_err_t handle_ota_post(httpd_req_t* req) {
    const char* hdr_isa = nullptr;
    (void)hdr_isa;
    char expected_buf[96];
    if (httpd_req_get_hdr_value_str(req, "X-Target-Chip", expected_buf, sizeof(expected_buf)) == ESP_OK) {
        if (std::strcmp(expected_buf, g_ctx.caps->chip_name) != 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ISA/Chip mismatch");
            return ESP_FAIL;
        }
    }

    const esp_partition_t* update_part = esp_ota_get_next_update_partition(nullptr);
    if (update_part == nullptr) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
        return ESP_FAIL;
    }

    esp_ota_handle_t ota_handle = 0;
    bool ota_started = false;
    uint8_t chunk[1024];
    int remaining = req->content_len;
    bool checked_header = false;

    while (remaining > 0) {
        const int to_read = (remaining < static_cast<int>(sizeof(chunk))) ? remaining : static_cast<int>(sizeof(chunk));
        const int recv_len = httpd_req_recv(req, reinterpret_cast<char*>(chunk), static_cast<size_t>(to_read));
        if (recv_len <= 0) {
            if (recv_len == HTTPD_SOCK_ERR_TIMEOUT) continue;
            if (ota_started) esp_ota_abort(ota_handle);
            return ESP_FAIL;
        }

        const uint8_t* payload = chunk;
        int payload_len = recv_len;
        if (!checked_header) {
            checked_header = true;
            if (recv_len >= static_cast<int>(sizeof(FirmwareManifestHeader))) {
                FirmwareManifestHeader mh{};
                std::memcpy(&mh, chunk, sizeof(mh));
                if (mh.magic == kManifestMagic) {
                    if (std::strncmp(mh.isa, g_ctx.caps->isa_name, sizeof(mh.isa)) != 0 ||
                        std::strncmp(mh.chip, g_ctx.caps->chip_name, sizeof(mh.chip)) != 0) {
                        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "OTA manifest ISA/chip mismatch");
                        return ESP_FAIL;
                    }
                    payload += sizeof(FirmwareManifestHeader);
                    payload_len -= static_cast<int>(sizeof(FirmwareManifestHeader));
                }
            }
            if (esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle) != ESP_OK) {
                httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_begin failed");
                return ESP_FAIL;
            }
            ota_started = true;
        }

        if (payload_len > 0 && esp_ota_write(ota_handle, payload, static_cast<size_t>(payload_len)) != ESP_OK) {
            esp_ota_abort(ota_handle);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_write failed");
            return ESP_FAIL;
        }
        remaining -= recv_len;
    }

    if (!ota_started || esp_ota_end(ota_handle) != ESP_OK || esp_ota_set_boot_partition(update_part) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "OTA validation failed");
        return ESP_FAIL;
    }
    httpd_resp_sendstr(req, "{\"ok\":true}");
    return ESP_OK;
}

#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
esp_err_t handle_ws(httpd_req_t* req) {
    if (req->method == HTTP_GET) {
        char json_buf[3072];
        const size_t n = web::format_state_json(*g_ctx.engine, monotonic_ms(), json_buf);
        if (n > 0) {
            httpd_ws_frame_t pkt{};
            pkt.type = HTTPD_WS_TYPE_TEXT;
            pkt.payload = reinterpret_cast<uint8_t*>(json_buf);
            pkt.len = n;
            (void)httpd_ws_send_frame(req, &pkt);
        }
        return ESP_OK;
    }

    httpd_ws_frame_t pkt{};
    pkt.type = HTTPD_WS_TYPE_TEXT;
    if (httpd_ws_recv_frame(req, &pkt, 0) != ESP_OK || pkt.len == 0 || pkt.len >= 512) {
        return ESP_OK;
    }
    uint8_t rx_buf[512]{};
    pkt.payload = rx_buf;
    if (httpd_ws_recv_frame(req, &pkt, pkt.len) == ESP_OK) {
        if (web::apply_phone_intent_json(
                *g_ctx.engine,
                std::string_view(reinterpret_cast<const char*>(rx_buf), pkt.len),
                monotonic_ms())) {
            g_ctx.mutated.store(true);
        }
    }
    return ESP_OK;
}
#endif

} // namespace

bool WifiHttpBridge::start(core::CommanderEngine& engine, const hal::BoardCapabilities& caps, uint16_t port,
                           hal::INvsStore* nvs, core::WifiOtaConfig* wifi_cfg,
                           const core::OtaStatusSnapshot* ota_status, const char* ota_state,
                           hal::IBoardHal* hal, uint8_t wifi_channel, uint8_t wifi_mode) {
    engine_ = &engine;
    caps_ = &caps;
    g_ctx.engine = &engine;
    g_ctx.caps = &caps;
    g_ctx.nvs = nvs;
    g_ctx.hal = hal;
    g_ctx.wifi_channel = wifi_channel;
    g_ctx.wifi_mode = wifi_mode;
    g_ctx.wifi_cfg = wifi_cfg;
    g_ctx.ota_status = ota_status;
    g_ctx.ota_state = (ota_state && ota_state[0]) ? ota_state : "valid";

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = port;
    cfg.max_uri_handlers = 16;

    httpd_handle_t srv = nullptr;
    if (httpd_start(&srv, &cfg) != ESP_OK) {
        ESP_LOGE(kTag, "httpd_start failed");
        return false;
    }
    server_ = srv;
    g_ctx.server = srv;

    static const httpd_uri_t uri_root = {
        .uri = "/", .method = HTTP_GET, .handler = handle_index_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_info = {
        .uri = "/api/device-info", .method = HTTP_GET, .handler = handle_device_info_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_log = {
        .uri = "/api/log", .method = HTTP_GET, .handler = handle_log_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_owner_get = {
        .uri = "/api/owner", .method = HTTP_GET, .handler = handle_owner_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_owner_post = {
        .uri = "/api/owner", .method = HTTP_POST, .handler = handle_owner_post, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_wifi_get = {
        .uri = "/api/wifi", .method = HTTP_GET, .handler = handle_wifi_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_wifi_post = {
        .uri = "/api/wifi", .method = HTTP_POST, .handler = handle_wifi_post, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_ota_status = {
        .uri = "/api/ota/status", .method = HTTP_GET, .handler = handle_ota_status_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_ota_check = {
        .uri = "/api/ota/check", .method = HTTP_POST, .handler = handle_ota_check_post, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_ota_install = {
        .uri = "/api/ota/install", .method = HTTP_POST, .handler = handle_ota_install_post, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_ota = {
        .uri = "/api/ota", .method = HTTP_POST, .handler = handle_ota_post, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    static const httpd_uri_t uri_diag = {
        .uri = "/api/diag", .method = HTTP_GET, .handler = handle_diag_get, .user_ctx = nullptr
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
        , .is_websocket = false, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
#endif
    };
    httpd_register_uri_handler(srv, &uri_root);
    httpd_register_uri_handler(srv, &uri_info);
    httpd_register_uri_handler(srv, &uri_log);
    httpd_register_uri_handler(srv, &uri_owner_get);
    httpd_register_uri_handler(srv, &uri_owner_post);
    httpd_register_uri_handler(srv, &uri_wifi_get);
    httpd_register_uri_handler(srv, &uri_wifi_post);
    httpd_register_uri_handler(srv, &uri_ota_status);
    httpd_register_uri_handler(srv, &uri_ota_check);
    httpd_register_uri_handler(srv, &uri_ota_install);
    httpd_register_uri_handler(srv, &uri_ota);
    httpd_register_uri_handler(srv, &uri_diag);

#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
    static const httpd_uri_t uri_ws = {
        .uri = "/ws", .method = HTTP_GET, .handler = handle_ws, .user_ctx = nullptr,
        .is_websocket = true, .handle_ws_control_frames = false, .supported_subprotocol = nullptr
    };
    httpd_register_uri_handler(srv, &uri_ws);
#endif
    return true;
}

void WifiHttpBridge::stop() {
    if (server_ != nullptr) {
        httpd_stop(static_cast<httpd_handle_t>(server_));
        server_ = nullptr;
        g_ctx.server = nullptr;
    }
}

void WifiHttpBridge::set_wifi_diag(uint8_t wifi_channel, uint8_t wifi_mode) {
    g_ctx.wifi_channel = wifi_channel;
    g_ctx.wifi_mode = wifi_mode;
}

void WifiHttpBridge::broadcast_state(uint64_t now_ms) {
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
    if (server_ == nullptr || engine_ == nullptr) return;
    char json_buf[3072];
    const size_t n = web::format_state_json(*engine_, now_ms, json_buf);
    if (n == 0) return;

    int fds[8]{};
    size_t nfds = 8;
    if (httpd_get_client_list(static_cast<httpd_handle_t>(server_), &nfds, fds) != ESP_OK) return;

    httpd_ws_frame_t pkt{};
    pkt.type = HTTPD_WS_TYPE_TEXT;
    pkt.payload = reinterpret_cast<uint8_t*>(json_buf);
    pkt.len = n;
    for (size_t i = 0; i < nfds; ++i) {
        if (httpd_ws_get_fd_info(static_cast<httpd_handle_t>(server_), fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            (void)httpd_ws_send_frame_async(static_cast<httpd_handle_t>(server_), fds[i], &pkt);
        }
    }
#else
    (void)now_ms;
#endif
}

void WifiHttpBridge::broadcast_logs() {
#if defined(CONFIG_HTTPD_WS_SUPPORT) && CONFIG_HTTPD_WS_SUPPORT
    if (server_ == nullptr || engine_ == nullptr || engine_->event_log() == nullptr) {
        return;
    }
    const core::GameEventLog* log = engine_->event_log();
    if (engine_->game_epoch() != last_log_epoch_) {
        last_log_epoch_ = engine_->game_epoch();
        last_log_id_ = 0;
    }
    const uint32_t head = log->head_id();
    if (head == 0 || head <= last_log_id_) {
        return;
    }

    int fds[8]{};
    size_t nfds = 8;
    const bool have_clients =
        (httpd_get_client_list(static_cast<httpd_handle_t>(server_), &nfds, fds) == ESP_OK);

    uint32_t cur = std::max<uint32_t>(log->tail_id(), last_log_id_ + 1U);
    char log_buf[web::kMaxWsLogJsonSize];
    while (cur <= head) {
        core::GameLogEntry entry{};
        if (log->get_entry(cur, entry)) {
            const size_t n = web::format_log_entry_ws_json(engine_->game_epoch(), entry, log_buf);
            if (n > 0 && have_clients) {
                httpd_ws_frame_t pkt{};
                pkt.type = HTTPD_WS_TYPE_TEXT;
                pkt.payload = reinterpret_cast<uint8_t*>(log_buf);
                pkt.len = n;
                for (size_t i = 0; i < nfds; ++i) {
                    if (httpd_ws_get_fd_info(static_cast<httpd_handle_t>(server_), fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
                        (void)httpd_ws_send_frame_async(static_cast<httpd_handle_t>(server_), fds[i], &pkt);
                    }
                }
            }
        }
        last_log_id_ = cur;
        ++cur;
    }
#endif
}

bool WifiHttpBridge::poll_mutated() {
    return g_ctx.mutated.exchange(false);
}

bool WifiHttpBridge::consume_ota_check_request() {
    return g_ctx.req_ota_check.exchange(false);
}

bool WifiHttpBridge::consume_ota_install_request() {
    return g_ctx.req_ota_install.exchange(false);
}

} // namespace esp_net
