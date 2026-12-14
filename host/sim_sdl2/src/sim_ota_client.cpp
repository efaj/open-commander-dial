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
} // namespace sim
