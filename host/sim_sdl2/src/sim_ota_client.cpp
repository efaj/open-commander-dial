#include "sim_ota_client.hpp"
#include "open_dial_version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace sim {

namespace {

std::string strip_file_scheme(std::string_view raw) {
    if (raw.rfind("file://", 0) == 0) {
        return std::string(raw.substr(7));
    }
    return std::string(raw);
}

bool read_local_file(const std::string& path, std::string& out, size_t max_bytes) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return false;
    out.clear();
    char buf[4096];
    while (out.size() < max_bytes) {
        const size_t want = std::min(sizeof(buf), max_bytes - out.size());
        const size_t n = std::fread(buf, 1, want, f);
        if (n == 0) break;
        out.append(buf, n);
    }
    std::fclose(f);
    return !out.empty();
}

} // namespace

bool SimOtaClient::check_manifest(const core::WifiOtaConfig& wifi_cfg,
                                  const hal::BoardCapabilities& caps,
                                  const char* cli_manifest_override,
                                  core::OtaManifestResult& out_manifest,
                                  core::OtaStatusSnapshot& out_status) {
    out_manifest = core::OtaManifestResult{};
    out_status = core::OtaStatusSnapshot{};
    out_status.status = core::OtaCheckStatus::Checking;
    std::snprintf(out_status.current_version, sizeof(out_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);

    const char* raw_src = (cli_manifest_override && cli_manifest_override[0])
                              ? cli_manifest_override
                              : (wifi_cfg.manifest_url[0] ? wifi_cfg.manifest_url : OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL);

    if (std::string_view(raw_src).rfind("https://", 0) == 0 ||
        std::string_view(raw_src).rfind("http://", 0) == 0) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "Use --ota-manifest <local_path>");
        return false;
    }

    const std::string local_path = strip_file_scheme(raw_src);
    std::string json;
    if (!read_local_file(local_path, json, 8192U)) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "Manifest file unreadable");
        return false;
    }

    if (!core::parse_ota_manifest_for_board(json, caps.board_id ? caps.board_id : "", out_manifest)) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "Bad manifest JSON");
        return false;
    }

    return core::evaluate_ota_manifest(out_manifest, caps, OPEN_DIAL_VERSION_STRING, out_status);
}

bool SimOtaClient::perform_ota(const core::OtaTargetEntry& target,
                               const hal::BoardCapabilities& caps,
                               ProgressCallback progress_cb,
                               void* progress_ctx,
                               core::OtaStatusSnapshot& out_status) {
    out_status.status = core::OtaCheckStatus::Downloading;
    out_status.progress_pct = 0;
    std::snprintf(out_status.current_version, sizeof(out_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);

    const char* expect_board = caps.board_id ? caps.board_id : "";
    const char* expect_chip = caps.chip_name ? caps.chip_name : "";
    const char* expect_isa = caps.isa_name ? caps.isa_name : "";
    if (std::strcmp(target.board_id, expect_board) != 0 ||
        std::strcmp(target.chip, expect_chip) != 0 ||
        std::strcmp(target.isa, expect_isa) != 0) {
        out_status.status = core::OtaCheckStatus::BoardMismatch;
        std::snprintf(out_status.message, sizeof(out_status.message), "Board/ISA mismatch");
        return false;
    }

    const std::string bin_path = strip_file_scheme(target.url);
    FILE* f = std::fopen(bin_path.c_str(), "rb");
    if (f == nullptr) {
        out_status.status = core::OtaCheckStatus::Error;
        std::snprintf(out_status.message, sizeof(out_status.message), "OTA binary missing");
        return false;
    }

    core::Sha256 sha;
    uint8_t chunk[1024];
    uint32_t total_read = 0;
    uint8_t last_pct = 0;
    while (true) {
        const size_t n = std::fread(chunk, 1, sizeof(chunk), f);
        if (n == 0) break;
        sha.update(chunk, n);
        total_read += static_cast<uint32_t>(n);
        if (target.size > 0) {
            const uint8_t pct = static_cast<uint8_t>(std::min<uint32_t>(100U, (total_read * 100U) / target.size));
            if (pct != last_pct) {
                last_pct = pct;
                out_status.progress_pct = pct;
                if (progress_cb) progress_cb(pct, progress_ctx);
            }
        }
    }
    std::fclose(f);

    if (target.size > 0 && total_read != target.size) {
        out_status.status = core::OtaCheckStatus::ShaMismatch;
        std::snprintf(out_status.message, sizeof(out_status.message), "Size mismatch");
        return false;
    }

    out_status.status = core::OtaCheckStatus::Verifying;
    char actual_hex[65]{};
    sha.finalize_hex(actual_hex);
    if (std::strcmp(actual_hex, target.sha256) != 0) {
        out_status.status = core::OtaCheckStatus::ShaMismatch;
        std::snprintf(out_status.message, sizeof(out_status.message), "SHA-256 mismatch");
        return false;
    }

    out_status.status = core::OtaCheckStatus::InstalledPendingReboot;
    out_status.progress_pct = 100;
    std::snprintf(out_status.message, sizeof(out_status.message), "Staged (sim)");
    if (progress_cb && last_pct != 100) {
        progress_cb(100, progress_ctx);
    }
    return true;
}

} // namespace sim
