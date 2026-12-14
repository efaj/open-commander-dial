#pragma once

#include "hal/nvs_store.hpp"

#include <cstdint>
#include <vector>

namespace sim {

class FileNvsStore final : public hal::INvsStore {
public:
    explicit FileNvsStore(uint8_t seat);
    explicit FileNvsStore(const char* explicit_path);
    static FileNvsStore in_memory();

    bool load_pod_pin(uint16_t& out_pin) override;
    bool save_pod_pin(uint16_t pin) override;
    bool load_owner_blob(std::span<uint8_t> out_buf, size_t& out_len) override;
    bool save_owner_blob(std::span<const uint8_t> blob) override;
    bool load_wifi_blob(std::span<uint8_t> out_buf, size_t& out_len) override;
    bool save_wifi_blob(std::span<const uint8_t> blob) override;
    bool load_match_checkpoint(std::span<uint8_t> out_buf, size_t& out_len) override;
    bool save_match_checkpoint(std::span<const uint8_t> blob) override;
    bool clear_match_checkpoint() override;

    size_t checkpoint_write_count() const { return ckpt_write_count_; }
    size_t checkpoint_clear_count() const { return ckpt_clear_count_; }

private:
    FileNvsStore() = default;
    void load_from_disk();
    bool flush_to_disk() const;

    bool in_memory_{false};
    bool has_pin_{false};
    uint16_t pin_{0};
    std::vector<uint8_t> owner_blob_;
    std::vector<uint8_t> wifi_blob_;
    std::vector<uint8_t> ckpt_blob_;
    size_t ckpt_write_count_{0};
    size_t ckpt_clear_count_{0};
    char path_[256]{};
};

} // namespace sim
