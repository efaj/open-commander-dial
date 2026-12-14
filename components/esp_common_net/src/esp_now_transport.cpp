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
} // namespace esp_net
