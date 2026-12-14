#include "ui/commander_ui.hpp"
#include "open_dial_version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ui {

namespace {

constexpr uint32_t kBgColor = 0x090C12U;
constexpr uint32_t kSurfaceColor = 0x161B26U;
constexpr uint32_t kSurfaceHiColor = 0x252E42U;
constexpr uint32_t kTextMuted = 0x94A3B8U;
constexpr uint32_t kDangerColor = 0xEF4444U;
constexpr uint32_t kSuccessColor = 0x22C55EU;
constexpr uint32_t kGoldColor = 0xFACC15U;

void style_pill(lv_obj_t* obj, uint32_t bg_hex, uint32_t border_hex, int32_t radius) {
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(border_hex), 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

constexpr uint32_t kMonarchGold = 0xFBBF24U;

const char* counter_name(core::FieldKind k) {
    switch (k) {
        case core::FieldKind::Poison: return "POISON";
        case core::FieldKind::TaxPrimary: return "TAX PRI";
        case core::FieldKind::TaxPartner: return "TAX PRT";
        case core::FieldKind::Energy: return "ENERGY";
        case core::FieldKind::Rad: return "RAD";
        case core::FieldKind::Experience: return "EXP";
        case core::FieldKind::Monarch: return "MONARCH";
        case core::FieldKind::Initiative: return "INITIATIVE";
        case core::FieldKind::RingTier: return "RING";
        case core::FieldKind::Speed: return "SPEED";
        case core::FieldKind::Storm: return "STORM";
        case core::FieldKind::CitysBlessing: return "BLESSING";
        default: return "COUNTER";
    }
}

uint16_t counter_display_val(const core::CommanderEngine& eng, uint8_t seat, core::FieldKind k) {
    const auto& c = eng.seat_counters(seat);
    switch (k) {
        case core::FieldKind::Poison: return c.poison;
        case core::FieldKind::TaxPrimary: return static_cast<uint16_t>(c.tax_primary_steps * 2U);
        case core::FieldKind::TaxPartner: return static_cast<uint16_t>(c.tax_partner_steps * 2U);
        case core::FieldKind::Energy: return c.energy;
        case core::FieldKind::Rad: return c.rad;
        case core::FieldKind::Experience: return c.experience;
        case core::FieldKind::RingTier: return c.ring_tier;
        case core::FieldKind::Speed: return c.speed;
        case core::FieldKind::Storm: return eng.storm_count();
        default: return 0;
    }
}

bool point_in_obj(lv_obj_t* obj, int32_t x, int32_t y) {
    if (obj == nullptr || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        return false;
    }
    lv_area_t a{};
    lv_obj_get_coords(obj, &a);
    return x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2;
}

void set_label_if_changed(lv_obj_t* lbl, const char* txt) {
    if (lbl == nullptr || txt == nullptr) return;
    const char* cur = lv_label_get_text(lbl);
    if (cur == nullptr || std::strcmp(cur, txt) != 0) {
        lv_label_set_text(lbl, txt);
    }
}

void set_hidden(lv_obj_t* obj, bool hidden) {
    if (obj == nullptr) return;
    const bool is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (hidden && !is_hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else if (!hidden && is_hidden) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

void set_bg_and_border(lv_obj_t* obj, uint32_t bg_hex, uint32_t border_hex) {
    if (obj == nullptr) return;
    const lv_color_t want_bg = lv_color_hex(bg_hex);
    if (!lv_color_eq(lv_obj_get_style_bg_color(obj, 0), want_bg)) {
        lv_obj_set_style_bg_color(obj, want_bg, 0);
    }
    const lv_color_t want_br = lv_color_hex(border_hex);
    if (!lv_color_eq(lv_obj_get_style_border_color(obj, 0), want_br)) {
        lv_obj_set_style_border_color(obj, want_br, 0);
    }
}

void set_icon_spec(lv_obj_t* icon_obj, VectorIconSpec& slot, VectorIconKind kind,
                   uint32_t fg_hex, uint32_t bg_hex) {
    if (icon_obj == nullptr) return;
    const bool show = (kind != VectorIconKind::None);
    set_hidden(icon_obj, !show);
    if (!show) {
        slot.kind = VectorIconKind::None;
        return;
    }
    if (slot.kind != kind || slot.fg_hex != fg_hex || slot.bg_hex != bg_hex) {
        slot.kind = kind;
        slot.fg_hex = fg_hex;
        slot.bg_hex = bg_hex;
        lv_obj_invalidate(icon_obj);
    }
}

struct HomeChipItem {
    VectorIconKind icon{VectorIconKind::None};
    uint32_t icon_fg{0xF8FAFCU};
    uint32_t bg{0x161B26U};
    uint32_t border{0x334155U};
    char text[12]{};
};

} // namespace
} // namespace ui
