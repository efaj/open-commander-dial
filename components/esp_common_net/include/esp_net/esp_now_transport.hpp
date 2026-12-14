#pragma once

#include "hal/peer_transport.hpp"
#include "wire/packets.hpp"

#include <atomic>
#include <cstdint>

namespace esp_net {

enum class WifiModeKind : uint8_t {
    OfflineSoftApCh6 = 0,
    LanStationScan = 1
};

class EspNowTransport final : public hal::IPeerTransport {
public:
    static constexpr size_t kRxQueueDepth = 32;

    bool init(WifiModeKind mode, const char* ssid = nullptr, const char* password = nullptr,
              uint8_t softap_channel = 6);
    bool broadcast(std::span<const uint8_t> packet) override;
    size_t poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) override;
    uint8_t current_channel() const override { return channel_; }

    // Peer channel sweep (1..13) when scanning for Host BeaconPacket in LAN_STA_MODE
    bool hop_channel(uint8_t channel);
    bool lock_channel(uint8_t channel);
    bool reconfigure_offline_channel(uint8_t channel);
    bool connect_sta_for_ota(const char* ssid, const char* password, uint32_t timeout_ms);
    bool is_channel_locked() const { return channel_locked_; }
    void get_local_ip_str(char* out, size_t max_len) const;
    bool consume_ip_changed();

private:
    WifiModeKind mode_{WifiModeKind::OfflineSoftApCh6};
    uint8_t channel_{6};
    bool channel_locked_{false};
    bool initialized_{false};
    void* ap_netif_{nullptr};
    void* sta_netif_{nullptr};
    char local_ip_[16]{"192.168.4.1"};
    std::atomic<bool> ip_changed_{false};
};

} // namespace esp_net
