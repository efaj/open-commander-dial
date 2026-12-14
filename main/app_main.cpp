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

void broadcast_esp_now_packets(esp_net::EspNowTransport& transport, core::CommanderEngine& engine,
                               bool has_encoder, uint64_t cur_ms, bool& push_ws) {
    if (engine.should_broadcast_sync(cur_ms)) {
        uint8_t tx_buf[wire::kMaxWirePacketSize];
        const size_t tx_len = wire::encode_state_sync(engine.export_snapshot(cur_ms), tx_buf);
        if (tx_len > 0 && transport.broadcast({tx_buf, tx_len})) engine.mark_sync_broadcasted(cur_ms);
        push_ws = true;
    }
    if (engine.should_broadcast_beacon(cur_ms)) {
        uint8_t bbuf[wire::kMaxWirePacketSize];
        const size_t blen = wire::encode_beacon(engine.export_beacon(transport.current_channel(), cur_ms), bbuf);
        if (blen > 0 && transport.broadcast({bbuf, blen})) engine.mark_beacon_broadcasted(cur_ms);
    }
    while (true) {
        const uint8_t seat = engine.next_dirty_profile_seat();
        if (seat == core::kNoSeat) break;
        wire::SeatProfileWireMsg msg{};
        msg.pod_id = engine.pod_id();
        msg.game_epoch = engine.game_epoch();
        msg.sender_node_id = engine.node_id();
        msg.writer_slot = engine.writer_slot();
        msg.sender_is_host = engine.is_host();
        msg.seat_index = seat;
        msg.profile = engine.seat_profile(seat);
        uint8_t pbuf[wire::kMaxWirePacketSize];
        const size_t plen = wire::encode_seat_profile(msg, pbuf);
        if (plen > 0 && transport.broadcast({pbuf, plen})) {
            engine.clear_dirty_profile_seat(seat);
            push_ws = true;
        } else {
            break;
        }
    }
    if (!engine.is_host() && engine.consume_hello_request(cur_ms)) {
        uint8_t hbuf[wire::kMaxWirePacketSize];
        const size_t hlen = wire::encode_hello(engine.export_hello(has_encoder ? 0x01 : 0x00), hbuf);
        if (hlen > 0) transport.broadcast({hbuf, hlen});
    }
}

struct OtaProgressCtx {
    core::OtaStatusSnapshot* status;
    ui::CommanderUi* ui;
};

void handle_ota_requests(core::CommanderEngine& engine, hal::INvsStore& nvs, const hal::BoardCapabilities& caps,
                         esp_net::EspNowTransport& transport, esp_net::WifiHttpBridge& http_bridge,
                         ui::CommanderUi& ui, const core::WifiOtaConfig& wifi_cfg,
                         esp_net::GithubOtaManager& ota_mgr, core::OtaManifestResult& ota_manifest,
                         core::OtaStatusSnapshot& ota_status, uint64_t cur_ms) {
    if (ui.consume_ota_check_request() || http_bridge.consume_ota_check_request()) {
        ota_status.status = core::OtaCheckStatus::Checking;
        std::snprintf(ota_status.message, sizeof(ota_status.message), "Checking GitHub...");
        ui.set_ota_status(ota_status);
        lv_timer_handler();
        (void)ota_mgr.check_manifest(wifi_cfg, caps, transport, ota_manifest, ota_status);
        ui.set_ota_status(ota_status);
    }
    if ((ui.consume_ota_install_request() || http_bridge.consume_ota_install_request()) &&
        ota_status.status == core::OtaCheckStatus::UpdateAvailable) {
        OtaProgressCtx pctx{&ota_status, &ui};
        auto progress_cb = [](uint8_t pct, void* raw) {
            auto* c = static_cast<OtaProgressCtx*>(raw);
            c->status->progress_pct = pct;
            c->ui->set_ota_status(*c->status);
            lv_timer_handler();
        };
        const bool ok = ota_mgr.perform_ota(
            wifi_cfg, ota_status.pending_target, caps, transport, progress_cb, &pctx, ota_status);
        ui.set_ota_status(ota_status);
        lv_timer_handler();
        (void)wire::save_match_checkpoint_to_nvs(engine, nvs, cur_ms);
        vTaskDelay(pdMS_TO_TICKS(ok ? 300 : 1500));
        esp_restart();
    }
}

} // namespace

extern "C" void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    auto& hal = hal::board_hal();
    auto& nvs = hal::board_nvs();
    const auto& caps = hal.capabilities();
    ESP_LOGI(kTag, "Booting board=%s isa=%s chip=%s (%ux%u, psram=%d, rotary=%d)",
             caps.board_id, caps.isa_name, caps.chip_name,
             caps.screen_width, caps.screen_height,
             caps.has_psram ? 1 : 0, caps.has_rotary_encoder ? 1 : 0);

    lv_init();
    if (!hal::board_init_lvgl_display()) {
        ESP_LOGE(kTag, "Display init failed");
        return;
    }

    uint16_t pin = 0;
    (void)nvs.load_pod_pin(pin);
    const uint64_t t0 = now_ms();

    static core::GameEventLog event_log;
    static core::CommanderEngine engine;
    engine.attach_event_log(&event_log);
    engine.attach_nvs(&nvs);
    engine.init(derive_node_id(), 0, pin, true, t0);
    hal.set_battery_trim_mv(engine.owner_config().hw.adc_trim_mv);

    static wire::MatchRecoveryController recovery;
    const bool probe_started = recovery.begin_boot_probe(engine, &nvs, true, t0);

    static core::WifiOtaConfig wifi_cfg{};
    std::snprintf(wifi_cfg.manifest_url, sizeof(wifi_cfg.manifest_url), "%s", OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL);
    {
        uint8_t wblob[core::kWifiOtaBlobSize]{};
        size_t wlen = 0;
        if (nvs.load_wifi_blob(wblob, wlen)) {
            core::WifiOtaConfig loaded{};
            if (core::decode_wifi_ota_blob({wblob, wlen}, loaded)) wifi_cfg = loaded;
        }
    }

    static core::OtaStatusSnapshot ota_status{};
    std::snprintf(ota_status.current_version, sizeof(ota_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);
    static core::OtaManifestResult ota_manifest{};
    static esp_net::GithubOtaManager ota_mgr;

    static esp_net::EspNowTransport transport;
    transport.init(esp_net::WifiModeKind::OfflineSoftApCh6, "CommanderPod", nullptr,
                   core::offline_channel_for_pod(pin));
    uint16_t active_pod_id = engine.pod_id();

    static esp_net::WifiHttpBridge http_bridge;
    http_bridge.start(engine, caps, 80, &nvs, &wifi_cfg, &ota_status, ota_mgr.current_ota_state_string(),
                      &hal, transport.current_channel(), 0);

    static ui::CommanderUi ui;
    ui.init(hal, engine, &nvs, t0);
    ui.set_ota_status(ota_status);

    if (probe_started) {
        uint8_t hbuf[wire::kMaxWirePacketSize];
        const size_t hlen = wire::encode_hello(
            engine.export_hello(caps.has_rotary_encoder ? 0x01 : 0x00), hbuf);
        if (hlen > 0) (void)transport.broadcast({hbuf, hlen});
    }

    verify_boot_partition();
    update_join_url_banner(transport, ui);

    uint64_t last_ms = t0;
    while (true) {
        const uint64_t cur_ms = now_ms();
        const uint32_t dt = static_cast<uint32_t>(cur_ms - last_ms);
        last_ms = cur_ms;
        lv_tick_inc(dt > 0 ? dt : 10);

        bool push_ws = ui.is_phone_setup_mode() ? false : drain_esp_now_packets(transport, engine, cur_ms);
        if (transport.consume_ip_changed()) update_join_url_banner(transport, ui);
        if (http_bridge.poll_mutated()) push_ws = true;

        engine.tick(cur_ms);
        recovery.tick(engine, &nvs, &hal, cur_ms);
        ui.update(cur_ms);
        handle_ota_requests(engine, nvs, caps, transport, http_bridge, ui,
                            wifi_cfg, ota_mgr, ota_manifest, ota_status, cur_ms);

        if (engine.pod_id() != active_pod_id) {
            active_pod_id = engine.pod_id();
            transport.reconfigure_offline_channel(core::offline_channel_for_pod(active_pod_id));
        }
        if (!ui.is_phone_setup_mode()) {
            broadcast_esp_now_packets(transport, engine, caps.has_rotary_encoder, cur_ms, push_ws);
        }
        if (push_ws) http_bridge.broadcast_state(cur_ms);
        http_bridge.broadcast_logs();

        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
