#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace hal {

// Pure C++20 zero-heap 1S LiPo battery monitor:
// - 5-sample median + 1/8 EMA filter (designed for 0.5 Hz ADC sampling)
// - Board voltage divider scaling + NVS adc_trim_mv (-300..+300 mV)
// - Piecewise 1S LiPo discharge curve + 2% SoC hysteresis
// - Single-fire <=5% SoC low-battery checkpoint trigger (re-arms >=10%)
class BatteryMonitor {
public:
    static constexpr uint32_t kDefaultSampleIntervalMs = 2000U; // 0.5 Hz

    constexpr explicit BatteryMonitor(uint16_t divider_num = 5U, uint16_t divider_den = 2U)
        : divider_num_(divider_num > 0 ? divider_num : 5U),
          divider_den_(divider_den > 0 ? divider_den : 2U) {}

    void set_trim_mv(int16_t trim_mv) {
        const int16_t clamped = std::clamp<int16_t>(trim_mv, -300, 300);
        const int32_t diff = static_cast<int32_t>(clamped) - static_cast<int32_t>(trim_mv_);
        trim_mv_ = clamped;
        if (diff != 0 && has_ema_) {
            for (uint8_t i = 0; i < count_; ++i) {
                ring_[i] = clamp_mv(static_cast<int32_t>(ring_[i]) + diff);
            }
            raw_mv_ = clamp_mv(static_cast<int32_t>(raw_mv_) + diff);
            ema_mv_ = clamp_mv(static_cast<int32_t>(ema_mv_) + diff);
            apply_soc_with_hysteresis(mv_to_soc(ema_mv_));
        }
    }

    int16_t trim_mv() const { return trim_mv_; }

    uint8_t update_adc_mv(uint16_t adc_mv) {
        const uint32_t scaled =
            (static_cast<uint32_t>(adc_mv) * divider_num_ + (divider_den_ / 2U)) / divider_den_;
        return update_vbat_mv(static_cast<uint16_t>(std::min<uint32_t>(scaled, 6000U)));
    }

    uint8_t update_vbat_mv(uint16_t un_trimmed_vbat_mv) {
        const uint16_t adjusted = clamp_mv(static_cast<int32_t>(un_trimmed_vbat_mv) + trim_mv_);
        raw_mv_ = adjusted;

        ring_[head_] = adjusted;
        head_ = static_cast<uint8_t>((head_ + 1U) % 5U);
        if (count_ < 5U) {
            ++count_;
        }

        std::array<uint16_t, 5> tmp{};
        for (uint8_t i = 0; i < count_; ++i) {
            tmp[i] = ring_[i];
        }
        for (uint8_t i = 1; i < count_; ++i) {
            const uint16_t key = tmp[i];
            int j = static_cast<int>(i) - 1;
            while (j >= 0 && tmp[static_cast<size_t>(j)] > key) {
                tmp[static_cast<size_t>(j + 1)] = tmp[static_cast<size_t>(j)];
                --j;
            }
            tmp[static_cast<size_t>(j + 1)] = key;
        }
        const uint16_t median_mv = tmp[count_ / 2U];

        if (!has_ema_) {
            ema_mv_ = median_mv;
            has_ema_ = true;
        } else {
            ema_mv_ = static_cast<uint16_t>(
                (static_cast<uint32_t>(ema_mv_) * 7U + static_cast<uint32_t>(median_mv) + 4U) / 8U);
        }

        apply_soc_with_hysteresis(mv_to_soc(ema_mv_));
        return soc_pct_;
    }

    static constexpr uint8_t mv_to_soc(uint16_t mv) {
        if (mv >= 4200U) return 100U;
        if (mv >= 4050U) return static_cast<uint8_t>(85U + (mv - 4050U) * 15U / 150U);
        if (mv >= 3850U) return static_cast<uint8_t>(55U + (mv - 3850U) * 30U / 200U);
        if (mv >= 3700U) return static_cast<uint8_t>(22U + (mv - 3700U) * 33U / 150U);
        if (mv >= 3550U) return static_cast<uint8_t>(8U + (mv - 3550U) * 14U / 150U);
        if (mv >= 3450U) return static_cast<uint8_t>(3U + (mv - 3450U) * 5U / 100U);
        if (mv > 3350U) return static_cast<uint8_t>((mv - 3350U) * 3U / 100U);
        return 0U;
    }

    uint16_t raw_mv() const { return raw_mv_; }
    uint16_t filtered_mv() const { return ema_mv_; }
    uint8_t soc_percent() const { return has_soc_ ? soc_pct_ : 100U; }
    bool is_low_battery() const { return has_soc_ && (soc_pct_ <= 3U || ema_mv_ <= 3450U); }

    bool consume_low_battery_checkpoint_trigger() {
        const bool v = low_bat_ckpt_pending_;
        low_bat_ckpt_pending_ = false;
        return v;
    }

private:
    static constexpr uint16_t clamp_mv(int32_t v) {
        return static_cast<uint16_t>(std::clamp<int32_t>(v, 0, 6000));
    }

    void apply_soc_with_hysteresis(uint8_t candidate) {
        if (!has_soc_) {
            soc_pct_ = candidate;
            has_soc_ = true;
        } else if (candidate == 0U || candidate == 100U) {
            soc_pct_ = candidate;
        } else {
            const int32_t diff = static_cast<int32_t>(candidate) - static_cast<int32_t>(soc_pct_);
            if (diff >= 2 || diff <= -2) {
                soc_pct_ = candidate;
            }
        }

        if (soc_pct_ <= 5U) {
            if (low_bat_ckpt_armed_) {
                low_bat_ckpt_pending_ = true;
                low_bat_ckpt_armed_ = false;
            }
        } else if (soc_pct_ >= 10U) {
            low_bat_ckpt_armed_ = true;
        }
    }

    uint16_t divider_num_{5U};
    uint16_t divider_den_{2U};
    int16_t trim_mv_{0};

    std::array<uint16_t, 5> ring_{};
    uint8_t count_{0};
    uint8_t head_{0};
    uint16_t raw_mv_{0};
    uint16_t ema_mv_{0};
    bool has_ema_{false};
    bool has_soc_{false};
    uint8_t soc_pct_{100U};
    bool low_bat_ckpt_armed_{true};
    bool low_bat_ckpt_pending_{false};
};

} // namespace hal
