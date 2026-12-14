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

inline void draw_icon_poison_or_energy(lv_layer_t* layer, VectorIconKind kind, int32_t sz,
                                       float cx, float cy, float r, lv_color_t fg) {
    if (kind == VectorIconKind::PoisonPhi) {
        const int32_t stroke = std::max<int32_t>(2, sz / 7);
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = fg;
        arc.width = stroke;
        arc.start_angle = 0;
        arc.end_angle = 360;
        arc.center.x = static_cast<int32_t>(std::lround(cx));
        arc.center.y = static_cast<int32_t>(std::lround(cy));
        arc.radius = static_cast<uint16_t>(std::max<int32_t>(3, static_cast<int32_t>(std::lround(r * 0.72f))));
        arc.opa = LV_OPA_COVER;
        lv_draw_arc(layer, &arc);

        lv_draw_line_dsc_t ln;
        lv_draw_line_dsc_init(&ln);
        ln.color = fg;
        ln.width = stroke;
        ln.round_start = 1;
        ln.round_end = 1;
        ln.p1 = make_pt(cx, cy - r * 0.96f);
        ln.p2 = make_pt(cx, cy + r * 0.96f);
        lv_draw_line(layer, &ln);
        return;
    }

    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.bg_color = fg;
    tri.bg_opa = LV_OPA_COVER;

    tri.p[0] = make_pt(cx + r * 0.30f, cy - r * 0.95f);
    tri.p[1] = make_pt(cx - r * 0.60f, cy + r * 0.08f);
    tri.p[2] = make_pt(cx + r * 0.12f, cy + r * 0.08f);
    lv_draw_triangle(layer, &tri);

    tri.p[0] = make_pt(cx - r * 0.12f, cy - r * 0.08f);
    tri.p[1] = make_pt(cx + r * 0.60f, cy - r * 0.08f);
    tri.p[2] = make_pt(cx - r * 0.30f, cy + r * 0.95f);
    lv_draw_triangle(layer, &tri);
}

inline void draw_icon_crown(lv_layer_t* layer, const lv_area_t& area, int32_t w, int32_t h, lv_color_t fg) {
    const float x0 = static_cast<float>(area.x1);
    const float y0 = static_cast<float>(area.y1);
    const float wf = static_cast<float>(std::max<int32_t>(1, w - 1));
    const float hf = static_cast<float>(std::max<int32_t>(1, h - 1));

    // Detached base headband (y = 82..100%, x = 14..86%) with a >= 1-2px dark gap above it
    const int32_t hb_h = std::max<int32_t>(2, static_cast<int32_t>(std::lround(static_cast<float>(h) * 0.18f)));
    const int32_t hb_y2 = area.y2;
    const int32_t hb_y1 = std::max<int32_t>(area.y1 + 2, hb_y2 - hb_h + 1);
    const int32_t gap_px = (h >= 14) ? 3 : 2;  // 3 inclusive units = 2 clear dark pixel rows
    const float upper_bot_y = std::min(y0 + hf * 0.70f, static_cast<float>(hb_y1 - gap_px));

    const float left_tip_x = x0 + wf * 0.05f;
    const float right_tip_x = x0 + wf * 0.95f;
    const float outer_tip_y = y0 + hf * 0.22f;
    const float center_tip_x = x0 + wf * 0.50f;
    const float center_tip_y = y0 + hf * 0.18f;
    const float valley_y = y0 + hf * 0.54f;
    const float left_val_x = x0 + wf * 0.31f;
    const float right_val_x = x0 + wf * 0.69f;
    const float base_l_x = x0 + wf * 0.16f;
    const float base_r_x = x0 + wf * 0.84f;

    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.bg_color = fg;
    tri.bg_opa = LV_OPA_COVER;

    // Left outward-flaring prong (\)
    tri.p[0] = make_pt(base_l_x, upper_bot_y);
    tri.p[1] = make_pt(left_tip_x, outer_tip_y);
    tri.p[2] = make_pt(left_val_x, valley_y);
    lv_draw_triangle(layer, &tri);

    // Lower trapezoid bridging valleys to flat upper base
    tri.p[0] = make_pt(base_l_x, upper_bot_y);
    tri.p[1] = make_pt(left_val_x, valley_y);
    tri.p[2] = make_pt(right_val_x, valley_y);
    lv_draw_triangle(layer, &tri);

    tri.p[0] = make_pt(base_l_x, upper_bot_y);
    tri.p[1] = make_pt(right_val_x, valley_y);
    tri.p[2] = make_pt(base_r_x, upper_bot_y);
    lv_draw_triangle(layer, &tri);

    // Center spire (|)
    tri.p[0] = make_pt(left_val_x, valley_y);
    tri.p[1] = make_pt(center_tip_x, center_tip_y);
    tri.p[2] = make_pt(right_val_x, valley_y);
    lv_draw_triangle(layer, &tri);

    // Right outward-flaring prong (/)
    tri.p[0] = make_pt(right_val_x, valley_y);
    tri.p[1] = make_pt(right_tip_x, outer_tip_y);
    tri.p[2] = make_pt(base_r_x, upper_bot_y);
    lv_draw_triangle(layer, &tri);

    // Tip pearls perched on all three prongs
    const int32_t pearl_d = (h >= 14) ? 3 : 2;
    const auto draw_pearl = [&](float px, float py) {
        lv_draw_rect_dsc_t pr;
        lv_draw_rect_dsc_init(&pr);
        pr.bg_color = fg;
        pr.bg_opa = LV_OPA_COVER;
        pr.radius = LV_RADIUS_CIRCLE;
        const int32_t cx_i = static_cast<int32_t>(std::lround(px));
        const int32_t cy_i = static_cast<int32_t>(std::lround(py));
        const int32_t x1_p = std::clamp<int32_t>(cx_i - pearl_d / 2, area.x1, area.x2 - pearl_d + 1);
        const int32_t y1_p = std::clamp<int32_t>(cy_i - pearl_d / 2, area.y1, area.y2 - pearl_d + 1);
        lv_area_t pa{x1_p, y1_p, x1_p + pearl_d - 1, y1_p + pearl_d - 1};
        lv_draw_rect(layer, &pr, &pa);
    };
    draw_pearl(x0 + wf * 0.04f, y0 + hf * 0.18f);
    draw_pearl(x0 + wf * 0.50f, y0 + hf * 0.14f);
    draw_pearl(x0 + wf * 0.96f, y0 + hf * 0.18f);

    // Detached base headband
    lv_draw_rect_dsc_t hb;
    lv_draw_rect_dsc_init(&hb);
    hb.bg_color = fg;
    hb.bg_opa = LV_OPA_COVER;
    hb.radius = 1;
    const int32_t hb_x1 = static_cast<int32_t>(std::lround(x0 + wf * 0.14f));
    const int32_t hb_x2 = static_cast<int32_t>(std::lround(x0 + wf * 0.86f));
    lv_area_t hb_area{hb_x1, hb_y1, hb_x2, hb_y2};
    lv_draw_rect(layer, &hb, &hb_area);
}

inline void draw_icon_sun_or_moon(lv_layer_t* layer, VectorIconKind kind, int32_t sz,
                                  float cx, float cy, float r, lv_color_t fg, lv_color_t bg) {
    if (kind == VectorIconKind::DaySun) {
        lv_draw_rect_dsc_t disc;
        lv_draw_rect_dsc_init(&disc);
        disc.bg_color = fg;
        disc.bg_opa = LV_OPA_COVER;
        disc.radius = LV_RADIUS_CIRCLE;
        const int32_t cr = std::max<int32_t>(2, static_cast<int32_t>(std::lround(r * 0.44f)));
        lv_area_t da{
            static_cast<int32_t>(std::lround(cx)) - cr,
            static_cast<int32_t>(std::lround(cy)) - cr,
            static_cast<int32_t>(std::lround(cx)) + cr,
            static_cast<int32_t>(std::lround(cy)) + cr
        };
        lv_draw_rect(layer, &disc, &da);

        lv_draw_line_dsc_t ray;
        lv_draw_line_dsc_init(&ray);
        ray.color = fg;
        ray.width = std::max<int32_t>(1, sz / 8);
        ray.round_start = 1;
        ray.round_end = 1;
        for (int i = 0; i < 8; ++i) {
            const float ang = static_cast<float>(i) * (3.14159265f / 4.0f);
            const float cs = std::cos(ang);
            const float sn = std::sin(ang);
            ray.p1 = make_pt(cx + cs * (r * 0.66f), cy + sn * (r * 0.66f));
            ray.p2 = make_pt(cx + cs * (r * 0.98f), cy + sn * (r * 0.98f));
            lv_draw_line(layer, &ray);
        }
        return;
    }

    const int32_t mr = std::max<int32_t>(3, static_cast<int32_t>(std::lround(r * 0.85f)));
    lv_draw_rect_dsc_t disc;
    lv_draw_rect_dsc_init(&disc);
    disc.bg_color = fg;
    disc.bg_opa = LV_OPA_COVER;
    disc.radius = LV_RADIUS_CIRCLE;
    lv_area_t outer{
        static_cast<int32_t>(std::lround(cx)) - mr,
        static_cast<int32_t>(std::lround(cy)) - mr,
        static_cast<int32_t>(std::lround(cx)) + mr,
        static_cast<int32_t>(std::lround(cy)) + mr
    };
    lv_draw_rect(layer, &disc, &outer);

    disc.bg_color = bg;
    const int32_t cut_r = std::max<int32_t>(2, static_cast<int32_t>(std::lround(r * 0.68f)));
    const int32_t ox = static_cast<int32_t>(std::lround(cx + r * 0.36f));
    const int32_t oy = static_cast<int32_t>(std::lround(cy - r * 0.24f));
    lv_area_t cut{ox - cut_r, oy - cut_r, ox + cut_r, oy + cut_r};
    lv_draw_rect(layer, &disc, &cut);
}

inline void draw_vector_icon_event_cb(lv_event_t* e) {
    lv_obj_t* obj = lv_event_get_target_obj(e);
    const auto* spec = static_cast<const VectorIconSpec*>(lv_obj_get_user_data(obj));
    if (spec == nullptr || spec->kind == VectorIconKind::None) {
        return;
    }

    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t area{};
    lv_obj_get_coords(obj, &area);
    const int32_t w = lv_area_get_width(&area);
    const int32_t h = lv_area_get_height(&area);
    const int32_t sz = std::min(w, h);
    if (sz < 6) {
        return;
    }

    const float cx = static_cast<float>(area.x1) + static_cast<float>(w) * 0.5f;
    const float cy = static_cast<float>(area.y1) + static_cast<float>(h) * 0.5f;
    const float r = static_cast<float>(sz) * 0.44f;
    const lv_color_t fg = lv_color_hex(spec->fg_hex);
    const lv_color_t bg = lv_color_hex(spec->bg_hex);

    switch (spec->kind) {
        case VectorIconKind::PoisonPhi:
        case VectorIconKind::EnergyBolt:
            draw_icon_poison_or_energy(layer, spec->kind, sz, cx, cy, r, fg);
            break;
        case VectorIconKind::MonarchCrown:
            draw_icon_crown(layer, area, w, h, fg);
            break;
        case VectorIconKind::DaySun:
        case VectorIconKind::NightMoon:
            draw_icon_sun_or_moon(layer, spec->kind, sz, cx, cy, r, fg, bg);
            break;
        case VectorIconKind::None:
        default:
            break;
    }
}

inline void draw_rng_d20_art(lv_layer_t* layer, const RngArtSpec* spec, int32_t sz,
                             float cx, float cy, float r) {
    uint32_t accent = 0x38BDF8U;
    uint32_t fill = 0x102238U;
    if (spec->settled && spec->display_val == 20) {
        accent = 0xFACC15U;
        fill = 0x332607U;
    } else if (spec->settled && spec->display_val == 1) {
        accent = 0xEF4444U;
        fill = 0x3B0D14U;
    }

    const float rot_deg = spec->settled ? 0.0f : static_cast<float>((spec->tumble_step % 6U) * 18U - 45);
    const float kToRad = 3.14159265f / 180.0f;

    lv_point_precise_t outer[6]{};
    for (int i = 0; i < 6; ++i) {
        const float ang = (static_cast<float>(i) * 60.0f + rot_deg) * kToRad;
        outer[i] = make_pt(cx + r * std::sin(ang), cy - r * std::cos(ang));
    }

    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.bg_color = lv_color_hex(fill);
    tri.bg_opa = LV_OPA_COVER;
    const lv_point_precise_t center_pt = make_pt(cx, cy);
    for (int i = 0; i < 6; ++i) {
        tri.p[0] = center_pt;
        tri.p[1] = outer[i];
        tri.p[2] = outer[(i + 1) % 6];
        lv_draw_triangle(layer, &tri);
    }

    lv_draw_line_dsc_t ln;
    lv_draw_line_dsc_init(&ln);
    ln.color = lv_color_hex(accent);
    ln.width = std::max<int32_t>(2, sz / 38);
    ln.round_start = 1;
    ln.round_end = 1;
    for (int i = 0; i < 6; ++i) {
        ln.p1 = outer[i];
        ln.p2 = outer[(i + 1) % 6];
        lv_draw_line(layer, &ln);
    }

    lv_point_precise_t inner[3]{};
    for (int i = 0; i < 3; ++i) {
        const float ang = (static_cast<float>(i) * 120.0f + rot_deg) * kToRad;
        inner[i] = make_pt(cx + (r * 0.58f) * std::sin(ang), cy - (r * 0.58f) * std::cos(ang));
    }
    ln.width = std::max<int32_t>(1, sz / 55);
    ln.opa = LV_OPA_80;
    for (int i = 0; i < 3; ++i) {
        ln.p1 = inner[i];
        ln.p2 = inner[(i + 1) % 3];
        lv_draw_line(layer, &ln);

        ln.p1 = inner[i];
        ln.p2 = outer[i * 2];
        lv_draw_line(layer, &ln);

        ln.p1 = inner[i];
        ln.p2 = outer[(i * 2 + 1) % 6];
        lv_draw_line(layer, &ln);

        ln.p1 = inner[i];
        ln.p2 = outer[(i * 2 + 5) % 6];
        lv_draw_line(layer, &ln);
    }
}

inline void draw_rng_coin_art(lv_layer_t* layer, const RngArtSpec* spec, int32_t sz,
                              float cx, float cy, float r) {
    const bool is_heads = (spec->display_val != 0);
    const uint32_t rim_col = is_heads ? 0xFACC15U : 0xCBD5E1U;
    const uint32_t face_col = is_heads ? 0x3D2C06U : 0x1E293BU;

    static constexpr float kScales[6] = {1.00f, 0.55f, 0.25f, 0.55f, 0.85f, 1.00f};
    const float x_scale = spec->settled ? 1.0f : kScales[spec->tumble_step % 6U];
    const int32_t rx = std::max<int32_t>(10, static_cast<int32_t>(std::lround(r * x_scale)));
    const int32_t ry = static_cast<int32_t>(std::lround(r));
    const int32_t stroke = std::max<int32_t>(3, sz / 22);

    lv_draw_rect_dsc_t coin;
    lv_draw_rect_dsc_init(&coin);
    coin.bg_color = lv_color_hex(face_col);
    coin.bg_opa = LV_OPA_COVER;
    coin.border_color = lv_color_hex(rim_col);
    coin.border_width = stroke;
    coin.border_opa = LV_OPA_COVER;
    coin.radius = LV_RADIUS_CIRCLE;
    lv_area_t outer{
        static_cast<int32_t>(std::lround(cx)) - rx,
        static_cast<int32_t>(std::lround(cy)) - ry,
        static_cast<int32_t>(std::lround(cx)) + rx,
        static_cast<int32_t>(std::lround(cy)) + ry
    };
    lv_draw_rect(layer, &coin, &outer);

    const int32_t irx = std::max<int32_t>(4, rx - stroke * 2);
    const int32_t iry = std::max<int32_t>(8, ry - stroke * 2);
    coin.bg_opa = LV_OPA_TRANSP;
    coin.border_width = std::max<int32_t>(1, stroke / 2);
    coin.border_opa = LV_OPA_70;
    lv_area_t inner{
        static_cast<int32_t>(std::lround(cx)) - irx,
        static_cast<int32_t>(std::lround(cy)) - iry,
        static_cast<int32_t>(std::lround(cx)) + irx,
        static_cast<int32_t>(std::lround(cy)) + iry
    };
    lv_draw_rect(layer, &coin, &inner);
}

inline void draw_rng_d6_art(lv_layer_t* layer, const RngArtSpec* spec, int32_t sz,
                            float cx, float cy, float r) {
    const int32_t half = static_cast<int32_t>(std::lround(r * 0.78f));
    lv_draw_rect_dsc_t box;
    lv_draw_rect_dsc_init(&box);
    box.bg_color = lv_color_hex(0x162238U);
    box.bg_opa = LV_OPA_COVER;
    box.border_color = lv_color_hex(spec->settled ? 0x38BDF8U : 0x94A3B8U);
    box.border_width = std::max<int32_t>(2, sz / 32);
    box.border_opa = LV_OPA_COVER;
    box.radius = std::max<int32_t>(8, sz / 9);
    lv_area_t body{
        static_cast<int32_t>(std::lround(cx)) - half,
        static_cast<int32_t>(std::lround(cy)) - half,
        static_cast<int32_t>(std::lround(cx)) + half,
        static_cast<int32_t>(std::lround(cy)) + half
    };
    lv_draw_rect(layer, &box, &body);

    const uint8_t face = std::clamp<uint8_t>(spec->display_val, 1U, 6U);
    const float off = static_cast<float>(half) * 0.48f;
    const int32_t pr = std::max<int32_t>(4, half / 6);
    lv_draw_rect_dsc_t pip;
    lv_draw_rect_dsc_init(&pip);
    pip.bg_color = lv_color_hex(face == 6 ? 0xFACC15U : 0xF8FAFCU);
    pip.bg_opa = LV_OPA_COVER;
    pip.radius = LV_RADIUS_CIRCLE;

    auto draw_pip = [&](float px_off, float py_off) {
        const int32_t px = static_cast<int32_t>(std::lround(cx + px_off));
        const int32_t py = static_cast<int32_t>(std::lround(cy + py_off));
        lv_area_t pa{px - pr, py - pr, px + pr, py + pr};
        lv_draw_rect(layer, &pip, &pa);
    };
    if (face == 1 || face == 3 || face == 5) {
        draw_pip(0.0f, 0.0f);
    }
    if (face >= 2) {
        draw_pip(-off, -off);
        draw_pip(off, off);
    }
    if (face >= 4) {
        draw_pip(off, -off);
        draw_pip(-off, off);
    }
    if (face == 6) {
        draw_pip(-off, 0.0f);
        draw_pip(off, 0.0f);
    }
}

inline void draw_rng_first_player_art(lv_layer_t* layer, const RngArtSpec* spec, int32_t sz,
                                      float cx, float cy, float r) {
    const uint32_t seat_col = seat_color_hex(spec->display_val);
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.color = lv_color_hex(seat_col);
    arc.width = std::max<int32_t>(4, sz / 16);
    arc.start_angle = 0;
    arc.end_angle = 360;
    arc.center.x = static_cast<int32_t>(std::lround(cx));
    arc.center.y = static_cast<int32_t>(std::lround(cy));
    arc.radius = static_cast<uint16_t>(std::max<int32_t>(10, static_cast<int32_t>(std::lround(r * 0.90f))));
    arc.opa = LV_OPA_COVER;
    lv_draw_arc(layer, &arc);

    arc.width = std::max<int32_t>(2, sz / 32);
    arc.radius = static_cast<uint16_t>(std::max<int32_t>(6, static_cast<int32_t>(std::lround(r * 0.68f))));
    arc.opa = LV_OPA_70;
    lv_draw_arc(layer, &arc);
}

inline void draw_rng_art_event_cb(lv_event_t* e) {
    lv_obj_t* obj = lv_event_get_target_obj(e);
    const auto* spec = static_cast<const RngArtSpec*>(lv_obj_get_user_data(obj));
    if (spec == nullptr || spec->kind == core::RngKind::None) {
        return;
    }

    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t area{};
    lv_obj_get_coords(obj, &area);
    const int32_t w = lv_area_get_width(&area);
    const int32_t h = lv_area_get_height(&area);
    const int32_t sz = std::min(w, h);
    if (sz < 24) {
        return;
    }

    const float cx = static_cast<float>(area.x1) + static_cast<float>(w) * 0.5f;
    const float cy = static_cast<float>(area.y1) + static_cast<float>(h) * 0.5f;
    const float r = static_cast<float>(sz) * 0.44f;

    switch (spec->kind) {
        case core::RngKind::D20:
            draw_rng_d20_art(layer, spec, sz, cx, cy, r);
            break;
        case core::RngKind::Coin:
            draw_rng_coin_art(layer, spec, sz, cx, cy, r);
            break;
        case core::RngKind::D6:
            draw_rng_d6_art(layer, spec, sz, cx, cy, r);
            break;
        case core::RngKind::FirstPlayer:
            draw_rng_first_player_art(layer, spec, sz, cx, cy, r);
            break;
        case core::RngKind::None:
        default:
            break;
    }
}

} // namespace ui
