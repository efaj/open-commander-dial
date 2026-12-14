#pragma once

#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"

#include <cstdint>
#include <functional>

namespace esp_net {

class EspNowTransport;

class GithubOtaManager {
public:
    using ProgressCallback = void (*)(uint8_t pct, void* ctx);

    const char* current_ota_state_string() const;

    bool check_manifest(const core::WifiOtaConfig& wifi_cfg,
                        const hal::BoardCapabilities& caps,
                        EspNowTransport& transport,
                        core::OtaManifestResult& out_manifest,
                        core::OtaStatusSnapshot& out_status);

    bool perform_ota(const core::WifiOtaConfig& wifi_cfg,
                     const core::OtaTargetEntry& target,
                     const hal::BoardCapabilities& caps,
                     EspNowTransport& transport,
                     ProgressCallback progress_cb,
                     void* progress_ctx,
                     core::OtaStatusSnapshot& out_status);
};

} // namespace esp_net
