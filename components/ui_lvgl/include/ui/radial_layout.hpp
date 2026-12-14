#pragma once

#include "core/commander_types.hpp"
#include "lvgl.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {

inline constexpr float kPi = 3.14159265358979323846f;

enum class FontTier : uint8_t {
    Small = 0,   // <= 240px
    Medium = 1,  // 241..400px
    Large = 2    // >= 401px
};

struct UiTypography {
    FontTier tier;
    const lv_font_t* life_huge;
    const lv_font_t* life_compact;
    const lv_font_t* delta;
    const lv_font_t* arc_life;
    const lv_font_t* header;
    const lv_font_t* pill;
};

inline constexpr int32_t px_from_pct(uint16_t diameter, float pct) {
    return static_cast<int32_t>(std::lround((static_cast<float>(diameter) * pct) / 100.0f));
}

inline UiTypography select_typography(uint16_t diameter) {
    if (diameter <= 240) {
        return UiTypography{
            FontTier::Small,
            &lv_font_montserrat_48,
            &lv_font_montserrat_28,
            &lv_font_montserrat_14,
            &lv_font_montserrat_12,
            &lv_font_montserrat_12,
            &lv_font_montserrat_12
        };
    }
    if (diameter <= 400) {
        return UiTypography{
            FontTier::Medium,
            &lv_font_montserrat_48,
            &lv_font_montserrat_48,
            &lv_font_montserrat_20,
            &lv_font_montserrat_16,
            &lv_font_montserrat_14,
            &lv_font_montserrat_14
        };
    }
    return UiTypography{
        FontTier::Large,
        &lv_font_montserrat_48,
        &lv_font_montserrat_48,
        &lv_font_montserrat_24,
        &lv_font_montserrat_20,
        &lv_font_montserrat_16,
        &lv_font_montserrat_16
    };
}

// 0 deg = 12 o'clock (top), 90 deg = 3 o'clock, 180 deg = 6 o'clock, 270 deg = 9 o'clock
inline void polar_to_xy(int32_t cx, int32_t cy, float radius_px, float angle_deg,
                        int32_t& out_x, int32_t& out_y) {
    const float rad = angle_deg * (kPi / 180.0f);
    out_x = cx + static_cast<int32_t>(std::lround(radius_px * std::sin(rad)));
    out_y = cy - static_cast<int32_t>(std::lround(radius_px * std::cos(rad)));
}

// Returns angle in [0, 360) where 0 = 12 o'clock, clockwise positive
inline float xy_to_clock_deg(int32_t cx, int32_t cy, int32_t x, int32_t y) {
    const float dx = static_cast<float>(x - cx);
    const float dy = static_cast<float>(cy - y); // y increases downward
    float deg = std::atan2(dx, dy) * (180.0f / kPi);
    if (deg < 0.0f) {
        deg += 360.0f;
    }
    return deg;
}

inline float angle_diff_deg(float to_deg, float from_deg) {
    float d = to_deg - from_deg;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

// Curated 8-color high-contrast tabletop palette
inline uint32_t seat_color_hex(uint8_t seat) {
    return core::kSeatPaletteHex[seat % core::kMaxPaletteColors];
}

inline void map_touch_to_logical(core::ScreenRotation rot, uint16_t w, uint16_t h,
                                 int32_t raw_x, int32_t raw_y, int32_t& out_x, int32_t& out_y) {
    const int32_t rx = std::clamp<int32_t>(raw_x, 0, static_cast<int32_t>(w) - 1);
    const int32_t ry = std::clamp<int32_t>(raw_y, 0, static_cast<int32_t>(h) - 1);
    switch (rot) {
        case core::ScreenRotation::Rot90:
            out_x = ry;
            out_y = static_cast<int32_t>(w) - 1 - rx;
            break;
        case core::ScreenRotation::Rot180:
            out_x = static_cast<int32_t>(w) - 1 - rx;
            out_y = static_cast<int32_t>(h) - 1 - ry;
            break;
        case core::ScreenRotation::Rot270:
            out_x = static_cast<int32_t>(h) - 1 - ry;
            out_y = rx;
            break;
        case core::ScreenRotation::Rot0:
        default:
            out_x = rx;
            out_y = ry;
            break;
    }
}

inline void map_logical_to_physical(core::ScreenRotation rot, uint16_t w, uint16_t h,
                                    int32_t lx, int32_t ly, int32_t& out_px, int32_t& out_py) {
    switch (rot) {
        case core::ScreenRotation::Rot90:
            out_px = static_cast<int32_t>(w) - 1 - ly;
            out_py = lx;
            break;
        case core::ScreenRotation::Rot180:
            out_px = static_cast<int32_t>(w) - 1 - lx;
            out_py = static_cast<int32_t>(h) - 1 - ly;
            break;
        case core::ScreenRotation::Rot270:
            out_px = ly;
            out_py = static_cast<int32_t>(h) - 1 - lx;
            break;
        case core::ScreenRotation::Rot0:
        default:
            out_px = lx;
            out_py = ly;
            break;
    }
}

} // namespace ui
