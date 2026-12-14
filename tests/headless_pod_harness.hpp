#pragma once

#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"
#include "hal/peer_transport.hpp"
#include "ui/commander_ui.hpp"
#include "ui/radial_layout.hpp"
#include "wire/packets.hpp"
#include "lvgl.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace test_harness {

inline void ensure_lvgl_initialized() {
    static bool initialized = false;
    if (!initialized) {
        lv_init();
        initialized = true;
    }
}

class MemoryNvsStore final : public hal::INvsStore {
public:
    bool load_pod_pin(uint16_t& out_pin) override {
        if (!has_pin_) return false;
        out_pin = pin_;
        return true;
    }
    bool save_pod_pin(uint16_t pin) override {
        pin_ = static_cast<uint16_t>(pin % 10000U);
        has_pin_ = true;
        return true;
    }
    bool load_owner_blob(std::span<uint8_t> out_buf, size_t& out_len) override {
        out_len = 0;
        if (owner_blob_.empty() || out_buf.size() < owner_blob_.size()) return false;
        std::memcpy(out_buf.data(), owner_blob_.data(), owner_blob_.size());
        out_len = owner_blob_.size();
        return true;
    }
    bool save_owner_blob(std::span<const uint8_t> blob) override {
        owner_blob_.assign(blob.begin(), blob.end());
        return true;
    }
    bool load_wifi_blob(std::span<uint8_t> out_buf, size_t& out_len) override {
        out_len = 0;
        if (wifi_blob_.empty() || out_buf.size() < wifi_blob_.size()) return false;
        std::memcpy(out_buf.data(), wifi_blob_.data(), wifi_blob_.size());
        out_len = wifi_blob_.size();
        return true;
    }
    bool save_wifi_blob(std::span<const uint8_t> blob) override {
        wifi_blob_.assign(blob.begin(), blob.end());
        return true;
    }

    bool load_match_checkpoint(std::span<uint8_t> out_buf, size_t& out_len) override {
        if (ckpt_blob_.empty() || ckpt_blob_.size() > out_buf.size()) {
            out_len = 0;
            return false;
        }
        std::copy(ckpt_blob_.begin(), ckpt_blob_.end(), out_buf.begin());
        out_len = ckpt_blob_.size();
        return true;
    }

    bool save_match_checkpoint(std::span<const uint8_t> blob) override {
        ckpt_blob_.assign(blob.begin(), blob.end());
        ++ckpt_write_count_;
        return true;
    }

    bool clear_match_checkpoint() override {
        ckpt_blob_.clear();
        ++ckpt_clear_count_;
        return true;
    }

    uint32_t ckpt_write_count() const { return ckpt_write_count_; }
    uint32_t ckpt_clear_count() const { return ckpt_clear_count_; }
    const std::vector<uint8_t>& ckpt_blob() const { return ckpt_blob_; }
    void set_ckpt_blob(std::vector<uint8_t> blob) { ckpt_blob_ = std::move(blob); }

private:
    bool has_pin_{false};
    uint16_t pin_{0};
    std::vector<uint8_t> owner_blob_;
    std::vector<uint8_t> wifi_blob_;
    std::vector<uint8_t> ckpt_blob_;
    uint32_t ckpt_write_count_{0};
    uint32_t ckpt_clear_count_{0};
};

class VirtualBoardHal final : public hal::IBoardHal {
public:
    VirtualBoardHal(uint16_t res, bool has_encoder, bool has_psram = true, bool has_button = false) {
        caps_.board_id = "headless_test";
        caps_.isa_name = "host";
        caps_.chip_name = "host_test";
        caps_.screen_width = res;
        caps_.screen_height = res;
        caps_.is_round = true;
        caps_.has_psram = has_psram;
        caps_.has_rotary_encoder = has_encoder;
        caps_.has_physical_button = has_button;
        caps_.has_haptics = true;
        caps_.has_battery_monitor = true;
    }

    const hal::BoardCapabilities& capabilities() const override { return caps_; }

    hal::InputSnapshot poll_input() override {
        hal::InputSnapshot out = state_;
        state_.encoder_delta = 0;
        return out;
    }

    void play_haptic(hal::HapticEffect effect) override {
        last_haptic_ = effect;
        const size_t idx = static_cast<size_t>(effect);
        if (idx < 4U) {
            ++haptic_counts_[idx];
        }
    }
    uint8_t battery_percent() const override { return battery_pct_; }
    bool is_charging() const override { return false; }
    void set_backlight(uint8_t pct) override {
        last_backlight_pct_ = pct;
        ++backlight_calls_;
    }

    void set_battery_percent_for_test(uint8_t pct) { battery_pct_ = pct; }
    void trigger_low_battery_ckpt_for_test() {
        battery_pct_ = 4;
        low_bat_ckpt_pending_ = true;
    }
    bool consume_low_battery_checkpoint() override {
        const bool v = low_bat_ckpt_pending_;
        low_bat_ckpt_pending_ = false;
        return v;
    }

    uint8_t battery_pct_{95};
    bool low_bat_ckpt_pending_{false};

    uint8_t last_backlight_pct() const { return last_backlight_pct_; }
    uint32_t backlight_call_count() const { return backlight_calls_; }
    uint32_t haptic_count(hal::HapticEffect effect) const {
        const size_t idx = static_cast<size_t>(effect);
        return idx < 4U ? haptic_counts_[idx] : 0U;
    }
    void clear_haptic_counts() {
        for (auto& c : haptic_counts_) c = 0;
    }

    void push_encoder(int16_t delta) {
        state_.encoder_delta = static_cast<int16_t>(state_.encoder_delta + delta);
        indev_encoder_diff_ = static_cast<int16_t>(indev_encoder_diff_ + delta);
    }

    void set_touch(bool pressed, int32_t x, int32_t y) {
        state_.touch_pressed = pressed;
        state_.touch_x = static_cast<uint16_t>(std::clamp<int32_t>(x, 0, caps_.screen_width - 1));
        state_.touch_y = static_cast<uint16_t>(std::clamp<int32_t>(y, 0, caps_.screen_height - 1));
    }

    void set_button(bool pressed) { state_.button_pressed = pressed; }

    // Non-destructive mirror accessors for LVGL virtual lv_indev_t read callbacks
    bool touch_pressed() const { return state_.touch_pressed; }
    int32_t touch_x() const { return state_.touch_x; }
    int32_t touch_y() const { return state_.touch_y; }
    int16_t take_indev_encoder_diff() {
        const int16_t d = indev_encoder_diff_;
        indev_encoder_diff_ = 0;
        return d;
    }

private:
    hal::BoardCapabilities caps_{};
    hal::InputSnapshot state_{};
    int16_t indev_encoder_diff_{0};
    hal::HapticEffect last_haptic_{hal::HapticEffect::TickLight};
    uint8_t last_backlight_pct_{100};
    uint32_t backlight_calls_{0};
    uint32_t haptic_counts_[4]{};
};

class InMemoryMeshBus;

class InMemoryPeerTransport final : public hal::IPeerTransport {
public:
    InMemoryPeerTransport(InMemoryMeshBus& bus, uint8_t seat_tag);
    ~InMemoryPeerTransport() override;

    bool broadcast(std::span<const uint8_t> packet) override;
    size_t poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) override;
    uint8_t current_channel() const override { return 6; }

    void enqueue_rx(std::span<const uint8_t> pkt, const uint8_t mac[6]) {
        if (pkt.size() > wire::kMaxWirePacketSize) return;
        QueuedFrame f{};
        f.len = pkt.size();
        std::memcpy(f.data, pkt.data(), pkt.size());
        std::memcpy(f.mac, mac, 6);
        rx_.push_back(f);
    }

    const uint8_t* mac() const { return mac_; }

private:
    struct QueuedFrame {
        size_t len{0};
        uint8_t data[wire::kMaxWirePacketSize]{};
        uint8_t mac[6]{};
    };

    InMemoryMeshBus& bus_;
    uint8_t mac_[6]{};
    std::deque<QueuedFrame> rx_;
};

class InMemoryMeshBus {
public:
    void attach(InMemoryPeerTransport* t) { endpoints_.push_back(t); }
    void detach(InMemoryPeerTransport* t) {
        endpoints_.erase(std::remove(endpoints_.begin(), endpoints_.end(), t), endpoints_.end());
    }
    void broadcast_from(const InMemoryPeerTransport* sender, std::span<const uint8_t> pkt) {
        assert(pkt.size() <= wire::kMaxWirePacketSize);
        for (auto* ep : endpoints_) {
            if (ep != sender) {
                ep->enqueue_rx(pkt, sender->mac());
            }
        }
    }

private:
    std::vector<InMemoryPeerTransport*> endpoints_;
};

inline InMemoryPeerTransport::InMemoryPeerTransport(InMemoryMeshBus& bus, uint8_t seat_tag)
    : bus_(bus) {
    mac_[0] = 0x02;
    mac_[4] = 0xCA;
    mac_[5] = seat_tag;
    bus_.attach(this);
}

inline InMemoryPeerTransport::~InMemoryPeerTransport() {
    bus_.detach(this);
}

inline bool InMemoryPeerTransport::broadcast(std::span<const uint8_t> packet) {
    if (packet.empty() || packet.size() > wire::kMaxWirePacketSize) {
        return false;
    }
    bus_.broadcast_from(this, packet);
    return true;
}

inline size_t InMemoryPeerTransport::poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) {
    if (rx_.empty() || out_buf.empty()) {
        return 0;
    }
    const QueuedFrame& f = rx_.front();
    const size_t n = std::min(f.len, out_buf.size());
    std::memcpy(out_buf.data(), f.data, n);
    std::memcpy(out_mac, f.mac, 6);
    rx_.pop_front();
    return n;
}

class HeadlessDialNode {
public:
    HeadlessDialNode(InMemoryMeshBus& bus, uint8_t seat, uint16_t res, uint16_t pin,
                     bool is_host, bool has_encoder, bool has_psram, uint64_t now_ms,
                     uint32_t node_id = 0, const MemoryNvsStore* seed_nvs = nullptr)
        : hal(res, has_encoder, has_psram, false),
          nvs(seed_nvs ? *seed_nvs : MemoryNvsStore{}),
          transport(bus, seat),
          fb(static_cast<size_t>(res) * res, 0) {
        ensure_lvgl_initialized();

        disp = lv_display_create(res, res);
        lv_display_set_user_data(disp, this);
        lv_display_set_flush_cb(disp, flush_cb);

        if (!has_psram) {
            draw_buf1.resize(static_cast<size_t>(res) * 20U);
            lv_display_set_buffers(disp, draw_buf1.data(), nullptr,
                                   draw_buf1.size() * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
        } else {
            draw_buf1.resize(static_cast<size_t>(res) * res);
            draw_buf2.resize(static_cast<size_t>(res) * res);
            lv_display_set_buffers(disp, draw_buf1.data(), draw_buf2.data(),
                                   draw_buf1.size() * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
        }

        ptr_indev = lv_indev_create();
        lv_indev_set_type(ptr_indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(ptr_indev, disp);
        lv_indev_set_user_data(ptr_indev, &hal);
        lv_indev_set_read_cb(ptr_indev, pointer_read_cb);

        if (has_encoder) {
            enc_indev = lv_indev_create();
            lv_indev_set_type(enc_indev, LV_INDEV_TYPE_ENCODER);
            lv_indev_set_display(enc_indev, disp);
            lv_indev_set_user_data(enc_indev, &hal);
            lv_indev_set_read_cb(enc_indev, encoder_read_cb);
        }

        const uint32_t effective_id = (node_id != 0) ? node_id : (0x54535400U | static_cast<uint32_t>(seat + 1U));
        engine.attach_event_log(&event_log);
        engine.attach_nvs(&nvs);
        engine.init(effective_id, seat, pin, is_host, now_ms);
        ui.init(hal, engine, &nvs, now_ms, disp);

        if (!is_host) {
            uint8_t hbuf[wire::kMaxWirePacketSize];
            const size_t hlen = wire::encode_hello(engine.export_hello(has_encoder ? 0x01 : 0x00), hbuf);
            if (hlen > 0) {
                transport.broadcast({hbuf, hlen});
            }
        }
    }

    ~HeadlessDialNode() {
        if (enc_indev != nullptr) {
            lv_indev_delete(enc_indev);
            enc_indev = nullptr;
        }
        if (ptr_indev != nullptr) {
            lv_indev_delete(ptr_indev);
            ptr_indev = nullptr;
        }
        if (disp != nullptr) {
            lv_display_delete(disp);
            disp = nullptr;
        }
    }

    HeadlessDialNode(const HeadlessDialNode&) = delete;
    HeadlessDialNode& operator=(const HeadlessDialNode&) = delete;

    bool step_rx_and_ui(uint64_t now_ms) {
        bool changed = false;
        uint8_t rx_buf[wire::kMaxWirePacketSize];
        uint8_t mac[6]{};
        if (!ui.is_phone_setup_mode()) {
            for (int burst = 0; burst < 32; ++burst) {
                const size_t n = transport.poll_receive(rx_buf, mac);
                if (n == 0) break;
                wire::PacketType pt{};
                uint16_t pkt_pod = 0;
                uint8_t wire_ver = 0;
                const wire::InspectResult ir =
                    wire::inspect_packet({rx_buf, n}, pt, pkt_pod, wire_ver);
                if (ir == wire::InspectResult::VersionMismatch) {
                    if (pkt_pod == engine.pod_id() || pkt_pod == 0U || engine.pod_id() == 0U) {
                        engine.report_protocol_mismatch(wire_ver, now_ms);
                    }
                    continue;
                }
                if (ir != wire::InspectResult::Ok) {
                    continue;
                }
                engine.observe_nearby_pod(pkt_pod, transport.current_channel(), now_ms);
                if (pkt_pod != engine.pod_id()) {
                    continue;
                }
                if (pt == wire::PacketType::StateSync) {
                    core::StateSnapshot snap{};
                    if (wire::decode_state_sync({rx_buf, n}, snap)) {
                        changed |= engine.apply_remote_sync(snap, now_ms);
                    }
                } else if (pt == wire::PacketType::Beacon) {
                    core::BeaconInfo b{};
                    if (wire::decode_beacon({rx_buf, n}, b)) {
                        engine.apply_remote_beacon(b, now_ms);
                    }
                } else if (pt == wire::PacketType::Hello) {
                    core::HelloInfo h{};
                    if (wire::decode_hello({rx_buf, n}, h)) {
                        engine.apply_remote_hello(h, now_ms);
                    }
                } else if (pt == wire::PacketType::SeatProfile) {
                    wire::SeatProfileWireMsg pm{};
                    if (wire::decode_seat_profile({rx_buf, n}, pm) && pm.sender_node_id != engine.node_id()) {
                        changed |= engine.apply_remote_seat_profile(pm.seat_index, pm.profile, pm.sender_is_host, now_ms);
                    }
                }
            }
        }
        engine.tick(now_ms);
        ui.update(now_ms);
        return changed;
    }

    bool step_tx(uint64_t now_ms) {
        if (ui.is_phone_setup_mode()) {
            return false;
        }
        bool sent_sync = false;
        if (engine.should_broadcast_sync(now_ms)) {
            uint8_t tx_buf[wire::kMaxWirePacketSize];
            const size_t tx_len = wire::encode_state_sync(engine.export_snapshot(now_ms), tx_buf);
            if (tx_len > 0 && transport.broadcast({tx_buf, tx_len})) {
                engine.mark_sync_broadcasted(now_ms);
                sent_sync = true;
            }
        }
        if (engine.should_broadcast_beacon(now_ms)) {
            uint8_t bbuf[wire::kMaxWirePacketSize];
            const size_t blen = wire::encode_beacon(engine.export_beacon(transport.current_channel(), now_ms), bbuf);
            if (blen > 0 && transport.broadcast({bbuf, blen})) {
                engine.mark_beacon_broadcasted(now_ms);
            }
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
                sent_sync = true;
            } else {
                break;
            }
        }
        if (!engine.is_host() && engine.consume_hello_request(now_ms)) {
            uint8_t hbuf[wire::kMaxWirePacketSize];
            const size_t hlen = wire::encode_hello(
                engine.export_hello(hal.capabilities().has_rotary_encoder ? 0x01 : 0x00), hbuf);
            if (hlen > 0) {
                transport.broadcast({hbuf, hlen});
            }
        }
        return sent_sync;
    }

    VirtualBoardHal hal;
    MemoryNvsStore nvs;
    InMemoryPeerTransport transport;
    core::GameEventLog event_log;
    core::CommanderEngine engine;
    ui::CommanderUi ui;
    lv_display_t* disp{nullptr};
    lv_indev_t* ptr_indev{nullptr};
    lv_indev_t* enc_indev{nullptr};
    std::vector<uint16_t> fb;
    std::vector<uint16_t> draw_buf1;
    std::vector<uint16_t> draw_buf2;

private:
    static void flush_cb(lv_display_t* d, const lv_area_t* area, uint8_t* px_map) {
        auto* self = static_cast<HeadlessDialNode*>(lv_display_get_user_data(d));
        if (self != nullptr) {
            const uint16_t w = self->hal.capabilities().screen_width;
            const uint16_t h = self->hal.capabilities().screen_height;
            const core::ScreenRotation rot = self->ui.screen_rotation();
            const uint16_t* src = reinterpret_cast<const uint16_t*>(px_map);
            const int32_t row_w = area->x2 - area->x1 + 1;
            if (rot == core::ScreenRotation::Rot0) {
                for (int32_t y = area->y1; y <= area->y2; ++y) {
                    std::memcpy(&self->fb[static_cast<size_t>(y) * w + static_cast<size_t>(area->x1)],
                                src, static_cast<size_t>(row_w) * sizeof(uint16_t));
                    src += row_w;
                }
            } else {
                for (int32_t y = area->y1; y <= area->y2; ++y) {
                    for (int32_t x = area->x1; x <= area->x2; ++x) {
                        int32_t px = 0, py = 0;
                        ui::map_logical_to_physical(rot, w, h, x, y, px, py);
                        self->fb[static_cast<size_t>(py) * w + static_cast<size_t>(px)] = *src++;
                    }
                }
            }
        }
        lv_display_flush_ready(d);
    }

    static void pointer_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
        auto* h = static_cast<VirtualBoardHal*>(lv_indev_get_user_data(indev));
        if (h != nullptr) {
            data->state = h->touch_pressed() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
            data->point.x = h->touch_x();
            data->point.y = h->touch_y();
        }
    }

    static void encoder_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
        auto* h = static_cast<VirtualBoardHal*>(lv_indev_get_user_data(indev));
        if (h != nullptr) {
            data->enc_diff = h->take_indev_encoder_diff();
            data->state = LV_INDEV_STATE_RELEASED;
        }
    }
};

class HeadlessPod {
public:
    explicit HeadlessPod(uint64_t start_ms = 10000ULL) : now_ms_(start_ms) {}

    HeadlessDialNode& add_node(uint8_t seat, uint16_t res, uint16_t pin,
                               bool is_host, bool has_encoder = true, bool has_psram = true,
                               uint32_t node_id = 0) {
        nodes_.push_back(std::make_unique<HeadlessDialNode>(
            bus_, seat, res, pin, is_host, has_encoder, has_psram, now_ms_, node_id));
        return *nodes_.back();
    }

    void replace_node(size_t idx, uint8_t seat, uint16_t res, uint16_t pin,
                      bool is_host, bool has_encoder = true, bool has_psram = true,
                      uint32_t node_id = 0, const MemoryNvsStore* seed_nvs = nullptr) {
        nodes_[idx].reset();
        nodes_[idx] = std::make_unique<HeadlessDialNode>(
            bus_, seat, res, pin, is_host, has_encoder, has_psram, now_ms_, node_id, seed_nvs);
    }

    void destroy_node(size_t idx) {
        nodes_[idx].reset();
    }

    HeadlessDialNode& node(size_t idx) { return *nodes_[idx]; }
    uint64_t now_ms() const { return now_ms_; }
    InMemoryMeshBus& bus() { return bus_; }

    std::function<void(uint64_t, bool)> on_tick;

    void advance_time_ms(uint32_t dt_ms) {
        uint32_t remaining = dt_ms;
        if (remaining == 0) {
            step_slice(0);
            return;
        }
        while (remaining > 0) {
            const uint32_t slice = (remaining > 20U) ? 20U : remaining;
            remaining -= slice;
            step_slice(slice);
        }
    }

    void polar_xy(const HeadlessDialNode& n, float r_of_radius_pct, float clock_deg,
                  int32_t& out_x, int32_t& out_y) const {
        const uint16_t dia = n.hal.capabilities().screen_width;
        const int32_t cx = static_cast<int32_t>(dia / 2);
        const int32_t cy = static_cast<int32_t>(dia / 2);
        const float r_px = (static_cast<float>(dia) * 0.5f) * (r_of_radius_pct / 100.0f);
        ui::polar_to_xy(cx, cy, r_px, clock_deg, out_x, out_y);
    }

    void inject_encoder(size_t idx, int16_t steps, uint32_t step_ms = 20) {
        nodes_[idx]->hal.push_encoder(steps);
        advance_time_ms(step_ms);
    }

    void tap_xy(size_t idx, int32_t x, int32_t y) {
        nodes_[idx]->hal.set_touch(true, x, y);
        advance_time_ms(40);
        nodes_[idx]->hal.set_touch(false, x, y);
        advance_time_ms(40);
    }

    void tap_polar(size_t idx, float r_of_radius_pct, float clock_deg) {
        int32_t x = 0, y = 0;
        polar_xy(*nodes_[idx], r_of_radius_pct, clock_deg, x, y);
        tap_xy(idx, x, y);
    }

    void long_press_polar(size_t idx, float r_of_radius_pct, float clock_deg, uint32_t hold_ms) {
        int32_t x = 0, y = 0;
        polar_xy(*nodes_[idx], r_of_radius_pct, clock_deg, x, y);
        nodes_[idx]->hal.set_touch(true, x, y);
        advance_time_ms(hold_ms);
        nodes_[idx]->hal.set_touch(false, x, y);
        advance_time_ms(40);
    }

    void scrub_arc(size_t idx, float r_of_radius_pct, float start_clock_deg,
                   float total_delta_deg, uint32_t substeps = 6) {
        int32_t x = 0, y = 0;
        polar_xy(*nodes_[idx], r_of_radius_pct, start_clock_deg, x, y);
        nodes_[idx]->hal.set_touch(true, x, y);
        advance_time_ms(20);
        for (uint32_t s = 1; s <= substeps; ++s) {
            const float deg = start_clock_deg + total_delta_deg * (static_cast<float>(s) / static_cast<float>(substeps));
            polar_xy(*nodes_[idx], r_of_radius_pct, deg, x, y);
            nodes_[idx]->hal.set_touch(true, x, y);
            advance_time_ms(20);
        }
        nodes_[idx]->hal.set_touch(false, x, y);
        advance_time_ms(40);
    }

private:
    void step_slice(uint32_t dt_ms) {
        now_ms_ += dt_ms;
        if (dt_ms > 0) {
            lv_tick_inc(dt_ms);
        }
        bool any_changed = false;
        for (auto& np : nodes_) {
            if (np) {
                any_changed |= np->step_rx_and_ui(now_ms_);
            }
        }
        for (auto& np : nodes_) {
            if (np) {
                any_changed |= np->step_tx(now_ms_);
            }
        }
        // Deliver immediate TX packets within the same virtual slice for crisp convergence
        for (auto& np : nodes_) {
            if (np) {
                any_changed |= np->step_rx_and_ui(now_ms_);
            }
        }
        if (on_tick) {
            on_tick(now_ms_, any_changed);
        }
        lv_timer_handler();
    }

    uint64_t now_ms_{10000ULL};
    InMemoryMeshBus bus_;
    std::vector<std::unique_ptr<HeadlessDialNode>> nodes_;
};

} // namespace test_harness
