#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "core/ota_manifest.hpp"
#include "esp_net/esp_now_transport.hpp"
#include "esp_net/github_ota.hpp"
#include "esp_net/wifi_http_bridge.hpp"
#include "hal/board_entry.hpp"
#include "open_dial_version.h"
#include "ui/commander_ui.hpp"
#include "wire/match_recovery.hpp"
#include "wire/packets.hpp"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs_flash.h"

#include <cstdio>

namespace {

constexpr const char* kTag = "app_main";

uint64_t now_ms() {
    return static_cast<uint64_t>(esp_timer_get_time() / 1000LL);
}

uint32_t derive_node_id() {
    uint8_t mac[6]{};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        return 0x45535001U;
    }
    return (static_cast<uint32_t>(mac[2]) << 24) |
           (static_cast<uint32_t>(mac[3]) << 16) |
           (static_cast<uint32_t>(mac[4]) << 8) |
           static_cast<uint32_t>(mac[5]);
}

void verify_boot_partition() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            ESP_LOGI(kTag, "OTA image verified cleanly; rollback cancelled (v%s)", OPEN_DIAL_VERSION_STRING);
        }
    }
}

void update_join_url_banner(esp_net::EspNowTransport& transport, ui::CommanderUi& ui) {
    char ip_str[32]{};
    transport.get_local_ip_str(ip_str, sizeof(ip_str));
    char join_url[64]{};
    std::snprintf(join_url, sizeof(join_url), "http://%s/", ip_str);
    ui.set_join_url(join_url);
}

bool drain_esp_now_packets(esp_net::EspNowTransport& transport, core::CommanderEngine& engine, uint64_t cur_ms) {
    bool push_ws = false;
    uint8_t rx_buf[wire::kMaxWirePacketSize];
    uint8_t mac[6]{};
    for (int burst = 0; burst < 8; ++burst) {
        const size_t n = transport.poll_receive(rx_buf, mac);
        if (n == 0) break;
        wire::PacketType pt{};
        uint16_t pkt_pod = 0;
        uint8_t pkt_ver = 0;
        const wire::InspectResult ir = wire::inspect_packet({rx_buf, n}, pt, pkt_pod, pkt_ver);
        if (ir == wire::InspectResult::VersionMismatch) {
            if (pkt_pod == engine.pod_id() || pkt_pod == 0U || engine.pod_id() == 0U) {
                engine.report_protocol_mismatch(pkt_ver, cur_ms);
                push_ws = true;
            }
            continue;
        }
        if (ir != wire::InspectResult::Ok) continue;
        engine.observe_nearby_pod(pkt_pod, transport.current_channel(), cur_ms);
        if (pkt_pod != engine.pod_id()) continue;

        if (pt == wire::PacketType::StateSync) {
            core::StateSnapshot snap{};
            if (wire::decode_state_sync({rx_buf, n}, snap)) push_ws |= engine.apply_remote_sync(snap, cur_ms);
        } else if (pt == wire::PacketType::Beacon) {
            core::BeaconInfo b{};
            if (wire::decode_beacon({rx_buf, n}, b)) engine.apply_remote_beacon(b, cur_ms);
        } else if (pt == wire::PacketType::Hello) {
            core::HelloInfo h{};
            if (wire::decode_hello({rx_buf, n}, h)) engine.apply_remote_hello(h, cur_ms);
        } else if (pt == wire::PacketType::SeatProfile) {
            wire::SeatProfileWireMsg pm{};
            if (wire::decode_seat_profile({rx_buf, n}, pm) && pm.sender_node_id != engine.node_id()) {
                push_ws |= engine.apply_remote_seat_profile(
                    pm.seat_index, pm.profile, pm.sender_is_host, cur_ms);
            }
        }
    }
    return push_ws;
}
} // namespace
