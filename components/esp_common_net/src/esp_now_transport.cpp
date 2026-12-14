#include "esp_net/esp_now_transport.hpp"

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"

#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace esp_net {

namespace {

constexpr const char* kTag = "esp_now_xport";

struct RxFrame {
    uint8_t mac[6];
    uint16_t len;
    uint8_t data[wire::kMaxWirePacketSize];
};

StaticQueue_t g_rx_queue_struct;
uint8_t g_rx_queue_storage[EspNowTransport::kRxQueueDepth * sizeof(RxFrame)];
QueueHandle_t g_rx_queue = nullptr;

#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
constexpr uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Wi-Fi task safety: push raw <=250B frame into static FreeRTOS queue, zero parsing/UI here
void esp_now_recv_isr_cb(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (g_rx_queue == nullptr || info == nullptr || data == nullptr ||
        len <= 0 || len > static_cast<int>(wire::kMaxWirePacketSize)) {
        return;
    }
    RxFrame frame{};
    std::memcpy(frame.mac, info->src_addr, 6);
    frame.len = static_cast<uint16_t>(len);
    std::memcpy(frame.data, data, static_cast<size_t>(len));
    (void)xQueueSend(g_rx_queue, &frame, 0);
}

struct IpEventCtx {
    EspNowTransport* self{nullptr};
    char* local_ip{nullptr};
    size_t local_ip_len{0};
    std::atomic<bool>* ip_changed{nullptr};
    uint8_t* channel{nullptr};
    bool* channel_locked{nullptr};
};

IpEventCtx g_ip_ctx;

void sta_got_ip_handler(void* /*arg*/, esp_event_base_t base, int32_t id, void* data) {
    if (base != IP_EVENT || id != IP_EVENT_STA_GOT_IP || data == nullptr) {
        return;
    }
    const auto* ev = static_cast<const ip_event_got_ip_t*>(data);
    if (g_ip_ctx.local_ip != nullptr && ev->ip_info.ip.addr != 0) {
        std::snprintf(g_ip_ctx.local_ip, g_ip_ctx.local_ip_len, IPSTR, IP2STR(&ev->ip_info.ip));
        uint8_t primary = 0;
        wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
        if (esp_wifi_get_channel(&primary, &second) == ESP_OK && primary >= 1 && primary <= 13) {
            if (g_ip_ctx.channel) *g_ip_ctx.channel = primary;
            if (g_ip_ctx.channel_locked) *g_ip_ctx.channel_locked = true;
        }
        if (g_ip_ctx.ip_changed) {
            g_ip_ctx.ip_changed->store(true, std::memory_order_release);
        }
        ESP_LOGI(kTag, "STA IP acquired: %s (ch=%u)", g_ip_ctx.local_ip, primary);
    }
}
#endif

} // namespace

bool EspNowTransport::init(WifiModeKind mode, const char* ssid, const char* password, uint8_t softap_channel) {
    if (g_rx_queue == nullptr) {
        g_rx_queue = xQueueCreateStatic(kRxQueueDepth, sizeof(RxFrame), g_rx_queue_storage, &g_rx_queue_struct);
    }
    mode_ = mode;
    channel_ = std::clamp<uint8_t>(softap_channel, 1, 13);

#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    if (mode == WifiModeKind::OfflineSoftApCh6) {
        ap_netif_ = esp_netif_create_default_wifi_ap();
        sta_netif_ = esp_netif_create_default_wifi_sta();
    } else {
        sta_netif_ = esp_netif_create_default_wifi_sta();
        g_ip_ctx.self = this;
        g_ip_ctx.local_ip = local_ip_;
        g_ip_ctx.local_ip_len = sizeof(local_ip_);
        g_ip_ctx.ip_changed = &ip_changed_;
        g_ip_ctx.channel = &channel_;
        g_ip_ctx.channel_locked = &channel_locked_;
        ESP_ERROR_CHECK(esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &sta_got_ip_handler, nullptr, nullptr));
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    if (mode == WifiModeKind::OfflineSoftApCh6) {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        wifi_config_t ap_cfg{};
        std::snprintf(reinterpret_cast<char*>(ap_cfg.ap.ssid), sizeof(ap_cfg.ap.ssid),
                      "%s", (ssid && ssid[0]) ? ssid : "CommanderPod");
        ap_cfg.ap.ssid_len = static_cast<uint8_t>(std::strlen(reinterpret_cast<const char*>(ap_cfg.ap.ssid)));
        ap_cfg.ap.channel = channel_;
        ap_cfg.ap.max_connection = 8;
        ap_cfg.ap.authmode = (password && std::strlen(password) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        if (ap_cfg.ap.authmode != WIFI_AUTH_OPEN) {
            std::snprintf(reinterpret_cast<char*>(ap_cfg.ap.password), sizeof(ap_cfg.ap.password), "%s", password);
        }
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
        ESP_ERROR_CHECK(esp_wifi_start());
        ESP_ERROR_CHECK(esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE));
        channel_locked_ = true;

        if (ap_netif_ != nullptr) {
            esp_netif_ip_info_t info{};
            if (esp_netif_get_ip_info(static_cast<esp_netif_t*>(ap_netif_), &info) == ESP_OK &&
                info.ip.addr != 0) {
                std::snprintf(local_ip_, sizeof(local_ip_), IPSTR, IP2STR(&info.ip));
            } else {
                std::snprintf(local_ip_, sizeof(local_ip_), "192.168.4.1");
            }
            ip_changed_.store(true, std::memory_order_release);
        }
    } else {
        std::snprintf(local_ip_, sizeof(local_ip_), "0.0.0.0");
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());
        if (ssid && ssid[0]) {
            wifi_config_t sta_cfg{};
            std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.ssid), sizeof(sta_cfg.sta.ssid), "%s", ssid);
            if (password) {
                std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.password), sizeof(sta_cfg.sta.password), "%s", password);
            }
            ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
            (void)esp_wifi_connect();
        }
        ESP_ERROR_CHECK(esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE));
        channel_locked_ = false;
    }

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(esp_now_recv_isr_cb));

    esp_now_peer_info_t bcast_peer{};
    std::memcpy(bcast_peer.peer_addr, kBroadcastMac, 6);
    bcast_peer.channel = 0; // Follow current radio channel
    bcast_peer.encrypt = false;
    (void)esp_now_add_peer(&bcast_peer);

    initialized_ = true;
    ESP_LOGI(kTag, "ESP-NOW initialized on ch=%u (ip=%s)", channel_, local_ip_);
    return true;
#else
    (void)ssid;
    (void)password;
    ESP_LOGW(kTag, "SOC_WIFI_SUPPORTED disabled on this target; ESP-NOW running in offline queue stub");
    initialized_ = true;
    return true;
#endif
}

bool EspNowTransport::hop_channel(uint8_t channel) {
    channel_ = std::clamp<uint8_t>(channel, 1, 13);
#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    if (!initialized_) return false;
    return esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE) == ESP_OK;
#else
    return initialized_;
#endif
}

bool EspNowTransport::lock_channel(uint8_t channel) {
    channel_locked_ = true;
    return hop_channel(channel);
}

bool EspNowTransport::reconfigure_offline_channel(uint8_t channel) {
    const uint8_t target = std::clamp<uint8_t>(channel, 1, 13);
    if (!initialized_) {
        channel_ = target;
        return false;
    }
    if (channel_ == target) {
        return true;
    }
    if (mode_ != WifiModeKind::OfflineSoftApCh6) {
        return hop_channel(target);
    }
    channel_ = target;
#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    wifi_config_t ap_cfg{};
    if (esp_wifi_get_config(WIFI_IF_AP, &ap_cfg) == ESP_OK) {
        ap_cfg.ap.channel = channel_;
        (void)esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    }
    const esp_err_t rc = esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
    ESP_LOGI(kTag, "Reconfigured SoftAP/ESP-NOW offline channel -> %u", channel_);
    return rc == ESP_OK;
#else
    return true;
#endif
}

bool EspNowTransport::connect_sta_for_ota(const char* ssid, const char* password, uint32_t timeout_ms) {
#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    if (!initialized_ || ssid == nullptr || ssid[0] == '\0') {
        return false;
    }
    esp_netif_t* sta = static_cast<esp_netif_t*>(sta_netif_);
    if (sta == nullptr) {
        sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    }
    if (sta == nullptr) {
        return false;
    }
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(sta, &info) == ESP_OK && info.ip.addr != 0) {
        return true;
    }

    wifi_config_t sta_cfg{};
    std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.ssid), sizeof(sta_cfg.sta.ssid), "%s", ssid);
    if (password != nullptr) {
        std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.password), sizeof(sta_cfg.sta.password), "%s", password);
    }
    if (esp_wifi_set_config(WIFI_IF_STA, &sta_cfg) != ESP_OK) {
        return false;
    }
    (void)esp_wifi_connect();

    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    while (xTaskGetTickCount() < deadline) {
        if (esp_netif_get_ip_info(sta, &info) == ESP_OK && info.ip.addr != 0) {
            ESP_LOGI(kTag, "STA connected for OTA: " IPSTR, IP2STR(&info.ip));
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
#else
    (void)ssid;
    (void)password;
    (void)timeout_ms;
    return false;
#endif
}

bool EspNowTransport::broadcast(std::span<const uint8_t> packet) {
    if (!initialized_ || packet.empty() || packet.size() > wire::kMaxWirePacketSize) {
        return false;
    }
#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    return esp_now_send(kBroadcastMac, packet.data(), packet.size()) == ESP_OK;
#else
    return false;
#endif
}

size_t EspNowTransport::poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) {
    if (g_rx_queue == nullptr || out_buf.empty()) {
        return 0;
    }
    RxFrame frame{};
    if (xQueueReceive(g_rx_queue, &frame, 0) != pdTRUE) {
        return 0;
    }
    const size_t copy_len = std::min<size_t>(frame.len, out_buf.size());
    std::memcpy(out_buf.data(), frame.data, copy_len);
    std::memcpy(out_mac, frame.mac, 6);
    return copy_len;
}

void EspNowTransport::get_local_ip_str(char* out, size_t max_len) const {
    if (out == nullptr || max_len == 0) return;
#if defined(CONFIG_SOC_WIFI_SUPPORTED) && CONFIG_SOC_WIFI_SUPPORTED
    esp_netif_t* netif = (mode_ == WifiModeKind::LanStationScan)
                             ? static_cast<esp_netif_t*>(sta_netif_)
                             : static_cast<esp_netif_t*>(ap_netif_);
    if (netif == nullptr) {
        netif = esp_netif_get_handle_from_ifkey(
            mode_ == WifiModeKind::LanStationScan ? "WIFI_STA_DEF" : "WIFI_AP_DEF");
    }
    if (netif != nullptr) {
        esp_netif_ip_info_t info{};
        if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
            std::snprintf(out, max_len, IPSTR, IP2STR(&info.ip));
            return;
        }
    }
#endif
    std::snprintf(out, max_len, "%s", local_ip_);
}

bool EspNowTransport::consume_ip_changed() {
    return ip_changed_.exchange(false, std::memory_order_acq_rel);
}

} // namespace esp_net
