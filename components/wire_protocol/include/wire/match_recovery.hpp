#pragma once

#include "core/commander_engine.hpp"
#include "core/match_checkpoint.hpp"
#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"
#include "wire/packets.hpp"

#include <cstddef>
#include <cstdint>

namespace wire {

inline constexpr uint64_t kBootDiscoveryMs = 500ULL;

inline bool save_match_checkpoint_to_nvs(const core::CommanderEngine& engine,
                                         hal::INvsStore& nvs,
                                         uint64_t now_ms) {
    if (engine.game_epoch() == 0) {
        return false;
    }
    const core::StateSnapshot snap = engine.export_snapshot(now_ms);
    uint8_t state_pkt[kMaxWirePacketSize]{};
    const size_t state_len = encode_state_sync(snap, state_pkt);
    if (state_len == 0) {
        return false;
    }
    core::SeatProfile profiles[core::kMaxSeats]{};
    for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
        profiles[s] = engine.seat_profile(s);
    }
    uint8_t blob[core::kMatchCheckpointBlobSize]{};
    const size_t blob_len = core::encode_match_checkpoint_blob(
        engine.pod_id(), {state_pkt, state_len}, profiles, blob);
    if (blob_len == 0) {
        return false;
    }
    return nvs.save_match_checkpoint({blob, blob_len});
}

class MatchRecoveryController {
public:
    bool begin_boot_probe(core::CommanderEngine& engine,
                          hal::INvsStore* nvs,
                          bool intended_host,
                          uint64_t now_ms) {
        pending_valid_ = false;
        discovery_done_ = true;
        intended_host_ = intended_host;
        boot_ms_ = now_ms;
        pending_snap_ = core::StateSnapshot{};
        for (uint8_t s = 0; s < core::kMaxSeats; ++s) {
            pending_profiles_[s] = core::SeatProfile{};
        }

        if (nvs == nullptr) {
            return false;
        }
        uint8_t blob[core::kMatchCheckpointBlobSize]{};
        size_t blob_len = 0;
        if (!nvs->load_match_checkpoint(blob, blob_len)) {
            return false;
        }
        uint8_t state_pkt[kMaxWirePacketSize]{};
        size_t state_len = 0;
        if (!core::decode_match_checkpoint_blob(
                {blob, blob_len}, engine.pod_id(), state_pkt, state_len, pending_profiles_)) {
            return false;
        }
        if (!decode_state_sync({state_pkt, state_len}, pending_snap_) ||
            !core::is_checkpoint_non_trivial(pending_snap_)) {
            return false;
        }

        pending_valid_ = true;
        discovery_done_ = false;
        engine.enter_discovery_standby();
        return true;
    }

    void tick(core::CommanderEngine& engine,
              hal::INvsStore* nvs,
              hal::IBoardHal* hal,
              uint64_t now_ms) {
        if (!discovery_done_) {
            // Live pod responds during or right after discovery -> silently discard local checkpoint
            if (engine.game_epoch() >= 1) {
                pending_valid_ = false;
                discovery_done_ = true;
                engine.set_resume_prompt_pending(false);
            } else if ((now_ms - boot_ms_) >= kBootDiscoveryMs) {
                discovery_done_ = true;
                if (pending_valid_) {
                    engine.set_resume_prompt_pending(true);
                }
            }
        }

        bool accept = false;
        if (engine.consume_resume_decision(accept)) {
            if (accept && pending_valid_) {
                engine.restore_from_checkpoint(pending_snap_, pending_profiles_, now_ms);
                engine.promote_after_recovery(intended_host_, now_ms);
            } else {
                engine.decline_checkpoint_and_reset(intended_host_, now_ms);
            }
            pending_valid_ = false;
            engine.set_resume_prompt_pending(false);
        }

        // Only save NVS checkpoint on explicit discrete milestones (Pass Turn, KO, Pre-OTA/Reboot, <=5% low-bat)
        bool should_save = engine.consume_checkpoint_dirty();
        if (hal != nullptr && hal->consume_low_battery_checkpoint()) {
            should_save = true;
        }
        if (should_save && nvs != nullptr && !engine.is_resume_prompt_pending()) {
            (void)save_match_checkpoint_to_nvs(engine, *nvs, now_ms);
        }
    }

    bool has_pending_checkpoint() const { return pending_valid_; }
    const core::StateSnapshot& pending_snapshot() const { return pending_snap_; }

private:
    bool pending_valid_{false};
    bool discovery_done_{true};
    bool intended_host_{false};
    uint64_t boot_ms_{0};
    core::StateSnapshot pending_snap_{};
    core::SeatProfile pending_profiles_[core::kMaxSeats]{};
};

} // namespace wire
