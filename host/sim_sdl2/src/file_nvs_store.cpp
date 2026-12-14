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
} // namespace sim
