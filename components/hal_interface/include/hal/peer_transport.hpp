#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace hal {

class IPeerTransport {
public:
    virtual ~IPeerTransport() = default;
    virtual bool broadcast(std::span<const uint8_t> packet) = 0;
    virtual size_t poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) = 0;
    virtual uint8_t current_channel() const = 0;
};

} // namespace hal
