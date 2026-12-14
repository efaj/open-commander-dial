#pragma once

#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace web {

inline constexpr size_t kMaxWsLogJsonSize = 128;

// Formats full pod state into caller's static char buffer using snprintf (zero heap).
// Returns number of bytes written (excluding null terminator), or 0 if buffer too small.
size_t format_state_json(const core::CommanderEngine& engine, uint64_t now_ms, std::span<char> out_buf);

// Formats a single incremental GameLogEntry WS frame (must fit in <= 128 B static buffer).
size_t format_log_entry_ws_json(uint16_t epoch, const core::GameLogEntry& entry, std::span<char> out_buf);

// Formats a bounded page of GameLogEntry items into caller's static 4 KB buffer.
size_t format_log_page_json(uint16_t epoch, const core::GameEventLog* log,
                            uint32_t since_id, uint32_t limit, std::span<char> out_buf);

// Formats /api/device-info ISA/chip/board/version/rollback metadata for OTA safety verification.
size_t format_device_info_json(const hal::BoardCapabilities& caps, uint16_t pod_id, std::span<char> out_buf,
                               const char* ota_state = "valid");

// Formats and parses Wi-Fi STA + OTA manifest settings (never returns plaintext password on GET).
size_t format_wifi_ota_json(const core::WifiOtaConfig& cfg, std::span<char> out_buf);
bool apply_wifi_ota_json(core::WifiOtaConfig& io_cfg, std::string_view json);

// Formats /api/ota/status JSON for phone Web UI progress/prompts.
size_t format_ota_status_json(const core::OtaStatusSnapshot& st, std::span<char> out_buf);

// Formats and parses DeviceOwnerConfig JSON for /api/owner (zero heap).
size_t format_owner_config_json(const core::DeviceOwnerConfig& cfg, std::span<char> out_buf);
bool apply_owner_config_json(core::DeviceOwnerConfig& io_cfg, std::string_view json);

// Formats live hardware diagnostics snapshot for GET /api/diag (zero heap).
size_t format_diag_json(const hal::BoardDiagSnapshot& d, uint8_t wifi_channel, uint8_t wifi_mode,
                        std::span<char> out_buf);

// Zero-malloc stack token parser applying smartphone target-value intents under Host authority.
bool apply_phone_intent_json(core::CommanderEngine& engine, std::string_view json, uint64_t now_ms);

} // namespace web
