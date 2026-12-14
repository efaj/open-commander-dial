#pragma once

#include "hal/peer_transport.hpp"

#include <cstdint>

namespace sim {

class UdpPeerTransport final : public hal::IPeerTransport {
public:
    explicit UdpPeerTransport(uint16_t udp_port = 44444);
    ~UdpPeerTransport() override;

    bool init();
    bool broadcast(std::span<const uint8_t> packet) override;
    size_t poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) override;
    uint8_t current_channel() const override { return 6; }

private:
    uint16_t port_{44444};
    int fd_{-1};
};

} // namespace sim
