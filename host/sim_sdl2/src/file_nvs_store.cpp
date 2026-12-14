#include "file_nvs_store.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace sim {

namespace {
constexpr uint32_t kSimNvsMagic = 0x534E5653U; // 'SNVS'
} // namespace

FileNvsStore::FileNvsStore(uint8_t seat) {
    std::snprintf(path_, sizeof(path_), "/tmp/open_commander_seat%u.sim_nvs", seat);
}

FileNvsStore::FileNvsStore(const char* explicit_path) {
    if (explicit_path != nullptr && explicit_path[0] != '\0') {
        std::snprintf(path_, sizeof(path_), "%s", explicit_path);
    } else {
        in_memory_ = true;
    }
}

FileNvsStore FileNvsStore::in_memory() {
    FileNvsStore st;
    st.in_memory_ = true;
    return st;
}

void FileNvsStore::load_from_disk() {
    if (in_memory_ || path_[0] == '\0') {
        return;
    }
    FILE* f = std::fopen(path_, "rb");
    if (f == nullptr) {
        return;
    }
    uint8_t hdr[10]{};
    const size_t n = std::fread(hdr, 1, sizeof(hdr), f);
    if (n == sizeof(hdr)) {
        const uint32_t magic = static_cast<uint32_t>(hdr[0]) |
                               (static_cast<uint32_t>(hdr[1]) << 8) |
                               (static_cast<uint32_t>(hdr[2]) << 16) |
                               (static_cast<uint32_t>(hdr[3]) << 24);
        if (magic == kSimNvsMagic) {
            has_pin_ = (hdr[4] != 0);
            pin_ = static_cast<uint16_t>(hdr[6] | (static_cast<uint16_t>(hdr[7]) << 8)) % 10000U;
            const uint16_t blen = static_cast<uint16_t>(hdr[8] | (static_cast<uint16_t>(hdr[9]) << 8));
            if (blen <= 2048U) {
                owner_blob_.resize(blen);
                if (blen > 0 && std::fread(owner_blob_.data(), 1, blen, f) != blen) {
                    owner_blob_.clear();
                }
            }
            uint8_t wlen_le[2]{};
            if (std::fread(wlen_le, 1, sizeof(wlen_le), f) == sizeof(wlen_le)) {
                const uint16_t wlen = static_cast<uint16_t>(wlen_le[0] | (static_cast<uint16_t>(wlen_le[1]) << 8));
                if (wlen <= 2048U) {
                    wifi_blob_.resize(wlen);
                    if (wlen > 0 && std::fread(wifi_blob_.data(), 1, wlen, f) != wlen) {
                        wifi_blob_.clear();
                    }
                }
            }
            std::fclose(f);
            return;
        }
    }
    // Legacy ASCII PIN fallback
    std::rewind(f);
    unsigned int val = 0;
    if (std::fscanf(f, "%u", &val) == 1 && val <= 9999U) {
        has_pin_ = true;
        pin_ = static_cast<uint16_t>(val);
    }
    std::fclose(f);
}

bool FileNvsStore::flush_to_disk() const {
    if (in_memory_ || path_[0] == '\0') {
        return true;
    }
    FILE* f = std::fopen(path_, "wb");
    if (f == nullptr) {
        return false;
    }
    const uint16_t blen = static_cast<uint16_t>(std::min<size_t>(owner_blob_.size(), 2048U));
    const uint16_t wlen = static_cast<uint16_t>(std::min<size_t>(wifi_blob_.size(), 2048U));
    const uint8_t hdr[10] = {
        static_cast<uint8_t>(kSimNvsMagic & 0xFFU),
        static_cast<uint8_t>((kSimNvsMagic >> 8) & 0xFFU),
        static_cast<uint8_t>((kSimNvsMagic >> 16) & 0xFFU),
        static_cast<uint8_t>((kSimNvsMagic >> 24) & 0xFFU),
        static_cast<uint8_t>(has_pin_ ? 1U : 0U),
        0U,
        static_cast<uint8_t>(pin_ & 0xFFU),
        static_cast<uint8_t>((pin_ >> 8) & 0xFFU),
        static_cast<uint8_t>(blen & 0xFFU),
        static_cast<uint8_t>((blen >> 8) & 0xFFU)
    };
    bool ok = (std::fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr));
    if (ok && blen > 0) {
        ok = (std::fwrite(owner_blob_.data(), 1, blen, f) == blen);
    }
    const uint8_t wlen_le[2] = {
        static_cast<uint8_t>(wlen & 0xFFU),
        static_cast<uint8_t>((wlen >> 8) & 0xFFU)
    };
    if (ok) {
        ok = (std::fwrite(wlen_le, 1, sizeof(wlen_le), f) == sizeof(wlen_le));
    }
    if (ok && wlen > 0) {
        ok = (std::fwrite(wifi_blob_.data(), 1, wlen, f) == wlen);
    }
    std::fclose(f);
    return ok;
}

bool FileNvsStore::load_pod_pin(uint16_t& out_pin) {
    load_from_disk();
    if (!has_pin_) {
        return false;
    }
    out_pin = pin_;
    return true;
}

bool FileNvsStore::save_pod_pin(uint16_t pin) {
    load_from_disk();
    has_pin_ = true;
    pin_ = static_cast<uint16_t>(pin % 10000U);
    return flush_to_disk();
}

bool FileNvsStore::load_owner_blob(std::span<uint8_t> out_buf, size_t& out_len) {
    out_len = 0;
    load_from_disk();
    if (owner_blob_.empty() || out_buf.size() < owner_blob_.size()) {
        return false;
    }
    std::memcpy(out_buf.data(), owner_blob_.data(), owner_blob_.size());
    out_len = owner_blob_.size();
    return true;
}

bool FileNvsStore::save_owner_blob(std::span<const uint8_t> blob) {
    if (blob.size() > 2048U) {
        return false;
    }
    load_from_disk();
    owner_blob_.assign(blob.begin(), blob.end());
    return flush_to_disk();
}

bool FileNvsStore::load_wifi_blob(std::span<uint8_t> out_buf, size_t& out_len) {
    out_len = 0;
    load_from_disk();
    if (wifi_blob_.empty() || out_buf.size() < wifi_blob_.size()) {
        return false;
    }
    std::memcpy(out_buf.data(), wifi_blob_.data(), wifi_blob_.size());
    out_len = wifi_blob_.size();
    return true;
}

bool FileNvsStore::save_wifi_blob(std::span<const uint8_t> blob) {
    if (blob.size() > 2048U) {
        return false;
    }
    load_from_disk();
    wifi_blob_.assign(blob.begin(), blob.end());
    return flush_to_disk();
}

bool FileNvsStore::load_match_checkpoint(std::span<uint8_t> out_buf, size_t& out_len) {
    out_len = 0;
    if (out_buf.empty()) {
        return false;
    }
    if (!in_memory_ && path_[0] != '\0') {
        char ckpt_path[272]{};
        std::snprintf(ckpt_path, sizeof(ckpt_path), "%s.ckpt", path_);
        FILE* f = std::fopen(ckpt_path, "rb");
        if (f == nullptr) {
            return false;
        }
        ckpt_blob_.resize(out_buf.size());
        const size_t n = std::fread(ckpt_blob_.data(), 1, out_buf.size(), f);
        std::fclose(f);
        if (n == 0) {
            ckpt_blob_.clear();
            return false;
        }
        ckpt_blob_.resize(n);
    }
    if (ckpt_blob_.empty() || out_buf.size() < ckpt_blob_.size()) {
        return false;
    }
    std::memcpy(out_buf.data(), ckpt_blob_.data(), ckpt_blob_.size());
    out_len = ckpt_blob_.size();
    return true;
}

bool FileNvsStore::save_match_checkpoint(std::span<const uint8_t> blob) {
    if (blob.empty() || blob.size() > 2048U) {
        return false;
    }
    ckpt_blob_.assign(blob.begin(), blob.end());
    ++ckpt_write_count_;
    if (!in_memory_ && path_[0] != '\0') {
        char ckpt_path[272]{};
        std::snprintf(ckpt_path, sizeof(ckpt_path), "%s.ckpt", path_);
        FILE* f = std::fopen(ckpt_path, "wb");
        if (f == nullptr) {
            return false;
        }
        const bool ok = (std::fwrite(ckpt_blob_.data(), 1, ckpt_blob_.size(), f) == ckpt_blob_.size());
        std::fclose(f);
        return ok;
    }
    return true;
}

bool FileNvsStore::clear_match_checkpoint() {
    ckpt_blob_.clear();
    ++ckpt_clear_count_;
    if (!in_memory_ && path_[0] != '\0') {
        char ckpt_path[272]{};
        std::snprintf(ckpt_path, sizeof(ckpt_path), "%s.ckpt", path_);
        (void)std::remove(ckpt_path);
    }
    return true;
}

} // namespace sim
