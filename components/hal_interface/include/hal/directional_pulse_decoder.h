#pragma once

#include <cstdint>

namespace hal {

// Pure C++20 directional pulse rotary decoder (IRAM / ISR safe, zero heap).
// Enforces a per-line contact-bounce deadband (2500 us) and an opposite-line
// spring-rebound guard (8000 us) so mechanical chatter never produces ghost steps.
class DirectionalPulseDecoder {
public:
    static constexpr uint64_t kDefaultBounceDeadbandUs = 2500ULL;
    static constexpr uint64_t kDefaultOppositeReboundUs = 8000ULL;

    constexpr explicit DirectionalPulseDecoder(uint64_t bounce_deadband_us = kDefaultBounceDeadbandUs,
                                               uint64_t opposite_rebound_us = kDefaultOppositeReboundUs)
        : bounce_deadband_us_(bounce_deadband_us),
          opposite_rebound_us_(opposite_rebound_us) {}

    int8_t on_cw_edge(uint64_t now_us) { return handle_edge(+1, now_us); }
    int8_t on_ccw_edge(uint64_t now_us) { return handle_edge(-1, now_us); }

    int32_t take_pending_delta() {
        const int32_t d = pending_delta_;
        pending_delta_ = 0;
        return d;
    }

    uint32_t accepted_steps() const { return cw_steps_ + ccw_steps_; }
    uint32_t cw_steps() const { return cw_steps_; }
    uint32_t ccw_steps() const { return ccw_steps_; }
    uint32_t rejected_glitches() const { return rejected_glitches_; }

    void reset_counters() {
        pending_delta_ = 0;
        cw_steps_ = 0;
        ccw_steps_ = 0;
        rejected_glitches_ = 0;
        has_cw_edge_ = false;
        has_ccw_edge_ = false;
        has_valid_ = false;
        pending_opp_ = false;
        last_cw_us_ = 0;
        last_ccw_us_ = 0;
        last_valid_us_ = 0;
        pending_opp_us_ = 0;
        last_valid_dir_ = 0;
        pending_opp_dir_ = 0;
    }

private:
    int8_t handle_edge(int8_t dir, uint64_t now_us) {
        bool& has_same = (dir > 0) ? has_cw_edge_ : has_ccw_edge_;
        uint64_t& last_same_us = (dir > 0) ? last_cw_us_ : last_ccw_us_;

        // 1. Per-line contact-bounce deadband
        if (has_same && (now_us - last_same_us) < bounce_deadband_us_) {
            ++rejected_glitches_;
            return 0;
        }
        has_same = true;
        last_same_us = now_us;

        // 2. Opposite-line spring-rebound guard after a valid step
        if (has_valid_ && last_valid_dir_ != dir) {
            const uint64_t since_valid = now_us - last_valid_us_;
            if (since_valid < opposite_rebound_us_) {
                if (!pending_opp_ || pending_opp_dir_ != dir ||
                    (now_us - pending_opp_us_) < bounce_deadband_us_) {
                    pending_opp_ = true;
                    pending_opp_dir_ = dir;
                    pending_opp_us_ = now_us;
                    ++rejected_glitches_;
                    return 0;
                }
                // Sustained second opposite pulse after deadband confirms real reversal
            }
        }

        // 3. Accept valid detent step
        pending_opp_ = false;
        has_valid_ = true;
        last_valid_dir_ = dir;
        last_valid_us_ = now_us;
        if (dir > 0) {
            ++cw_steps_;
            ++pending_delta_;
            return 1;
        }
        ++ccw_steps_;
        --pending_delta_;
        return -1;
    }

    uint64_t bounce_deadband_us_{kDefaultBounceDeadbandUs};
    uint64_t opposite_rebound_us_{kDefaultOppositeReboundUs};
    int32_t pending_delta_{0};
    uint32_t cw_steps_{0};
    uint32_t ccw_steps_{0};
    uint32_t rejected_glitches_{0};

    uint64_t last_cw_us_{0};
    uint64_t last_ccw_us_{0};
    uint64_t last_valid_us_{0};
    uint64_t pending_opp_us_{0};
    int8_t last_valid_dir_{0};
    int8_t pending_opp_dir_{0};
    bool has_cw_edge_{false};
    bool has_ccw_edge_{false};
    bool has_valid_{false};
    bool pending_opp_{false};
};

} // namespace hal
