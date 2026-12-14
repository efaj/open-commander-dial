#pragma once

#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"

#include <cstdint>

namespace sim {

class SimOtaClient {
public:
    using ProgressCallback = void (*)(uint8_t pct, void* ctx);

    static bool check_manifest(const core::WifiOtaConfig& wifi_cfg,
                               const hal::BoardCapabilities& caps,
                               const char* cli_manifest_override,
                               core::OtaManifestResult& out_manifest,
                               core::OtaStatusSnapshot& out_status);

    static bool perform_ota(const core::OtaTargetEntry& target,
                            const hal::BoardCapabilities& caps,
                            ProgressCallback progress_cb,
                            void* progress_ctx,
                            core::OtaStatusSnapshot& out_status);
};

} // namespace sim
