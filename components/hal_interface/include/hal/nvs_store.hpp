#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace hal {

class INvsStore {
public:
    virtual ~INvsStore() = default;
    virtual bool load_pod_pin(uint16_t& out_pin) = 0;
    virtual bool save_pod_pin(uint16_t pin) = 0;
    virtual bool load_owner_blob(std::span<uint8_t> out_buf, size_t& out_len) = 0;
    virtual bool save_owner_blob(std::span<const uint8_t> blob) = 0;
    virtual bool load_wifi_blob(std::span<uint8_t> out_buf, size_t& out_len) {
        out_len = 0;
        (void)out_buf;
        return false;
    }
    virtual bool save_wifi_blob(std::span<const uint8_t> blob) {
        (void)blob;
        return false;
    }
    virtual bool load_match_checkpoint(std::span<uint8_t> out_buf, size_t& out_len) {
        out_len = 0;
        (void)out_buf;
        return false;
    }
    virtual bool save_match_checkpoint(std::span<const uint8_t> blob) {
        (void)blob;
        return false;
    }
    virtual bool clear_match_checkpoint() {
        return false;
    }
};

} // namespace hal
