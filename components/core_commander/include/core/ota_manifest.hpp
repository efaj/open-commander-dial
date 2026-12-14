#pragma once

#include "hal/board_hal.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace core {

inline constexpr size_t kWifiOtaBlobSize = 298;

struct WifiOtaConfig {
    char ssid[33]{};
    char password[65]{};
    char manifest_url[192]{};
};

size_t encode_wifi_ota_blob(const WifiOtaConfig& cfg, std::span<uint8_t> out_buf);
bool decode_wifi_ota_blob(std::span<const uint8_t> blob, WifiOtaConfig& out_cfg);

struct OtaTargetEntry {
    char board_id[32]{};
    char chip[16]{};
    char isa[16]{};
    char url[192]{};
    uint32_t size{0};
    char sha256[65]{};
};

struct OtaManifestResult {
    char version[24]{};
    char published_at[32]{};
    bool target_found{false};
    OtaTargetEntry target{};
};

enum class OtaCheckStatus : uint8_t {
    Idle = 0,
    Checking = 1,
    UpToDate = 2,
    UpdateAvailable = 3,
    Downloading = 4,
    Verifying = 5,
    InstalledPendingReboot = 6,
    BoardMismatch = 7,
    ShaMismatch = 8,
    Error = 9
};

struct OtaStatusSnapshot {
    OtaCheckStatus status{OtaCheckStatus::Idle};
    uint8_t progress_pct{0};
    char current_version[24]{};
    char remote_version[24]{};
    char message[48]{};
    OtaTargetEntry pending_target{};
};

// Zero-malloc stack JSON parser locating `targets[<board_id>]` inside GitHub Pages ota/manifest.json.
bool parse_ota_manifest_for_board(std::string_view json, std::string_view board_id, OtaManifestResult& out);

// Validates chip, ISA, SHA-256 format, size, and SemVer upgrade against running firmware.
bool evaluate_ota_manifest(const OtaManifestResult& manifest,
                           const hal::BoardCapabilities& caps,
                           std::string_view current_ver,
                           OtaStatusSnapshot& out_status);

// Stack-only streaming SHA-256 implementation (zero heap allocation).
class Sha256 {
public:
    Sha256() { reset(); }
    void reset();
    void update(const uint8_t* data, size_t len);
    void finalize(uint8_t out_digest[32]);
    void finalize_hex(char out_hex[65]);

private:
    void transform(const uint8_t block[64]);

    uint32_t state_[8]{};
    uint64_t bit_len_{0};
    uint8_t buf_[64]{};
    size_t buf_len_{0};
};

} // namespace core
