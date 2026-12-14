#pragma once

#include "core/commander_types.hpp"
#include "lvgl.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {

enum class VectorIconKind : uint8_t {
    None = 0,
    PoisonPhi = 1,
    MonarchCrown = 2,
    EnergyBolt = 3,
    DaySun = 4,
    NightMoon = 5
};

struct VectorIconSpec {
    VectorIconKind kind{VectorIconKind::None};
    uint32_t fg_hex{0xF8FAFCU};
    uint32_t bg_hex{0x090C12U};
};

struct RngArtSpec {
    core::RngKind kind{core::RngKind::None};
    uint8_t actor_seat{0};
    uint8_t display_val{0};
    uint8_t tumble_step{0};
    bool settled{true};
    uint32_t bg_hex{0x070A10U};
};

struct ThemeBgSpec {
    core::ThemeStyle style{core::ThemeStyle::OledBlack};
    bool ambient_turn_pulse{false};
    bool is_my_turn{false};
    bool is_proxy{false};
    uint8_t mana_mask{0};
    uint32_t accent_hex{0xF43F5EU};
    int16_t delta_val{0};
    uint8_t pulse_step{0};
};

inline lv_point_precise_t make_pt(float x, float y) {
    return lv_point_precise_t{
        static_cast<lv_value_precise_t>(std::lround(x)),
        static_cast<lv_value_precise_t>(std::lround(y))
    };
}

inline void draw_theme_bg_event_cb(lv_event_t* e) {
    lv_obj_t* obj = lv_event_get_target_obj(e);
    const auto* spec = static_cast<const ThemeBgSpec*>(lv_obj_get_user_data(obj));
    if (spec == nullptr) return;

    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t area{};
    lv_obj_get_coords(obj, &area);
    const int32_t w = lv_area_get_width(&area);
    const int32_t h = lv_area_get_height(&area);
    const int32_t dia = std::min(w, h);
    if (dia < 40) return;

    const float cx = static_cast<float>(area.x1) + static_cast<float>(w) * 0.5f;
    const float cy = static_cast<float>(area.y1) + static_cast<float>(h) * 0.5f;
    const float R = static_cast<float>(dia) * 0.5f;

    if (spec->style == core::ThemeStyle::ManaRadialGlow) {
        static constexpr uint32_t kManaCols[6] = {
            0xFDE68AU, // W
            0x38BDF8U, // U
            0xA855F7U, // B
            0xF43F5EU, // R
            0x22C55EU, // G
            0x94A3B8U  // C
        };
        uint32_t active_cols[6]{};
        uint8_t n_cols = 0;
        for (uint8_t b = 0; b < 6; ++b) {
            if ((spec->mana_mask & (1U << b)) != 0U) {
                active_cols[n_cols++] = kManaCols[b];
            }
        }
        if (n_cols == 0) {
            active_cols[n_cols++] = spec->accent_hex;
        }
        const uint16_t seg_span = static_cast<uint16_t>(360U / n_cols);
        for (uint8_t k = 0; k < n_cols; ++k) {
            const uint16_t sa = static_cast<uint16_t>(k * seg_span);
            const uint16_t ea = (k + 1 == n_cols) ? 360U : static_cast<uint16_t>((k + 1) * seg_span);
            lv_draw_arc_dsc_t glow;
            lv_draw_arc_dsc_init(&glow);
            glow.color = lv_color_hex(active_cols[k]);
            glow.width = std::max<int32_t>(10, static_cast<int32_t>(std::lround(R * 0.24f)));
            glow.start_angle = sa;
            glow.end_angle = ea;
            glow.center.x = static_cast<int32_t>(std::lround(cx));
            glow.center.y = static_cast<int32_t>(std::lround(cy));
            glow.radius = static_cast<uint16_t>(std::lround(R * 0.62f));
            glow.opa = 34;
            lv_draw_arc(layer, &glow);
        }
    } else if (spec->style == core::ThemeStyle::ChronoTickRing) {
        const float r_in = R * 0.61f;
        const float r_out = R * 0.67f;
        const int active_ticks = (spec->delta_val == 0)
                                     ? 0
                                     : std::min(18, std::abs(static_cast<int>(spec->delta_val)));
        const uint32_t active_col = (spec->delta_val > 0) ? 0x22C55EU : 0xEF4444U;
        for (int i = 0; i < 36; ++i) {
            const float rad = (static_cast<float>(i) * 10.0f - 90.0f) * (3.14159265f / 180.0f);
            bool lit = false;
            if (active_ticks > 0) {
                if (spec->delta_val > 0 && i > 0 && i <= active_ticks) lit = true;
                if (spec->delta_val < 0 && i >= (36 - active_ticks)) lit = true;
            }
            lv_draw_line_dsc_t tk;
            lv_draw_line_dsc_init(&tk);
            tk.color = lv_color_hex(lit ? active_col : 0x283548U);
            tk.width = lit ? std::max<int32_t>(2, dia / 130) : 1;
            tk.round_start = 1;
            tk.round_end = 1;
            tk.p1 = make_pt(cx + r_in * std::cos(rad), cy + r_in * std::sin(rad));
            tk.p2 = make_pt(cx + r_out * std::cos(rad), cy + r_out * std::sin(rad));
            lv_draw_line(layer, &tk);
        }
    }

    if (spec->ambient_turn_pulse && spec->is_my_turn && !spec->is_proxy) {
        const uint8_t step = static_cast<uint8_t>(spec->pulse_step & 0x0FU);
        const uint8_t tri = (step <= 8U) ? step : static_cast<uint8_t>(16U - step);
        lv_draw_arc_dsc_t pulse;
        lv_draw_arc_dsc_init(&pulse);
        pulse.color = lv_color_hex(0xFACC15U);
        pulse.width = std::max<int32_t>(3, dia / 90);
        pulse.start_angle = 0;
        pulse.end_angle = 360;
        pulse.center.x = static_cast<int32_t>(std::lround(cx));
        pulse.center.y = static_cast<int32_t>(std::lround(cy));
        pulse.radius = static_cast<uint16_t>(std::lround(R * 0.72f));
        pulse.opa = static_cast<lv_opa_t>(28U + tri * 14U);
        lv_draw_arc(layer, &pulse);
    }
}

} // namespace ui
