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

void CommanderUi::init(hal::IBoardHal& hal, core::CommanderEngine& engine, hal::INvsStore* nvs,
                       uint64_t now_ms, lv_display_t* disp) {
    hal_ = &hal;
    engine_ = &engine;
    nvs_ = nvs;
    disp_ = (disp != nullptr) ? disp : lv_display_get_default();

    const auto& cfg = engine_->owner_config();
    const auto& caps = hal_->capabilities();
    dia_ = std::min(caps.screen_width, caps.screen_height);
    cx_ = static_cast<int32_t>(caps.screen_width / 2);
    cy_ = static_cast<int32_t>(caps.screen_height / 2);
    typo_ = select_typography(dia_);

    editing_seat_ = engine_->home_seat();
    cmdr_src_seat_ = static_cast<uint8_t>((editing_seat_ + 1U) % engine_->seat_count());
    draft_pin_ = engine_->pod_id();
    last_activity_ms_ = now_ms;
    last_seen_rng_epoch_ = engine_->game_epoch();
    last_seen_rng_stamp_ = engine_->table_rng().stamp;
    last_turn_epoch_ = engine_->game_epoch();
    last_turn_seat_ = engine_->turn().active_seat;
    last_rot_ = cfg.hw.rotation;
    is_dimmed_ = false;
    wake_swallow_touch_ = false;
    rng_overlay_active_ = false;
    holding_reset_ = false;
    reset_hint_until_ms_ = 0;

    set_backlight_if_changed(cfg.hw.dim.active_brightness_pct);
    build_widgets();
    refresh_ui(now_ms);
}

void CommanderUi::emit_haptic(hal::HapticEffect effect) {
    if (hal_ == nullptr || engine_ == nullptr) return;
    const auto lvl = engine_->owner_config().hw.haptic_level;
    if (lvl == core::HapticLevel::Off) {
        return;
    }
    if (lvl == core::HapticLevel::LightTick && effect == hal::HapticEffect::DetentCrisp) {
        hal_->play_haptic(hal::HapticEffect::TickLight);
        return;
    }
    hal_->play_haptic(effect);
}

void CommanderUi::set_backlight_if_changed(uint8_t pct) {
    if (hal_ != nullptr && current_bl_pct_ != pct) {
        current_bl_pct_ = pct;
        hal_->set_backlight(pct);
    }
}

void CommanderUi::format_seat_short(uint8_t seat, char* out, size_t cap) const {
    if (cap == 0) return;
    out[0] = '\0';
    if (engine_ == nullptr || seat >= core::kMaxSeats) {
        std::snprintf(out, cap, "P1");
        return;
    }
    const auto& prof = engine_->seat_profile(seat);
    if (prof.nickname[0] != '\0') {
        size_t i = 0;
        for (; i + 1 < cap && prof.nickname[i] != '\0'; ++i) {
            char c = prof.nickname[i];
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            out[i] = c;
        }
        out[i] = '\0';
    } else {
        std::snprintf(out, cap, "P%u", static_cast<unsigned>(seat + 1U));
    }
}

void CommanderUi::format_seat_tag(uint8_t seat, char* out, size_t cap) const {
    if (cap == 0) return;
    out[0] = '\0';
    if (engine_ == nullptr || seat >= core::kMaxSeats) {
        std::snprintf(out, cap, "P1");
        return;
    }
    const auto& prof = engine_->seat_profile(seat);
    if (prof.arc_tag[0] != '\0') {
        std::snprintf(out, cap, "%s", prof.arc_tag);
    } else if (prof.nickname[0] != '\0') {
        char derived[5]{};
        core::derive_arc_tag(prof.nickname, derived);
        std::snprintf(out, cap, "%s", derived[0] ? derived : "PLR");
    } else {
        std::snprintf(out, cap, "P%u", static_cast<unsigned>(seat + 1U));
    }
}

void CommanderUi::set_ota_status(const core::OtaStatusSnapshot& st) {
    ota_status_ = st;
    if (ota_arc_ != nullptr) {
        lv_arc_set_value(ota_arc_, st.progress_pct);
    }
    if (mode_ == ScreenMode::OtaUpdate) {
        refresh_subview(last_activity_ms_);
    }
}

void CommanderUi::set_join_url(const char* url) {
    if (url == nullptr) {
        return;
    }
    std::snprintf(join_url_, sizeof(join_url_), "%s", url);
    if ((mode_ == ScreenMode::PodQr || (mode_ == ScreenMode::OwnerSettings && settings_page_ == 2)) &&
        qr_obj_ != nullptr) {
        update_qr_payload();
    }
}

void CommanderUi::set_screen_mode(ScreenMode mode, uint64_t now_ms) {
    mode_ = mode;
    editing_pin_ = false;
    editing_text_mode_ = 0;
    phone_setup_mode_ = false;
    if (mode_ == ScreenMode::PodQr) {
        draft_pin_ = engine_->pod_id();
    } else if (mode_ == ScreenMode::Counters) {
        const auto focus = engine_->seat_profile(editing_seat_).default_counter_focus;
        switch (focus) {
            case core::FieldKind::Poison:
            case core::FieldKind::Energy:
            case core::FieldKind::Experience:
            case core::FieldKind::TaxPrimary:
            case core::FieldKind::Monarch:
            case core::FieldKind::Initiative:
                selected_counter_ = focus;
                ctr_page_ = 0;
                break;
            case core::FieldKind::Rad:
            case core::FieldKind::Storm:
            case core::FieldKind::RingTier:
            case core::FieldKind::TaxPartner:
            case core::FieldKind::Speed:
            case core::FieldKind::CitysBlessing:
                selected_counter_ = focus;
                ctr_page_ = 1;
                break;
            default:
                selected_counter_ = core::FieldKind::Poison;
                ctr_page_ = 0;
                break;
        }
    } else if (mode_ == ScreenMode::DeckSelect) {
        deck_cursor_ = engine_->owner_config().active_deck_slot;
    } else if (mode_ == ScreenMode::OwnerSettings) {
        settings_page_ = 0;
    } else if (mode_ == ScreenMode::NewGame) {
        new_game_seats_ = engine_->seat_count();
        new_game_life_ = engine_->table_config().starting_life;
    }
    holding_reset_ = false;
    reset_hint_until_ms_ = 0;
    last_activity_ms_ = now_ms;
    sync_focus_hint();
    refresh_ui(now_ms);
}

void CommanderUi::start_pin_edit(uint64_t now_ms) {
    mode_ = ScreenMode::PodQr;
    editing_pin_ = true;
    pin_digit_cursor_ = 0;
    draft_pin_ = engine_->pod_id();
    holding_reset_ = false;
    reset_hint_until_ms_ = 0;
    last_activity_ms_ = now_ms;
    sync_focus_hint();
    refresh_ui(now_ms);
}

void CommanderUi::set_counter_page(uint8_t page, uint64_t now_ms) {
    ctr_page_ = (page == 0) ? 0U : 1U;
    if (ctr_page_ == 1) {
        if (selected_counter_ != core::FieldKind::Rad &&
            selected_counter_ != core::FieldKind::Storm &&
            selected_counter_ != core::FieldKind::RingTier &&
            selected_counter_ != core::FieldKind::TaxPartner &&
            selected_counter_ != core::FieldKind::Speed &&
            selected_counter_ != core::FieldKind::CitysBlessing) {
            selected_counter_ = core::FieldKind::Rad;
            sync_focus_hint();
        }
    } else {
        if (selected_counter_ != core::FieldKind::Poison &&
            selected_counter_ != core::FieldKind::Energy &&
            selected_counter_ != core::FieldKind::Experience &&
            selected_counter_ != core::FieldKind::TaxPrimary &&
            selected_counter_ != core::FieldKind::Monarch &&
            selected_counter_ != core::FieldKind::Initiative) {
            selected_counter_ = core::FieldKind::Poison;
            sync_focus_hint();
        }
    }
    last_activity_ms_ = now_ms;
    refresh_ui(now_ms);
}

void CommanderUi::build_opponent_arc_widgets() {
    // Opponent perimeter arcs (78%..97% radial)
    const int32_t arc_d = px_from_pct(dia_, 96.0f);
    const int32_t arc_w = std::max<int32_t>(6, px_from_pct(dia_, 5.5f));
    for (uint8_t i = 0; i < kMaxOpponents; ++i) {
        lv_obj_t* arc = lv_arc_create(root_);
        lv_obj_set_size(arc, arc_d, arc_d);
        lv_obj_center(arc);
        lv_arc_set_range(arc, 0, 100);
        lv_arc_set_value(arc, 100);
        lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
        lv_obj_remove_flag(arc, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        lv_obj_set_style_arc_width(arc, arc_w, LV_PART_MAIN);
        lv_obj_set_style_arc_width(arc, arc_w, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(arc, lv_color_hex(0x1E293B), LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
        opp_arcs_[i] = arc;

        lv_obj_t* lbl = lv_label_create(root_);
        lv_obj_set_style_text_font(lbl, typo_.arc_life, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF8FAFC), 0);
        opp_labels_[i] = lbl;

        lv_obj_t* dot = lv_obj_create(root_);
        const int32_t dot_sz = std::max<int32_t>(5, px_from_pct(dia_, 2.2f));
        lv_obj_set_size(dot, dot_sz, dot_sz);
        style_pill(dot, 0x22D3EEU, 0x22D3EEU, LV_RADIUS_CIRCLE);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        opp_edit_dots_[i] = dot;
    }
}

void CommanderUi::build_main_hub_widgets() {
    // Center hub labels
    header_lbl_ = lv_label_create(root_);
    lv_obj_set_style_text_font(header_lbl_, typo_.header, 0);
    lv_obj_set_style_text_color(header_lbl_, lv_color_hex(kTextMuted), 0);
    lv_obj_align(header_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 16.5f));

    life_lbl_ = lv_label_create(root_);
    lv_obj_set_style_text_font(life_lbl_, typo_.life_huge, 0);
    lv_obj_set_style_text_color(life_lbl_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(life_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 2.5f));

    delta_lbl_ = lv_label_create(root_);
    lv_obj_set_style_text_font(delta_lbl_, typo_.delta, 0);
    lv_obj_align(delta_lbl_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 10.5f));

    // Compact Home counter/designation chips row
    chips_row_ = lv_obj_create(root_);
    lv_obj_set_size(chips_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(chips_row_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chips_row_, 0, 0);
    lv_obj_set_style_pad_all(chips_row_, 0, 0);
    lv_obj_set_style_pad_column(chips_row_, std::max<int32_t>(2, px_from_pct(dia_, 1.0f)), 0);
    lv_obj_set_flex_flow(chips_row_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chips_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(chips_row_, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_align(chips_row_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 19.5f));

    const int32_t chip_h = std::max<int32_t>(16, px_from_pct(dia_, 6.2f));
    const int32_t chip_icon_sz = std::max<int32_t>(10, px_from_pct(dia_, 3.4f));
    for (uint8_t i = 0; i < kMaxHomeChips; ++i) {
        lv_obj_t* c = lv_obj_create(chips_row_);
        lv_obj_set_size(c, LV_SIZE_CONTENT, chip_h);
        style_pill(c, kSurfaceColor, 0x334155U, chip_h / 2);
        lv_obj_set_style_pad_hor(c, std::max<int32_t>(3, px_from_pct(dia_, 1.4f)), 0);
        lv_obj_set_style_pad_column(c, std::max<int32_t>(2, px_from_pct(dia_, 0.7f)), 0);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t* ic = lv_obj_create(c);
        lv_obj_set_size(ic, chip_icon_sz, chip_icon_sz);
        lv_obj_set_style_bg_opa(ic, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ic, 0, 0);
        lv_obj_set_style_pad_all(ic, 0, 0);
        lv_obj_remove_flag(ic, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
        lv_obj_set_user_data(ic, &chip_icon_specs_[i]);
        lv_obj_add_event_cb(ic, draw_vector_icon_event_cb, LV_EVENT_DRAW_MAIN, nullptr);
        lv_obj_add_flag(ic, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t* cl = lv_label_create(c);
        lv_obj_set_style_text_font(cl, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(cl, lv_color_hex(0xF8FAFCU), 0);

        chip_objs_[i] = c;
        chip_icons_[i] = ic;
        chip_lbls_[i] = cl;
    }

    // --no-encoder visual -/+ indicators on center left/right halves
    noenc_minus_lbl_ = lv_label_create(root_);
    lv_label_set_text(noenc_minus_lbl_, "-");
    lv_obj_set_style_text_font(noenc_minus_lbl_, typo_.delta, 0);
    lv_obj_set_style_text_color(noenc_minus_lbl_, lv_color_hex(0x64748B), 0);
    lv_obj_align(noenc_minus_lbl_, LV_ALIGN_CENTER, -px_from_pct(dia_, 22.0f), -px_from_pct(dia_, 1.5f));

    noenc_plus_lbl_ = lv_label_create(root_);
    lv_label_set_text(noenc_plus_lbl_, "+");
    lv_obj_set_style_text_font(noenc_plus_lbl_, typo_.delta, 0);
    lv_obj_set_style_text_color(noenc_plus_lbl_, lv_color_hex(0x64748B), 0);
    lv_obj_align(noenc_plus_lbl_, LV_ALIGN_CENTER, px_from_pct(dia_, 22.0f), -px_from_pct(dia_, 1.5f));

    if (hal_->capabilities().has_rotary_encoder) {
        lv_obj_add_flag(noenc_minus_lbl_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(noenc_plus_lbl_, LV_OBJ_FLAG_HIDDEN);
    }

    // Bottom ~70 deg Mode Dock (3 pills: CTR, TURN, POD)
    static constexpr const char* kDockNames[3] = {"CTR", "TURN", "POD"};
    static constexpr float kDockAngles[3] = {209.0f, 180.0f, 151.0f};
    const int32_t pill_w = px_from_pct(dia_, 18.0f);
    const int32_t pill_h = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    const float dock_r = static_cast<float>(px_from_pct(dia_, 38.0f));

    for (int i = 0; i < 3; ++i) {
        lv_obj_t* p = lv_obj_create(root_);
        lv_obj_set_size(p, pill_w, pill_h);
        style_pill(p, kSurfaceColor, 0x334155U, pill_h / 2);
        lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
        int32_t px = 0;
        int32_t py = 0;
        polar_to_xy(cx_, cy_, dock_r, kDockAngles[i], px, py);
        lv_obj_set_pos(p, px - pill_w / 2, py - pill_h / 2);

        lv_obj_t* l = lv_label_create(p);
        lv_label_set_text(l, kDockNames[i]);
        lv_obj_set_style_text_font(l, typo_.pill, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xE2E8F0), 0);
        lv_obj_center(l);

        dock_pills_[i] = p;
        dock_labels_[i] = l;
    }
}

void CommanderUi::build_subview_modal_widgets() {
    // Sub-view overlay panel inside the circular safe zone (78% diameter; dock hides beneath)
    sub_panel_ = lv_obj_create(root_);
    const int32_t sub_sz = px_from_pct(dia_, 78.0f);
    lv_obj_set_size(sub_panel_, sub_sz, sub_sz);
    lv_obj_center(sub_panel_);
    style_pill(sub_panel_, 0x0F172AU, 0x334155U, LV_RADIUS_CIRCLE);
    lv_obj_remove_flag(sub_panel_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(sub_panel_, LV_OBJ_FLAG_HIDDEN);

    sub_title_ = lv_label_create(sub_panel_);
    lv_obj_set_style_text_font(sub_title_, typo_.header, 0);
    lv_obj_set_style_text_color(sub_title_, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(sub_title_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 29.0f));

    sub_value_ = lv_label_create(sub_panel_);
    lv_obj_set_style_text_font(sub_value_, typo_.life_compact, 0);
    lv_obj_set_style_text_color(sub_value_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(sub_value_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 17.5f));

    const int32_t btn_icon_sz = std::max<int32_t>(10, px_from_pct(dia_, 3.6f));
    for (uint8_t i = 0; i < kMaxSubBtns; ++i) {
        lv_obj_t* b = lv_obj_create(sub_panel_);
        style_pill(b, kSurfaceHiColor, 0x475569U, px_from_pct(dia_, 4.0f));
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, std::max<int32_t>(2, px_from_pct(dia_, 0.9f)), 0);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t* ic = lv_obj_create(b);
        lv_obj_set_size(ic, btn_icon_sz, btn_icon_sz);
        lv_obj_set_style_bg_opa(ic, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ic, 0, 0);
        lv_obj_set_style_pad_all(ic, 0, 0);
        lv_obj_remove_flag(ic, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
        lv_obj_set_user_data(ic, &sub_btn_icon_specs_[i]);
        lv_obj_add_event_cb(ic, draw_vector_icon_event_cb, LV_EVENT_DRAW_MAIN, nullptr);
        lv_obj_add_flag(ic, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t* l = lv_label_create(b);
        lv_obj_set_style_text_font(l, typo_.pill, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xF8FAFC), 0);

        sub_btns_[i] = b;
        sub_btn_icons_[i] = ic;
        sub_btn_lbls_[i] = l;
    }

    qr_obj_ = lv_qrcode_create(sub_panel_);
    const int32_t qr_sz = px_from_pct(dia_, 31.0f);
    lv_qrcode_set_size(qr_obj_, qr_sz);
    lv_qrcode_set_dark_color(qr_obj_, lv_color_hex(0x0B0F19));
    lv_qrcode_set_light_color(qr_obj_, lv_color_hex(0xF8FAFC));
    lv_obj_align(qr_obj_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 2.0f));
    lv_obj_add_flag(qr_obj_, LV_OBJ_FLAG_HIDDEN);

    ota_arc_ = lv_arc_create(sub_panel_);
    lv_obj_set_size(ota_arc_, sub_sz - 12, sub_sz - 12);
    lv_obj_center(ota_arc_);
    lv_arc_set_range(ota_arc_, 0, 100);
    lv_arc_set_value(ota_arc_, 0);
    lv_arc_set_bg_angles(ota_arc_, 0, 360);
    lv_arc_set_rotation(ota_arc_, 270);
    lv_obj_remove_style(ota_arc_, nullptr, LV_PART_KNOB);
    lv_obj_remove_flag(ota_arc_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(ota_arc_, std::max<int32_t>(5, px_from_pct(dia_, 2.2f)), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ota_arc_, std::max<int32_t>(5, px_from_pct(dia_, 2.2f)), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ota_arc_, lv_color_hex(0x1E293BU), LV_PART_MAIN);
    lv_obj_set_style_arc_color(ota_arc_, lv_color_hex(0x38BDF8U), LV_PART_INDICATOR);
    lv_obj_add_flag(ota_arc_, LV_OBJ_FLAG_HIDDEN);

    diag_lbl_ = lv_label_create(sub_panel_);
    lv_obj_set_style_text_font(diag_lbl_, typo_.pill, 0);
    lv_obj_set_style_text_color(diag_lbl_, lv_color_hex(0xE2E8F0U), 0);
    lv_obj_set_style_text_align(diag_lbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(diag_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 9.5f));
    lv_obj_add_flag(diag_lbl_, LV_OBJ_FLAG_HIDDEN);
}

void CommanderUi::build_alert_and_overlay_widgets() {
    // Non-blocking KO? prompt pill, Proxy Scoop/Revive button & Alert/Low-Bat pill on root_
    const int32_t ko_h = std::max<int32_t>(22, px_from_pct(dia_, 8.5f));
    ko_banner_ = lv_obj_create(root_);
    lv_obj_set_size(ko_banner_, px_from_pct(dia_, 58.0f), ko_h);
    style_pill(ko_banner_, 0x450A0AU, kDangerColor, ko_h / 2);
    lv_obj_set_flex_flow(ko_banner_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ko_banner_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ko_banner_, std::max<int32_t>(4, px_from_pct(dia_, 1.5f)), 0);
    lv_obj_remove_flag(ko_banner_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(ko_banner_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 20.0f));
    lv_obj_add_flag(ko_banner_, LV_OBJ_FLAG_HIDDEN);

    ko_lbl_ = lv_label_create(ko_banner_);
    lv_label_set_text(ko_lbl_, "KO?");
    lv_obj_set_style_text_font(ko_lbl_, typo_.pill, 0);
    lv_obj_set_style_text_color(ko_lbl_, lv_color_hex(0xFECACAU), 0);

    const int32_t kb_h = std::max<int32_t>(18, px_from_pct(dia_, 6.8f));
    ko_confirm_btn_ = lv_obj_create(ko_banner_);
    lv_obj_set_size(ko_confirm_btn_, px_from_pct(dia_, 16.0f), kb_h);
    style_pill(ko_confirm_btn_, 0xB91C1CU, kDangerColor, kb_h / 2);
    lv_obj_remove_flag(ko_confirm_btn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* kcl = lv_label_create(ko_confirm_btn_);
    lv_label_set_text(kcl, "KO");
    lv_obj_set_style_text_font(kcl, typo_.pill, 0);
    lv_obj_set_style_text_color(kcl, lv_color_hex(0xFFFFFFU), 0);
    lv_obj_center(kcl);

    ko_alive_btn_ = lv_obj_create(ko_banner_);
    lv_obj_set_size(ko_alive_btn_, px_from_pct(dia_, 21.0f), kb_h);
    style_pill(ko_alive_btn_, kSurfaceHiColor, 0x64748BU, kb_h / 2);
    lv_obj_remove_flag(ko_alive_btn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* kal = lv_label_create(ko_alive_btn_);
    lv_label_set_text(kal, "ALIVE");
    lv_obj_set_style_text_font(kal, typo_.pill, 0);
    lv_obj_set_style_text_color(kal, lv_color_hex(0xF8FAFCU), 0);
    lv_obj_center(kal);

    proxy_ko_btn_ = lv_obj_create(root_);
    lv_obj_set_size(proxy_ko_btn_, px_from_pct(dia_, 24.0f), kb_h);
    style_pill(proxy_ko_btn_, 0x7F1D1DU, kDangerColor, kb_h / 2);
    lv_obj_remove_flag(proxy_ko_btn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(proxy_ko_btn_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 20.0f));
    lv_obj_add_flag(proxy_ko_btn_, LV_OBJ_FLAG_HIDDEN);
    proxy_ko_lbl_ = lv_label_create(proxy_ko_btn_);
    lv_label_set_text(proxy_ko_lbl_, "SCOOP");
    lv_obj_set_style_text_font(proxy_ko_lbl_, typo_.pill, 0);
    lv_obj_set_style_text_color(proxy_ko_lbl_, lv_color_hex(0xF8FAFCU), 0);
    lv_obj_center(proxy_ko_lbl_);

    const int32_t al_h = std::max<int32_t>(16, px_from_pct(dia_, 6.2f));
    alert_pill_ = lv_obj_create(root_);
    lv_obj_set_size(alert_pill_, LV_SIZE_CONTENT, al_h);
    style_pill(alert_pill_, 0x451A03U, 0xF59E0BU, al_h / 2);
    lv_obj_set_style_pad_hor(alert_pill_, std::max<int32_t>(6, px_from_pct(dia_, 2.2f)), 0);
    lv_obj_remove_flag(alert_pill_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(alert_pill_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 24.5f));
    lv_obj_add_flag(alert_pill_, LV_OBJ_FLAG_HIDDEN);
    alert_lbl_ = lv_label_create(alert_pill_);
    lv_obj_set_style_text_font(alert_lbl_, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(alert_lbl_, lv_color_hex(0xFEF3C7U), 0);
    lv_obj_center(alert_lbl_);

    // Full-screen Victory & RNG takeover overlays on display top layer (multi-display isolated)
    lv_obj_t* top_layer = (disp_ != nullptr) ? lv_display_get_layer_top(disp_) : lv_layer_top();
    victory_overlay_ = lv_obj_create(top_layer);
    lv_obj_set_size(victory_overlay_, dia_, dia_);
    lv_obj_center(victory_overlay_);
    style_pill(victory_overlay_, 0x070A10U, kGoldColor, LV_RADIUS_CIRCLE);
    lv_obj_set_style_border_width(victory_overlay_, std::max<int32_t>(3, px_from_pct(dia_, 1.5f)), 0);
    lv_obj_remove_flag(victory_overlay_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(victory_overlay_, LV_OBJ_FLAG_HIDDEN);

    victory_title_lbl_ = lv_label_create(victory_overlay_);
    lv_label_set_text(victory_title_lbl_, "VICTORY");
    lv_obj_set_style_text_font(victory_title_lbl_, typo_.header, 0);
    lv_obj_set_style_text_color(victory_title_lbl_, lv_color_hex(kGoldColor), 0);
    lv_obj_align(victory_title_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 25.0f));

    victory_winner_lbl_ = lv_label_create(victory_overlay_);
    lv_obj_set_style_text_font(victory_winner_lbl_, typo_.life_compact, 0);
    lv_obj_set_style_text_color(victory_winner_lbl_, lv_color_hex(0xFFFFFFU), 0);
    lv_obj_set_style_text_align(victory_winner_lbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(victory_winner_lbl_);

    victory_hint_lbl_ = lv_label_create(victory_overlay_);
    lv_label_set_text(victory_hint_lbl_, "TAP OR SPIN TO CLOSE");
    lv_obj_set_style_text_font(victory_hint_lbl_, typo_.pill, 0);
    lv_obj_set_style_text_color(victory_hint_lbl_, lv_color_hex(kTextMuted), 0);
    lv_obj_align(victory_hint_lbl_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 26.0f));

    rng_overlay_ = lv_obj_create(top_layer);
    lv_obj_set_size(rng_overlay_, dia_, dia_);
    lv_obj_center(rng_overlay_);
    style_pill(rng_overlay_, 0x070A10U, 0x334155U, LV_RADIUS_CIRCLE);
    lv_obj_set_style_border_width(rng_overlay_, std::max<int32_t>(2, px_from_pct(dia_, 1.0f)), 0);
    lv_obj_remove_flag(rng_overlay_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(rng_overlay_, LV_OBJ_FLAG_HIDDEN);

    rng_title_lbl_ = lv_label_create(rng_overlay_);
    lv_obj_set_style_text_font(rng_title_lbl_, typo_.header, 0);
    lv_obj_set_style_text_color(rng_title_lbl_, lv_color_hex(0x94A3B8U), 0);
    lv_obj_align(rng_title_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 34.0f));

    rng_art_obj_ = lv_obj_create(rng_overlay_);
    const int32_t art_sz = px_from_pct(dia_, 50.0f);
    lv_obj_set_size(rng_art_obj_, art_sz, art_sz);
    lv_obj_align(rng_art_obj_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 3.0f));
    lv_obj_set_style_bg_opa(rng_art_obj_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rng_art_obj_, 0, 0);
    lv_obj_set_style_pad_all(rng_art_obj_, 0, 0);
    lv_obj_remove_flag(rng_art_obj_, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_set_user_data(rng_art_obj_, &rng_art_spec_);
    lv_obj_add_event_cb(rng_art_obj_, draw_rng_art_event_cb, LV_EVENT_DRAW_MAIN, nullptr);

    rng_center_lbl_ = lv_label_create(rng_overlay_);
    lv_obj_set_style_text_font(rng_center_lbl_, typo_.life_compact, 0);
    lv_obj_set_style_text_color(rng_center_lbl_, lv_color_hex(0xFFFFFFU), 0);
    lv_obj_align(rng_center_lbl_, LV_ALIGN_CENTER, 0, -px_from_pct(dia_, 3.0f));

    rng_sub_lbl_ = lv_label_create(rng_overlay_);
    lv_obj_set_style_text_font(rng_sub_lbl_, typo_.header, 0);
    lv_obj_set_style_text_color(rng_sub_lbl_, lv_color_hex(kGoldColor), 0);
    lv_obj_align(rng_sub_lbl_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 23.0f));

    rng_again_btn_ = lv_obj_create(rng_overlay_);
    const int32_t ag_w = px_from_pct(dia_, 28.0f);
    const int32_t ag_h = std::max<int32_t>(20, px_from_pct(dia_, 9.0f));
    lv_obj_set_size(rng_again_btn_, ag_w, ag_h);
    style_pill(rng_again_btn_, kSurfaceHiColor, 0x475569U, ag_h / 2);
    lv_obj_remove_flag(rng_again_btn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(rng_again_btn_, LV_ALIGN_CENTER, 0, px_from_pct(dia_, 35.5f));

    rng_again_lbl_ = lv_label_create(rng_again_btn_);
    lv_label_set_text(rng_again_lbl_, LV_SYMBOL_REFRESH " AGAIN");
    lv_obj_set_style_text_font(rng_again_lbl_, typo_.pill, 0);
    lv_obj_set_style_text_color(rng_again_lbl_, lv_color_hex(0xF8FAFCU), 0);
    lv_obj_center(rng_again_lbl_);
}

void CommanderUi::build_widgets() {
    root_ = (disp_ != nullptr) ? lv_display_get_screen_active(disp_) : lv_screen_active();
    lv_obj_set_style_bg_color(root_, lv_color_hex(kBgColor), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);

    // Procedural theme & ambient turn pulse background canvas (behind all widgets)
    theme_bg_obj_ = lv_obj_create(root_);
    lv_obj_set_size(theme_bg_obj_, dia_, dia_);
    lv_obj_center(theme_bg_obj_);
    lv_obj_set_style_bg_opa(theme_bg_obj_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(theme_bg_obj_, 0, 0);
    lv_obj_set_style_pad_all(theme_bg_obj_, 0, 0);
    lv_obj_remove_flag(theme_bg_obj_, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_set_user_data(theme_bg_obj_, &theme_bg_spec_);
    lv_obj_add_event_cb(theme_bg_obj_, draw_theme_bg_event_cb, LV_EVENT_DRAW_MAIN, nullptr);

    // High-contrast proxy-edit ring inside opponent arc zone
    proxy_ring_ = lv_obj_create(root_);
    const int32_t ring_sz = px_from_pct(dia_, 78.0f);
    lv_obj_set_size(proxy_ring_, ring_sz, ring_sz);
    lv_obj_center(proxy_ring_);
    lv_obj_set_style_bg_opa(proxy_ring_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(proxy_ring_, std::max<int32_t>(2, px_from_pct(dia_, 1.2f)), 0);
    lv_obj_set_style_radius(proxy_ring_, LV_RADIUS_CIRCLE, 0);
    lv_obj_remove_flag(proxy_ring_, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_add_flag(proxy_ring_, LV_OBJ_FLAG_HIDDEN);

    build_opponent_arc_widgets();
    build_main_hub_widgets();
    build_subview_modal_widgets();
    build_alert_and_overlay_widgets();
}

void CommanderUi::sync_focus_hint() {
    switch (mode_) {
        case ScreenMode::MainLife:
            engine_->set_local_focus(editing_seat_, core::FieldKind::Life);
            break;
        case ScreenMode::CmdrDamage:
            engine_->set_local_focus(editing_seat_,
                cmdr_partner_slot_ ? core::FieldKind::CmdPartner : core::FieldKind::CmdPrimary);
            break;
        case ScreenMode::Counters:
            engine_->set_local_focus(editing_seat_, selected_counter_);
            break;
        case ScreenMode::TurnDice:
            engine_->set_local_focus(engine_->turn().active_seat, core::FieldKind::Turn);
            break;
        case ScreenMode::PodQr:
        case ScreenMode::DeckSelect:
        case ScreenMode::OwnerSettings:
        case ScreenMode::NewGame:
        case ScreenMode::OtaUpdate:
        case ScreenMode::Diagnostics:
        case ScreenMode::ResumeMatch:
            engine_->set_local_focus(editing_seat_, core::FieldKind::None);
            break;
    }
}

namespace {
constexpr char kCharWheel[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789- ";
constexpr uint8_t kCharWheelLen = static_cast<uint8_t>(sizeof(kCharWheel) - 1);

int8_t step_deck_cursor(const core::DeviceOwnerConfig& cfg, int8_t cur, int16_t dir) {
    const int step = (dir >= 0) ? 1 : -1;
    int idx = cur;
    for (int tries = 0; tries < 8; ++tries) {
        idx += step;
        if (idx > static_cast<int>(core::kMaxDeckPresets) - 1) idx = -1;
        if (idx < -1) idx = static_cast<int>(core::kMaxDeckPresets) - 1;
        if (idx == -1 || cfg.decks[idx].used) {
            return static_cast<int8_t>(idx);
        }
    }
    return -1;
}
} // namespace

void CommanderUi::open_rng_overlay(uint64_t now_ms, bool touch_was_down) {
    rng_overlay_active_ = true;
    rng_overlay_start_ms_ = now_ms;
    rng_settled_ = false;
    rng_last_tumble_step_ = 0xFF;
    rng_wait_release_ = touch_was_down;
    rng_touch_down_ = false;
    last_activity_ms_ = now_ms;
}

void CommanderUi::apply_rotary_steps(int16_t steps, uint64_t now_ms) {
    if (steps == 0) {
        return;
    }
    last_activity_ms_ = now_ms;
    emit_haptic(hal::HapticEffect::DetentCrisp);

    switch (mode_) {
        case ScreenMode::MainLife:
            engine_->adjust_life(editing_seat_, steps, now_ms);
            break;
        case ScreenMode::CmdrDamage:
            engine_->adjust_cmdr_damage(editing_seat_, cmdr_src_seat_, cmdr_partner_slot_, steps, now_ms);
            break;
        case ScreenMode::Counters:
            if (selected_counter_ == core::FieldKind::Storm) {
                engine_->adjust_storm(steps, now_ms);
            } else if (selected_counter_ == core::FieldKind::Monarch) {
                if (steps != 0) engine_->toggle_monarch(editing_seat_, now_ms);
            } else if (selected_counter_ == core::FieldKind::Initiative) {
                if (steps != 0) engine_->toggle_initiative(editing_seat_, now_ms);
            } else if (selected_counter_ == core::FieldKind::CitysBlessing) {
                if (steps != 0) engine_->toggle_citys_blessing(editing_seat_, now_ms);
            } else {
                engine_->adjust_counter(editing_seat_, selected_counter_, steps, now_ms);
            }
            break;
        case ScreenMode::TurnDice:
            break;
        case ScreenMode::PodQr:
            if (editing_pin_) {
                int digits[4] = {
                    (draft_pin_ / 1000) % 10,
                    (draft_pin_ / 100) % 10,
                    (draft_pin_ / 10) % 10,
                    draft_pin_ % 10
                };
                digits[pin_digit_cursor_] = (digits[pin_digit_cursor_] + steps + 100) % 10;
                draft_pin_ = static_cast<uint16_t>(digits[0] * 1000 + digits[1] * 100 + digits[2] * 10 + digits[3]);
            }
            break;
        case ScreenMode::DeckSelect:
            deck_cursor_ = step_deck_cursor(engine_->owner_config(), deck_cursor_, steps);
            break;
        case ScreenMode::OtaUpdate:
        case ScreenMode::Diagnostics:
        case ScreenMode::ResumeMatch:
            break;
        case ScreenMode::OwnerSettings:
            if (editing_text_mode_ != 0) {
                const int w = (static_cast<int>(wheel_idx_) + steps) % kCharWheelLen;
                wheel_idx_ = static_cast<uint8_t>((w < 0) ? (w + kCharWheelLen) : w);
            }
            break;
        case ScreenMode::NewGame:
            new_game_seats_ = static_cast<uint8_t>(std::clamp<int>(
                static_cast<int>(new_game_seats_) + steps, core::kMinSeats, core::kMaxSeats));
            break;
    }
}

int CommanderUi::opponent_at_polar(float r_pct, float clock_deg) const {
    if (r_pct < 62.0f || r_pct > 105.0f) {
        return -1;
    }
    for (uint8_t i = 0; i < opp_count_; ++i) {
        const float s = opp_start_deg_[i];
        const float e = opp_end_deg_[i];
        if (s <= e) {
            if (clock_deg >= s && clock_deg <= e) return i;
        } else {
            if (clock_deg >= s || clock_deg <= e) return i;
        }
    }
    return -1;
}

int CommanderUi::dock_pill_at_polar(float r_pct, float clock_deg) const {
    if (r_pct < 55.0f || r_pct > 105.0f) {
        return -1;
    }
    if (clock_deg >= 193.0f && clock_deg <= 220.0f) return 0; // CTR
    if (clock_deg > 167.0f && clock_deg < 193.0f) return 1;  // TURN
    if (clock_deg >= 140.0f && clock_deg <= 167.0f) return 2; // POD
    return -1;
}

void CommanderUi::handle_counters_button(int hit, uint64_t now_ms) {
    if (hit == 0) {
        apply_rotary_steps(-1, now_ms);
    } else if (hit == 1) {
        apply_rotary_steps(1, now_ms);
    } else if (ctr_page_ == 0) {
        if (hit == 2) selected_counter_ = core::FieldKind::Poison;
        else if (hit == 3) selected_counter_ = core::FieldKind::Energy;
        else if (hit == 4) selected_counter_ = core::FieldKind::Experience;
        else if (hit == 5) selected_counter_ = core::FieldKind::TaxPrimary;
        else if (hit == 6) {
            selected_counter_ = core::FieldKind::Monarch;
            engine_->toggle_monarch(editing_seat_, now_ms);
        } else if (hit == 7) {
            selected_counter_ = core::FieldKind::Initiative;
            engine_->toggle_initiative(editing_seat_, now_ms);
        } else if (hit == 8) set_counter_page(1, now_ms);
        else if (hit == 9) set_screen_mode(ScreenMode::MainLife, now_ms);
    } else {
        if (hit == 2) selected_counter_ = core::FieldKind::Rad;
        else if (hit == 3) selected_counter_ = core::FieldKind::Storm;
        else if (hit == 4) selected_counter_ = core::FieldKind::RingTier;
        else if (hit == 5) selected_counter_ = core::FieldKind::TaxPartner;
        else if (hit == 6) selected_counter_ = core::FieldKind::Speed;
        else if (hit == 7) {
            selected_counter_ = core::FieldKind::CitysBlessing;
            engine_->toggle_citys_blessing(editing_seat_, now_ms);
        } else if (hit == 8) set_counter_page(0, now_ms);
        else if (hit == 9) engine_->cycle_day_night(now_ms);
        else if (hit == 10) set_screen_mode(ScreenMode::MainLife, now_ms);
    }
    sync_focus_hint();
}

void CommanderUi::handle_turn_or_newgame_button(int hit, uint64_t now_ms) {
    if (mode_ == ScreenMode::TurnDice) {
        if (hit == 0) {
            engine_->pass_turn(now_ms);
        } else if (hit == 1) {
            engine_->toggle_pause_clock(now_ms);
        } else if (hit == 2) {
            engine_->pick_random_first_player(static_cast<uint32_t>(now_ms ^ 0x5A5A5A5AULL),
                                              now_ms, engine_->home_seat());
        } else if (hit == 3) {
            engine_->trigger_rng(engine_->home_seat(), core::RngKind::D20,
                                 static_cast<uint32_t>(now_ms ^ 0x20202020ULL), now_ms);
        } else if (hit == 4) {
            engine_->trigger_rng(engine_->home_seat(), core::RngKind::D6,
                                 static_cast<uint32_t>(now_ms ^ 0x06060606ULL), now_ms);
        } else if (hit == 5) {
            engine_->trigger_rng(engine_->home_seat(), core::RngKind::Coin,
                                 static_cast<uint32_t>(now_ms ^ 0xC01DC01DULL), now_ms);
        } else if (hit == 6) {
            // Short tap rejected: requires 1.5s continuous hold
            reset_hint_until_ms_ = now_ms + kResetHoldMs;
        } else if (hit == 7) {
            set_screen_mode(ScreenMode::MainLife, now_ms);
        } else if (hit == 8) {
            set_screen_mode(ScreenMode::NewGame, now_ms);
        } else if (hit == 9) {
            const bool was_ko = engine_->is_seat_ko(editing_seat_);
            engine_->set_seat_ko(editing_seat_, !was_ko, !was_ko, now_ms);
            emit_haptic(hal::HapticEffect::AlertDouble);
        }
        return;
    }

    if (hit == 0) {
        new_game_seats_ = static_cast<uint8_t>(std::clamp<int>(
            static_cast<int>(new_game_seats_) - 1, core::kMinSeats, core::kMaxSeats));
    } else if (hit == 1) {
        new_game_seats_ = (new_game_seats_ >= core::kMaxSeats)
                              ? core::kMinSeats
                              : static_cast<uint8_t>(new_game_seats_ + 1U);
    } else if (hit == 2) {
        new_game_seats_ = static_cast<uint8_t>(std::clamp<int>(
            static_cast<int>(new_game_seats_) + 1, core::kMinSeats, core::kMaxSeats));
    } else if (hit == 3) {
        new_game_life_ = 20;
    } else if (hit == 4) {
        new_game_life_ = 25;
    } else if (hit == 5) {
        new_game_life_ = 30;
    } else if (hit == 6) {
        new_game_life_ = 40;
    } else if (hit == 7) {
        engine_->reset_new_game(new_game_seats_, new_game_life_, now_ms);
        emit_haptic(hal::HapticEffect::AlertDouble);
        set_screen_mode(ScreenMode::MainLife, now_ms);
    } else if (hit == 8) {
        set_screen_mode(ScreenMode::TurnDice, now_ms);
    }
}

void CommanderUi::handle_pod_or_deck_button(int hit, uint64_t now_ms) {
    if (mode_ == ScreenMode::DeckSelect) {
        if (hit == 0) {
            deck_cursor_ = step_deck_cursor(engine_->owner_config(), deck_cursor_, -1);
        } else if (hit == 1) {
            deck_cursor_ = step_deck_cursor(engine_->owner_config(), deck_cursor_, 1);
        } else if (hit == 2) {
            (void)engine_->select_active_deck(deck_cursor_, now_ms, true);
            emit_haptic(hal::HapticEffect::CommitBump);
            set_screen_mode(ScreenMode::MainLife, now_ms);
        } else if (hit == 3) {
            set_screen_mode(ScreenMode::PodQr, now_ms);
        }
        return;
    }

    if (editing_pin_) {
        if (hit == 0) {
            pin_digit_cursor_ = static_cast<uint8_t>((pin_digit_cursor_ + 3U) % 4U);
        } else if (hit == 1) {
            apply_rotary_steps(-1, now_ms);
        } else if (hit == 2) {
            apply_rotary_steps(1, now_ms);
        } else if (hit == 3) {
            pin_digit_cursor_ = static_cast<uint8_t>((pin_digit_cursor_ + 1U) % 4U);
        } else if (hit == 4) {
            draft_pin_ = engine_->find_available_pod_id(
                static_cast<uint32_t>(now_ms ^ 0xF1AD0001ULL), now_ms);
            emit_haptic(hal::HapticEffect::CommitBump);
        } else if (hit == 5) {
            draft_pin_ = 0;
            engine_->set_pod_id(0, now_ms);
            if (nvs_ != nullptr) {
                nvs_->save_pod_pin(0);
            }
            editing_pin_ = false;
        } else if (hit == 6) {
            engine_->set_pod_id(draft_pin_, now_ms);
            if (nvs_ != nullptr) {
                nvs_->save_pod_pin(draft_pin_);
            }
            editing_pin_ = false;
            emit_haptic(hal::HapticEffect::CommitBump);
        } else if (hit == 7) {
            draft_pin_ = engine_->pod_id();
            editing_pin_ = false;
        }
        return;
    }

    if (hit == 0) {
        editing_pin_ = true;
        pin_digit_cursor_ = 0;
        draft_pin_ = engine_->pod_id();
    } else if (hit == 1) {
        set_screen_mode(ScreenMode::DeckSelect, now_ms);
    } else if (hit == 2) {
        set_screen_mode(ScreenMode::OwnerSettings, now_ms);
    } else if (hit == 3) {
        set_screen_mode(ScreenMode::MainLife, now_ms);
    }
}

void CommanderUi::handle_owner_settings_button(int hit, uint64_t now_ms) {
    if (settings_page_ == 0) {
        if (editing_text_mode_ != 0) {
            const size_t max_len = (editing_text_mode_ == 1) ? 12U : 4U;
            if (hit == 0) {
                wheel_idx_ = (wheel_idx_ == 0) ? (kCharWheelLen - 1U) : static_cast<uint8_t>(wheel_idx_ - 1U);
            } else if (hit == 1) {
                const size_t len = std::strlen(text_draft_);
                if (len < max_len) {
                    text_draft_[len] = kCharWheel[wheel_idx_];
                    text_draft_[len + 1] = '\0';
                }
            } else if (hit == 2) {
                wheel_idx_ = static_cast<uint8_t>((wheel_idx_ + 1U) % kCharWheelLen);
            } else if (hit == 3) {
                const size_t len = std::strlen(text_draft_);
                if (len > 0) text_draft_[len - 1] = '\0';
            } else if (hit == 4) {
                core::DeviceOwnerConfig cfg = engine_->owner_config();
                if (editing_text_mode_ == 1) {
                    core::sanitize_ascii_field(text_draft_, cfg.nickname, 12, false);
                    cfg.arc_tag[0] = '\0';
                } else {
                    core::sanitize_ascii_field(text_draft_, cfg.arc_tag, 4, true);
                }
                engine_->set_owner_config(cfg, now_ms, true);
                editing_text_mode_ = 0;
            }
            return;
        }
        core::DeviceOwnerConfig cfg = engine_->owner_config();
        if (hit == 0) {
            editing_text_mode_ = 1;
            std::snprintf(text_draft_, sizeof(text_draft_), "%s", cfg.nickname);
            wheel_idx_ = 0;
        } else if (hit == 1) {
            editing_text_mode_ = 2;
            std::snprintf(text_draft_, sizeof(text_draft_), "%s", cfg.arc_tag);
            wheel_idx_ = 0;
        } else if (hit == 2) {
            cfg.preferred_color_id = (cfg.preferred_color_id == core::kAutoColorId)
                                         ? 0U
                                         : ((cfg.preferred_color_id + 1U >= core::kMaxPaletteColors)
                                                ? core::kAutoColorId
                                                : static_cast<uint8_t>(cfg.preferred_color_id + 1U));
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 3) {
            const uint8_t nxt = static_cast<uint8_t>((static_cast<uint8_t>(cfg.theme.style) + 1U) % 3U);
            cfg.theme.style = static_cast<core::ThemeStyle>(nxt);
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 4) {
            cfg.theme.ambient_turn_pulse = !cfg.theme.ambient_turn_pulse;
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 5) {
            settings_page_ = 1;
        } else if (hit == 6) {
            set_screen_mode(ScreenMode::MainLife, now_ms);
        }
        return;
    }

    if (settings_page_ == 1) {
        core::DeviceOwnerConfig cfg = engine_->owner_config();
        if (hit == 0) {
            const uint8_t nxt = static_cast<uint8_t>((static_cast<uint8_t>(cfg.hw.rotation) + 1U) % 4U);
            cfg.hw.rotation = static_cast<core::ScreenRotation>(nxt);
            engine_->set_owner_config(cfg, now_ms, true);
            rotation_changed_ = true;
            last_rot_ = cfg.hw.rotation;
            if (root_ != nullptr) lv_obj_invalidate(root_);
        } else if (hit == 1) {
            const uint16_t cur = cfg.hw.dim.dim_timeout_sec;
            cfg.hw.dim.dim_timeout_sec = (cur == 0) ? 30U : ((cur <= 30U) ? 60U : ((cur <= 60U) ? 120U : 0U));
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 2) {
            const uint8_t nxt = static_cast<uint8_t>((static_cast<uint8_t>(cfg.hw.haptic_level) + 1U) % 3U);
            cfg.hw.haptic_level = static_cast<core::HapticLevel>(nxt);
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 3) {
            cfg.hw.turn_alert_haptic = !cfg.hw.turn_alert_haptic;
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 4) {
            cfg.hw.rotary.invert_direction = !cfg.hw.rotary.invert_direction;
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 5) {
            cfg.hw.rotary.fast_spin_accel = !cfg.hw.rotary.fast_spin_accel;
            engine_->set_owner_config(cfg, now_ms, true);
        } else if (hit == 6) {
            settings_page_ = 0;
        } else if (hit == 7) {
            settings_page_ = 2;
            phone_setup_mode_ = true;
        } else if (hit == 8) {
            set_screen_mode(ScreenMode::Diagnostics, now_ms);
        } else if (hit == 9) {
            req_ota_check_ = true;
            set_screen_mode(ScreenMode::OtaUpdate, now_ms);
        } else if (hit == 10) {
            set_screen_mode(ScreenMode::MainLife, now_ms);
        }
        return;
    }

    if (hit == 0) {
        phone_setup_mode_ = false;
        settings_page_ = 1;
    }
}

void CommanderUi::handle_ota_or_diag_button(int hit, uint64_t now_ms) {
    if (mode_ == ScreenMode::OtaUpdate) {
        if (hit == 0) {
            if (ota_status_.status == core::OtaCheckStatus::UpdateAvailable) {
                req_ota_install_ = true;
            } else {
                req_ota_check_ = true;
            }
        } else if (hit == 1) {
            set_screen_mode(ScreenMode::OwnerSettings, now_ms);
        }
        return;
    }

    core::DeviceOwnerConfig cfg = engine_->owner_config();
    if (hit == 0 || hit == 1) {
        const int32_t step = (hit == 0) ? -10 : 10;
        cfg.hw.adc_trim_mv = static_cast<int16_t>(
            std::clamp<int32_t>(static_cast<int32_t>(cfg.hw.adc_trim_mv) + step, -300, 300));
        engine_->set_owner_config(cfg, now_ms, true);
        hal_->set_battery_trim_mv(cfg.hw.adc_trim_mv);
    } else if (hit == 2) {
        static constexpr hal::HapticEffect kEffects[3] = {
            hal::HapticEffect::TickLight,
            hal::HapticEffect::DetentCrisp,
            hal::HapticEffect::AlertDouble
        };
        hal_->play_haptic(kEffects[diag_hap_idx_ % 3U]);
        diag_hap_idx_ = static_cast<uint8_t>((diag_hap_idx_ + 1U) % 3U);
    } else if (hit == 3) {
        static constexpr uint8_t kBlLevels[3] = {15U, 50U, 100U};
        diag_bl_idx_ = static_cast<uint8_t>((diag_bl_idx_ + 1U) % 3U);
        set_backlight_if_changed(kBlLevels[diag_bl_idx_]);
    } else if (hit == 4) {
        set_backlight_if_changed(cfg.hw.dim.active_brightness_pct);
        set_screen_mode(ScreenMode::OwnerSettings, now_ms);
        settings_page_ = 1;
    }
}

void CommanderUi::handle_subview_button_press(int32_t x, int32_t y, uint64_t now_ms) {
    last_activity_ms_ = now_ms;
    int hit = -1;
    for (uint8_t i = 0; i < active_sub_btns_; ++i) {
        if (point_in_obj(sub_btns_[i], x, y)) {
            hit = i;
            break;
        }
    }

    if (hit < 0) {
        if (!hal_->capabilities().has_rotary_encoder) {
            if (mode_ == ScreenMode::CmdrDamage || mode_ == ScreenMode::Counters) {
                const int16_t step = (x < cx_) ? -1 : 1;
                apply_rotary_steps(step, now_ms);
                return;
            }
        }
        const float dx = static_cast<float>(x - cx_);
        const float dy = static_cast<float>(y - cy_);
        const float r_pct = (std::sqrt(dx * dx + dy * dy) * 200.0f) / static_cast<float>(dia_);
        if (r_pct > 78.0f) {
            set_screen_mode(ScreenMode::MainLife, now_ms);
        }
        return;
    }

    emit_haptic(hal::HapticEffect::TickLight);

    switch (mode_) {
        case ScreenMode::CmdrDamage:
            if (hit == 0) apply_rotary_steps(-1, now_ms);
            else if (hit == 1) apply_rotary_steps(1, now_ms);
            else if (hit == 2) {
                if (!engine_->seat_counters(editing_seat_).has_partner) {
                    engine_->set_partner(editing_seat_, true, now_ms);
                }
                cmdr_partner_slot_ = !cmdr_partner_slot_;
                sync_focus_hint();
            } else if (hit == 3) {
                engine_->toggle_auto_cmdr_life(editing_seat_, now_ms);
            } else if (hit == 4) {
                set_screen_mode(ScreenMode::MainLife, now_ms);
            }
            break;
        case ScreenMode::Counters:
            handle_counters_button(hit, now_ms);
            break;
        case ScreenMode::TurnDice:
        case ScreenMode::NewGame:
            handle_turn_or_newgame_button(hit, now_ms);
            break;
        case ScreenMode::PodQr:
        case ScreenMode::DeckSelect:
            handle_pod_or_deck_button(hit, now_ms);
            break;
        case ScreenMode::OwnerSettings:
            handle_owner_settings_button(hit, now_ms);
            break;
        case ScreenMode::OtaUpdate:
        case ScreenMode::Diagnostics:
            handle_ota_or_diag_button(hit, now_ms);
            break;
        case ScreenMode::ResumeMatch:
            if (hit == 0) trigger_resume_accept(now_ms);
            else if (hit == 1) trigger_resume_new_game(now_ms);
            break;
        default:
            break;
    }
}

void CommanderUi::handle_touch_tap(int32_t x, int32_t y, uint64_t now_ms) {
    last_activity_ms_ = now_ms;

    // Dock is hidden while modals are active so touch goes straight to modal/backdrop
    if (mode_ != ScreenMode::MainLife) {
        handle_subview_button_press(x, y, now_ms);
        return;
    }

    if (point_in_obj(ko_confirm_btn_, x, y)) {
        trigger_lethal_confirm(now_ms);
        return;
    }
    if (point_in_obj(ko_alive_btn_, x, y)) {
        trigger_lethal_still_alive(now_ms);
        return;
    }
    if (point_in_obj(proxy_ko_btn_, x, y)) {
        const bool was_ko = engine_->is_seat_ko(editing_seat_);
        engine_->set_seat_ko(editing_seat_, !was_ko, !was_ko, now_ms);
        emit_haptic(hal::HapticEffect::AlertDouble);
        return;
    }
    if (point_in_obj(alert_pill_, x, y) && alert_is_mismatch_) {
        emit_haptic(hal::HapticEffect::TickLight);
        set_screen_mode(ScreenMode::OtaUpdate, now_ms);
        return;
    }

    const float dx = static_cast<float>(x - cx_);
    const float dy = static_cast<float>(y - cy_);
    const float r_pct = (std::sqrt(dx * dx + dy * dy) * 200.0f) / static_cast<float>(dia_);
    const float clock_deg = xy_to_clock_deg(cx_, cy_, x, y);

    const int dock = dock_pill_at_polar(r_pct, clock_deg);
    if (dock == 0) {
        set_screen_mode(ScreenMode::Counters, now_ms);
        return;
    }
    if (dock == 1) {
        set_screen_mode(ScreenMode::TurnDice, now_ms);
        return;
    }
    if (dock == 2) {
        set_screen_mode(ScreenMode::PodQr, now_ms);
        return;
    }

    const int opp = opponent_at_polar(r_pct, clock_deg);
    if (opp >= 0) {
        cmdr_src_seat_ = opp_seats_[opp];
        cmdr_partner_slot_ = false;
        hal_->play_haptic(hal::HapticEffect::TickLight);
        set_screen_mode(ScreenMode::CmdrDamage, now_ms);
        return;
    }

    if (r_pct < 62.0f) {
        if (!hal_->capabilities().has_rotary_encoder) {
            const int16_t step = (x < cx_) ? -1 : 1;
            apply_rotary_steps(step, now_ms);
        } else if (editing_seat_ != engine_->home_seat()) {
            editing_seat_ = engine_->home_seat();
            sync_focus_hint();
            emit_haptic(hal::HapticEffect::TickLight);
        }
    }
}

void CommanderUi::handle_touch_long_press(int32_t x, int32_t y, uint64_t now_ms) {
    last_activity_ms_ = now_ms;
    const float dx = static_cast<float>(x - cx_);
    const float dy = static_cast<float>(y - cy_);
    const float r_pct = (std::sqrt(dx * dx + dy * dy) * 200.0f) / static_cast<float>(dia_);
    const float clock_deg = xy_to_clock_deg(cx_, cy_, x, y);

    if (mode_ == ScreenMode::MainLife) {
        const int opp = opponent_at_polar(r_pct, clock_deg);
        if (opp >= 0) {
            editing_seat_ = opp_seats_[opp];
            sync_focus_hint();
            emit_haptic(hal::HapticEffect::CommitBump);
        } else if (r_pct < 62.0f && editing_seat_ != engine_->home_seat()) {
            editing_seat_ = engine_->home_seat();
            sync_focus_hint();
            emit_haptic(hal::HapticEffect::TickLight);
        }
    }
}

bool CommanderUi::handle_rng_overlay_input(const hal::InputSnapshot& in, int32_t tx, int32_t ty,
                                           uint64_t now_ms) {
    if (!rng_overlay_active_) {
        return false;
    }
    if (in.encoder_delta != 0) {
        rng_overlay_active_ = false;
        rng_touch_down_ = false;
        last_activity_ms_ = now_ms;
        emit_haptic(hal::HapticEffect::TickLight);
        return true;
    }
    if (in.button_pressed && !prev_button_pressed_) {
        prev_button_pressed_ = true;
        rng_overlay_active_ = false;
        rng_touch_down_ = false;
        last_activity_ms_ = now_ms;
        emit_haptic(hal::HapticEffect::TickLight);
        return true;
    }
    prev_button_pressed_ = in.button_pressed;

    if (rng_wait_release_) {
        if (!in.touch_pressed) {
            rng_wait_release_ = false;
        }
        return true;
    }
    if (in.touch_pressed) {
        if (!rng_touch_down_) {
            rng_touch_down_ = true;
            rng_press_x_ = tx;
            rng_press_y_ = ty;
        }
    } else if (rng_touch_down_) {
        rng_touch_down_ = false;
        touch_state_ = TouchGestureState::Idle;
        last_activity_ms_ = now_ms;
        if (point_in_obj(rng_again_btn_, rng_press_x_, rng_press_y_)) {
            const core::RngKind again_kind = engine_->table_rng().kind;
            if (again_kind != core::RngKind::None) {
                engine_->trigger_rng(engine_->home_seat(), again_kind,
                                     static_cast<uint32_t>(now_ms ^ 0xA9A1A9A1ULL), now_ms);
                last_seen_rng_stamp_ = engine_->table_rng().stamp;
                open_rng_overlay(now_ms, false);
                emit_haptic(hal::HapticEffect::TickLight);
            }
        } else {
            rng_overlay_active_ = false;
            emit_haptic(hal::HapticEffect::TickLight);
        }
    }
    return true;
}

void CommanderUi::handle_bezel_button(const hal::InputSnapshot& in, uint64_t now_ms) {
    if (in.button_pressed && !prev_button_pressed_) {
        last_activity_ms_ = now_ms;
        if (mode_ == ScreenMode::Counters) {
            switch (selected_counter_) {
                case core::FieldKind::Poison: selected_counter_ = core::FieldKind::Energy; break;
                case core::FieldKind::Energy: selected_counter_ = core::FieldKind::Experience; break;
                case core::FieldKind::Experience: selected_counter_ = core::FieldKind::TaxPrimary; break;
                case core::FieldKind::TaxPrimary:
                    ctr_page_ = 1;
                    selected_counter_ = core::FieldKind::Rad;
                    break;
                case core::FieldKind::Rad: selected_counter_ = core::FieldKind::Storm; break;
                case core::FieldKind::Storm: selected_counter_ = core::FieldKind::RingTier; break;
                case core::FieldKind::RingTier: selected_counter_ = core::FieldKind::TaxPartner; break;
                case core::FieldKind::TaxPartner: selected_counter_ = core::FieldKind::Speed; break;
                default:
                    ctr_page_ = 0;
                    selected_counter_ = core::FieldKind::Poison;
                    break;
            }
            sync_focus_hint();
        } else if (mode_ != ScreenMode::MainLife || editing_seat_ != engine_->home_seat()) {
            editing_seat_ = engine_->home_seat();
            set_screen_mode(ScreenMode::MainLife, now_ms);
        }
        hal_->play_haptic(hal::HapticEffect::TickLight);
    }
    prev_button_pressed_ = in.button_pressed;
}

void CommanderUi::handle_touch_gesture(const hal::InputSnapshot& in, int32_t tx, int32_t ty, uint64_t now_ms) {
    const float dx_c = static_cast<float>(tx - cx_);
    const float dy_c = static_cast<float>(ty - cy_);
    const float r_pct = (std::sqrt(dx_c * dx_c + dy_c * dy_c) * 200.0f) / static_cast<float>(dia_);

    if (!in.touch_pressed) {
        if (touch_state_ == TouchGestureState::Pressed && !long_press_fired_) {
            const float mv_dx = static_cast<float>(tx - press_x_);
            const float mv_dy = static_cast<float>(ty - press_y_);
            const float travel_pct = (std::sqrt(mv_dx * mv_dx + mv_dy * mv_dy) * 100.0f) / static_cast<float>(dia_);
            if (travel_pct < 4.0f) {
                handle_touch_tap(press_x_, press_y_, now_ms);
                const auto& r_after = engine_->table_rng();
                if (r_after.stamp != last_seen_rng_stamp_) {
                    last_seen_rng_stamp_ = r_after.stamp;
                    if (r_after.kind != core::RngKind::None) {
                        open_rng_overlay(now_ms, false);
                    }
                }
            }
        }
        holding_reset_ = false;
        touch_state_ = TouchGestureState::Idle;
        return;
    }

    if (touch_state_ == TouchGestureState::Idle) {
        touch_state_ = TouchGestureState::Pressed;
        press_x_ = tx;
        press_y_ = ty;
        press_ms_ = now_ms;
        long_press_fired_ = false;
        holding_reset_ = (mode_ == ScreenMode::TurnDice && point_in_obj(sub_btns_[6], tx, ty));
        scrub_last_deg_ = xy_to_clock_deg(cx_, cy_, tx, ty);
        scrub_accum_deg_ = 0.0f;
    } else if (touch_state_ == TouchGestureState::Pressed) {
        const float mv_dx = static_cast<float>(tx - press_x_);
        const float mv_dy = static_cast<float>(ty - press_y_);
        const float travel_pct = (std::sqrt(mv_dx * mv_dx + mv_dy * mv_dy) * 100.0f) / static_cast<float>(dia_);

        if (holding_reset_) {
            last_activity_ms_ = now_ms;
            if (!point_in_obj(sub_btns_[6], tx, ty)) {
                holding_reset_ = false;
            } else if (!long_press_fired_ && (now_ms - press_ms_) >= kResetHoldMs) {
                long_press_fired_ = true;
                holding_reset_ = false;
                engine_->reset_new_game(engine_->seat_count(), engine_->table_config().starting_life, now_ms);
                emit_haptic(hal::HapticEffect::AlertDouble);
                set_screen_mode(ScreenMode::MainLife, now_ms);
            }
        } else if (!hal_->capabilities().has_rotary_encoder && r_pct >= 35.0f && travel_pct > 4.0f) {
            touch_state_ = TouchGestureState::ScrubActive;
        } else if (!long_press_fired_ && travel_pct < 3.5f && (now_ms - press_ms_) >= 450ULL) {
            long_press_fired_ = true;
            handle_touch_long_press(press_x_, press_y_, now_ms);
        }
    }

    if (touch_state_ == TouchGestureState::ScrubActive) {
        const float cur_deg = xy_to_clock_deg(cx_, cy_, tx, ty);
        const float dd = angle_diff_deg(cur_deg, scrub_last_deg_);
        scrub_last_deg_ = cur_deg;
        scrub_accum_deg_ += dd;
        constexpr float kDegPerStep = 16.0f;
        while (scrub_accum_deg_ >= kDegPerStep) {
            apply_rotary_steps(1, now_ms);
            scrub_accum_deg_ -= kDegPerStep;
        }
        while (scrub_accum_deg_ <= -kDegPerStep) {
            apply_rotary_steps(-1, now_ms);
            scrub_accum_deg_ += kDegPerStep;
        }
    }
}

void CommanderUi::update_idle_auto_revert(uint64_t now_ms) {
    const bool ota_busy = (mode_ == ScreenMode::OtaUpdate) &&
                          (ota_status_.status == core::OtaCheckStatus::Checking ||
                           ota_status_.status == core::OtaCheckStatus::Downloading ||
                           ota_status_.status == core::OtaCheckStatus::Verifying);
    const bool pin_screen = (mode_ == ScreenMode::ResumeMatch || mode_ == ScreenMode::Diagnostics);
    const uint64_t timeout = (phone_setup_mode_ || editing_text_mode_ != 0 || ota_busy || pin_screen)
                                 ? 120000ULL
                                 : ((mode_ == ScreenMode::PodQr || mode_ == ScreenMode::DeckSelect ||
                                     mode_ == ScreenMode::OwnerSettings || mode_ == ScreenMode::NewGame ||
                                     mode_ == ScreenMode::OtaUpdate)
                                        ? core::kQrIdleRevertMs
                                        : core::kIdleRevertMs);
    if (!ota_busy && !pin_screen && (mode_ != ScreenMode::MainLife || editing_seat_ != engine_->home_seat()) &&
        (now_ms - last_activity_ms_) >= timeout) {
        editing_seat_ = engine_->home_seat();
        mode_ = ScreenMode::MainLife;
        editing_pin_ = false;
        editing_text_mode_ = 0;
        phone_setup_mode_ = false;
        holding_reset_ = false;
        sync_focus_hint();
    }
}

void CommanderUi::handle_input(uint64_t now_ms) {
    const hal::InputSnapshot in = hal_->poll_input();
    const auto& caps = hal_->capabilities();
    const auto& hw = engine_->owner_config().hw;

    int32_t tx = static_cast<int32_t>(in.touch_x);
    int32_t ty = static_cast<int32_t>(in.touch_y);
    map_touch_to_logical(hw.rotation, caps.screen_width, caps.screen_height,
                         in.touch_x, in.touch_y, tx, ty);
    if (in.touch_pressed) {
        last_raw_tx_ = static_cast<int32_t>(in.touch_x);
        last_raw_ty_ = static_cast<int32_t>(in.touch_y);
        last_rot_tx_ = tx;
        last_rot_ty_ = ty;
    }

    const bool touch_down_edge = in.touch_pressed && !prev_touch_pressed_;
    const bool btn_down_edge = in.button_pressed && !prev_button_pressed_;
    prev_touch_pressed_ = in.touch_pressed;

    if (wake_swallow_touch_) {
        if (!in.touch_pressed) {
            wake_swallow_touch_ = false;
            touch_state_ = TouchGestureState::Idle;
        }
        prev_button_pressed_ = in.button_pressed;
        return;
    }

    if (is_dimmed_) {
        if (in.encoder_delta != 0 || touch_down_edge || btn_down_edge) {
            is_dimmed_ = false;
            last_activity_ms_ = now_ms;
            set_backlight_if_changed(hw.dim.active_brightness_pct);
            if (in.touch_pressed) {
                wake_swallow_touch_ = true;
                touch_state_ = TouchGestureState::Idle;
            }
        }
        prev_button_pressed_ = in.button_pressed;
        return;
    }

    if (hw.dim.dim_timeout_sec > 0 &&
        !in.touch_pressed && in.encoder_delta == 0 && !in.button_pressed &&
        !rng_overlay_active_ &&
        (now_ms - last_activity_ms_) >= static_cast<uint64_t>(hw.dim.dim_timeout_sec) * 1000ULL) {
        is_dimmed_ = true;
        set_backlight_if_changed(hw.dim.dim_brightness_pct);
        prev_button_pressed_ = in.button_pressed;
        return;
    }

    // Check for newly arrived RNG sync/trigger before processing inputs
    if (engine_->game_epoch() != last_seen_rng_epoch_) {
        if (last_seen_rng_epoch_ == 0 || engine_->table_rng().stamp == 0) {
            last_seen_rng_epoch_ = engine_->game_epoch();
            last_seen_rng_stamp_ = engine_->table_rng().stamp;
        } else {
            last_seen_rng_epoch_ = engine_->game_epoch();
        }
    }
    const auto& rng = engine_->table_rng();
    if (rng.stamp != last_seen_rng_stamp_) {
        last_seen_rng_stamp_ = rng.stamp;
        if (rng.kind != core::RngKind::None) {
            open_rng_overlay(now_ms, in.touch_pressed);
        }
    }

    if (handle_rng_overlay_input(in, tx, ty, now_ms)) {
        return;
    }

    // Consume inputs to dismiss Victory overlay when open on top layer
    if (engine_->is_victory_active()) {
        if (in.encoder_delta != 0 || touch_down_edge || btn_down_edge) {
            engine_->dismiss_victory();
            last_activity_ms_ = now_ms;
            emit_haptic(hal::HapticEffect::TickLight);
            if (in.touch_pressed) {
                wake_swallow_touch_ = true;
                touch_state_ = TouchGestureState::Idle;
            }
            prev_button_pressed_ = in.button_pressed;
            return;
        }
    }

    if (in.encoder_delta != 0) {
        const int16_t raw_steps = hw.rotary.invert_direction
                                      ? static_cast<int16_t>(-in.encoder_delta)
                                      : in.encoder_delta;
        int16_t steps = raw_steps;
        if (hw.rotary.fast_spin_accel &&
            (mode_ == ScreenMode::MainLife || mode_ == ScreenMode::CmdrDamage || mode_ == ScreenMode::Counters)) {
            if (has_prev_detent_ && (now_ms - last_detent_ms_) < 35ULL) {
                steps = static_cast<int16_t>(raw_steps * 5);
            }
        }
        has_prev_detent_ = true;
        last_detent_ms_ = now_ms;
        apply_rotary_steps(steps, now_ms);
    }

    handle_bezel_button(in, now_ms);
    handle_touch_gesture(in, tx, ty, now_ms);
    update_idle_auto_revert(now_ms);
}

void CommanderUi::refresh_opponent_arcs(uint64_t now_ms) {
    const uint8_t sc = engine_->seat_count();
    opp_count_ = 0;
    for (uint8_t offset = 1; offset < sc && opp_count_ < kMaxOpponents; ++offset) {
        opp_seats_[opp_count_++] = static_cast<uint8_t>((editing_seat_ + offset) % sc);
    }

    constexpr float kSpanStartClock = 215.0f;
    constexpr float kTotalSpan = 290.0f;
    constexpr float kGapDeg = 6.0f;
    const float slot_span = (opp_count_ > 0)
                                ? ((kTotalSpan - kGapDeg * static_cast<float>(opp_count_ - 1)) / static_cast<float>(opp_count_))
                                : kTotalSpan;
    const float label_r = static_cast<float>(px_from_pct(dia_, dia_ <= 240 ? 30.0f : 33.5f));
    const float dot_r = static_cast<float>(px_from_pct(dia_, 44.5f));
    const int32_t base_arc_w = std::max<int32_t>(6, px_from_pct(dia_, 5.5f));
    const int32_t active_arc_w = base_arc_w + std::max<int32_t>(2, base_arc_w / 3);
    const int32_t max_side_dx = px_from_pct(dia_, 38.0f);

    for (uint8_t i = 0; i < kMaxOpponents; ++i) {
        if (i >= opp_count_) {
            set_hidden(opp_arcs_[i], true);
            set_hidden(opp_labels_[i], true);
            set_hidden(opp_edit_dots_[i], true);
            continue;
        }
        set_hidden(opp_arcs_[i], false);
        set_hidden(opp_labels_[i], mode_ != ScreenMode::MainLife);

        const uint8_t seat = opp_seats_[i];
        const float s_clock = std::fmod(kSpanStartClock + static_cast<float>(i) * (slot_span + kGapDeg), 360.0f);
        const float e_clock = std::fmod(s_clock + slot_span, 360.0f);
        const float mid_clock = std::fmod(s_clock + slot_span * 0.5f, 360.0f);
        opp_start_deg_[i] = s_clock;
        opp_end_deg_[i] = e_clock;

        auto to_lv_deg = [](float cdeg) -> int32_t {
            float d = cdeg - 90.0f;
            if (d < 0.0f) d += 360.0f;
            return static_cast<int32_t>(std::lround(d));
        };
        const uint16_t lv_s = static_cast<uint16_t>(to_lv_deg(s_clock));
        const uint16_t lv_e = static_cast<uint16_t>(to_lv_deg(e_clock));
        if (static_cast<uint16_t>(lv_arc_get_bg_angle_start(opp_arcs_[i])) != lv_s ||
            static_cast<uint16_t>(lv_arc_get_bg_angle_end(opp_arcs_[i])) != lv_e) {
            lv_arc_set_bg_angles(opp_arcs_[i], lv_s, lv_e);
            lv_arc_set_angles(opp_arcs_[i], lv_s, lv_e);
        }

        // Keep seat's unique hue; dim KO'd seats; show active turn via thicker arc stroke & label highlight
        const bool is_ko = engine_->is_seat_ko(seat);
        const bool is_turn = (!is_ko && engine_->turn().active_seat == seat);
        const uint32_t col = is_ko
                                 ? 0x334155U
                                 : (engine_->is_seat_eliminated(seat)
                                        ? kDangerColor
                                        : engine_->effective_seat_color_hex(seat));
        const lv_color_t want_col = lv_color_hex(col);
        if (!lv_color_eq(lv_obj_get_style_arc_color(opp_arcs_[i], LV_PART_INDICATOR), want_col)) {
            lv_obj_set_style_arc_color(opp_arcs_[i], want_col, LV_PART_INDICATOR);
        }
        const int32_t want_w = is_turn ? active_arc_w : base_arc_w;
        if (lv_obj_get_style_arc_width(opp_arcs_[i], LV_PART_INDICATOR) != want_w) {
            lv_obj_set_style_arc_width(opp_arcs_[i], want_w, LV_PART_INDICATOR);
        }

        const lv_color_t lbl_col = lv_color_hex(is_ko ? 0x64748BU : (is_turn ? kGoldColor : 0xF8FAFCU));
        if (!lv_color_eq(lv_obj_get_style_text_color(opp_labels_[i], 0), lbl_col)) {
            lv_obj_set_style_text_color(opp_labels_[i], lbl_col, 0);
        }

        const int16_t life_val = engine_->seat_life_display(seat, now_ms);
        const uint16_t cmd_from_opp = engine_->total_cmd_damage(editing_seat_, seat);
        char tag[8]{};
        format_seat_tag(seat, tag, sizeof(tag));
        char buf[28];
        const char* pfx = is_turn ? "*" : "";
        if (is_ko) {
            std::snprintf(buf, sizeof(buf), "%s:KO", tag);
        } else if (cmd_from_opp > 0) {
            std::snprintf(buf, sizeof(buf), "%s%s:%d\nC%u", pfx, tag, life_val, cmd_from_opp);
        } else {
            std::snprintf(buf, sizeof(buf), "%s%s:%d", pfx, tag, life_val);
        }
        const char* prev_lbl = lv_label_get_text(opp_labels_[i]);
        if (prev_lbl == nullptr || std::strcmp(prev_lbl, buf) != 0) {
            lv_label_set_text(opp_labels_[i], buf);
            lv_obj_set_style_text_align(opp_labels_[i], LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_update_layout(opp_labels_[i]);
            const int32_t lw = lv_obj_get_width(opp_labels_[i]);
            const int32_t lh = lv_obj_get_height(opp_labels_[i]);
            int32_t lx = 0;
            int32_t ly = 0;
            polar_to_xy(cx_, cy_, label_r, mid_clock, lx, ly);
            lx = std::clamp(lx, cx_ - max_side_dx + lw / 2, cx_ + max_side_dx - lw / 2);
            lv_obj_set_pos(opp_labels_[i], lx - lw / 2, ly - lh / 2);
        }

        if (engine_->is_seat_remotely_edited(seat, now_ms)) {
            int32_t dx = 0;
            int32_t dy = 0;
            polar_to_xy(cx_, cy_, dot_r, mid_clock, dx, dy);
            const int32_t dsz = lv_obj_get_width(opp_edit_dots_[i]);
            lv_obj_set_pos(opp_edit_dots_[i], dx - dsz / 2, dy - dsz / 2);
            set_hidden(opp_edit_dots_[i], false);
        } else {
            set_hidden(opp_edit_dots_[i], true);
        }
    }
}

void CommanderUi::refresh_main_alerts(uint64_t now_ms) {
    const bool is_proxy = (editing_seat_ != engine_->home_seat());
    const bool is_ko_seat = engine_->is_seat_ko(editing_seat_);
    const bool show_ko_prompt = (mode_ == ScreenMode::MainLife) &&
                                engine_->seat_needs_lethal_prompt(editing_seat_, now_ms);
    const bool show_proxy_ko = (mode_ == ScreenMode::MainLife) && !show_ko_prompt && (is_proxy || is_ko_seat);
    set_hidden(ko_banner_, !show_ko_prompt);
    set_hidden(proxy_ko_btn_, !show_proxy_ko);
    if (show_proxy_ko) {
        if (is_ko_seat) {
            set_bg_and_border(proxy_ko_btn_, 0x15803DU, 0x4ADE80U);
            set_label_if_changed(proxy_ko_lbl_, "REVIVE");
        } else {
            set_bg_and_border(proxy_ko_btn_, 0x7F1D1DU, kDangerColor);
            set_label_if_changed(proxy_ko_lbl_, "SCOOP");
        }
    }
    set_hidden(chips_row_, show_ko_prompt || show_proxy_ko);

    const auto& pm = engine_->protocol_mismatch();
    const bool show_mismatch = (mode_ == ScreenMode::MainLife || mode_ == ScreenMode::PodQr) &&
                               pm.active && !pm.dismissed;
    const bool show_low_bat = !show_mismatch && (mode_ == ScreenMode::MainLife) &&
                              hal_->capabilities().has_battery_monitor && (hal_->battery_percent() <= 3U);
    if (show_mismatch) {
        alert_is_mismatch_ = true;
        char abuf[32];
        std::snprintf(abuf, sizeof(abuf), "FW VER v%u/v%u", static_cast<unsigned>(pm.remote_ver), 1U);
        set_bg_and_border(alert_pill_, 0x451A03U, 0xF59E0BU);
        set_label_if_changed(alert_lbl_, abuf);
        set_hidden(alert_pill_, false);
    } else if (show_low_bat) {
        alert_is_mismatch_ = false;
        char abuf[16];
        std::snprintf(abuf, sizeof(abuf), "BAT %u%%", static_cast<unsigned>(hal_->battery_percent()));
        set_bg_and_border(alert_pill_, 0x7F1D1DU, kDangerColor);
        set_label_if_changed(alert_lbl_, abuf);
        set_hidden(alert_pill_, false);
    } else {
        alert_is_mismatch_ = false;
        set_hidden(alert_pill_, true);
    }
}

void CommanderUi::refresh_main_chips() {
    HomeChipItem items[14]{};
    uint8_t nitems = 0;
    auto push_chip = [&](VectorIconKind icon, uint32_t fg, uint32_t bg, uint32_t border, const char* txt) {
        if (nitems < 14) {
            items[nitems].icon = icon;
            items[nitems].icon_fg = fg;
            items[nitems].bg = bg;
            items[nitems].border = border;
            std::snprintf(items[nitems].text, sizeof(items[nitems].text), "%s", txt);
            ++nitems;
        }
    };

    const auto& ctr = engine_->seat_counters(editing_seat_);
    char tmp[12];
    if (engine_->monarch_seat() == editing_seat_) {
        push_chip(VectorIconKind::MonarchCrown, kMonarchGold, 0x332607U, kMonarchGold, "");
    }
    if (ctr.poison > 0) {
        std::snprintf(tmp, sizeof(tmp), "%u", ctr.poison);
        push_chip(VectorIconKind::PoisonPhi, 0x4ADE80U, 0x0E2918U, 0x22C55EU, tmp);
    }
    if (ctr.energy > 0) {
        std::snprintf(tmp, sizeof(tmp), "%u", ctr.energy);
        push_chip(VectorIconKind::EnergyBolt, 0x38BDF8U, 0x0C2338U, 0x38BDF8U, tmp);
    }
    if (ctr.tax_primary_steps > 0) {
        std::snprintf(tmp, sizeof(tmp), "TAX+%u", ctr.tax_primary_steps * 2U);
        push_chip(VectorIconKind::None, 0, kSurfaceColor, 0x64748BU, tmp);
    }
    if (ctr.tax_partner_steps > 0) {
        std::snprintf(tmp, sizeof(tmp), "TAX2+%u", ctr.tax_partner_steps * 2U);
        push_chip(VectorIconKind::None, 0, kSurfaceColor, 0x64748BU, tmp);
    }
    if (ctr.experience > 0) {
        std::snprintf(tmp, sizeof(tmp), "%u EXP", ctr.experience);
        push_chip(VectorIconKind::None, 0, kSurfaceColor, 0x818CF8U, tmp);
    }
    if (ctr.rad > 0) {
        std::snprintf(tmp, sizeof(tmp), "%u RAD", ctr.rad);
        push_chip(VectorIconKind::None, 0, 0x1E2E14U, 0x84CC16U, tmp);
    }
    if (ctr.ring_tier > 0) {
        std::snprintf(tmp, sizeof(tmp), "RNG %u", ctr.ring_tier);
        push_chip(VectorIconKind::None, 0, 0x2E240AU, kGoldColor, tmp);
    }
    if (ctr.speed > 0) {
        std::snprintf(tmp, sizeof(tmp), "SPD %u", ctr.speed);
        push_chip(VectorIconKind::None, 0, 0x331B0CU, 0xF97316U, tmp);
    }
    if (engine_->initiative_seat() == editing_seat_) {
        push_chip(VectorIconKind::None, 0, 0x332607U, 0xF59E0BU, "INIT");
    }
    if (ctr.citys_blessing) {
        push_chip(VectorIconKind::None, 0, 0x2E1A47U, 0xA855F7U, "BLES");
    }
    if (engine_->storm_count() > 0) {
        std::snprintf(tmp, sizeof(tmp), "STRM %u", engine_->storm_count());
        push_chip(VectorIconKind::None, 0, 0x1E1B4BU, 0x6366F1U, tmp);
    }
    if (engine_->day_night() == core::DayNight::Day) {
        push_chip(VectorIconKind::DaySun, kGoldColor, 0x3D2607U, kGoldColor, "");
    } else if (engine_->day_night() == core::DayNight::Night) {
        push_chip(VectorIconKind::NightMoon, 0xC7D2FEU, 0x1E1B4BU, 0x818CF8U, "");
    }

    const int32_t chip_icon_sq = std::max<int32_t>(10, px_from_pct(dia_, 3.4f));
    const int32_t chip_crown_w = std::max<int32_t>(12, px_from_pct(dia_, 4.5f));
    const int32_t chip_crown_h = std::max<int32_t>(9, px_from_pct(dia_, 3.3f));
    const uint8_t max_show = (dia_ <= 240) ? 4U : kMaxHomeChips;
    const uint8_t show_cnt = (nitems <= max_show) ? nitems : max_show;
    for (uint8_t i = 0; i < kMaxHomeChips; ++i) {
        if (i >= show_cnt) {
            set_hidden(chip_objs_[i], true);
            continue;
        }
        set_hidden(chip_objs_[i], false);
        if (nitems > max_show && i == max_show - 1U) {
            char more_buf[8];
            std::snprintf(more_buf, sizeof(more_buf), "+%u", static_cast<unsigned>(nitems - (max_show - 1U)));
            set_bg_and_border(chip_objs_[i], kSurfaceColor, 0x475569U);
            set_icon_spec(chip_icons_[i], chip_icon_specs_[i], VectorIconKind::None, 0, 0);
            set_label_if_changed(chip_lbls_[i], more_buf);
            set_hidden(chip_lbls_[i], false);
        } else {
            const HomeChipItem& it = items[i];
            const int32_t iw = (it.icon == VectorIconKind::MonarchCrown) ? chip_crown_w : chip_icon_sq;
            const int32_t ih = (it.icon == VectorIconKind::MonarchCrown) ? chip_crown_h : chip_icon_sq;
            if (lv_obj_get_width(chip_icons_[i]) != iw || lv_obj_get_height(chip_icons_[i]) != ih) {
                lv_obj_set_size(chip_icons_[i], iw, ih);
            }
            set_bg_and_border(chip_objs_[i], it.bg, it.border);
            set_icon_spec(chip_icons_[i], chip_icon_specs_[i], it.icon, it.icon_fg, it.bg);
            const bool has_txt = (it.text[0] != '\0');
            set_hidden(chip_lbls_[i], !has_txt);
            if (has_txt) {
                set_label_if_changed(chip_lbls_[i], it.text);
            }
        }
    }
}

void CommanderUi::refresh_main_hub(uint64_t now_ms) {
    const bool is_proxy = (editing_seat_ != engine_->home_seat());
    set_hidden(proxy_ring_, !is_proxy);
    if (is_proxy) {
        const lv_color_t want = lv_color_hex(engine_->effective_seat_color_hex(editing_seat_));
        if (!lv_color_eq(lv_obj_get_style_border_color(proxy_ring_, 0), want)) {
            lv_obj_set_style_border_color(proxy_ring_, want, 0);
        }
    }

    char sname[16]{};
    format_seat_short(editing_seat_, sname, sizeof(sname));
    char hbuf[32];
    lv_color_t hcol{};
    if (is_proxy) {
        std::snprintf(hbuf, sizeof(hbuf), "EDITING %s", sname);
        hcol = lv_color_hex(engine_->effective_seat_color_hex(editing_seat_));
    } else {
        std::snprintf(hbuf, sizeof(hbuf), "%s%s", sname,
                      (engine_->turn().active_seat == editing_seat_) ? " \u2022 TURN" : "");
        hcol = lv_color_hex(engine_->turn().active_seat == editing_seat_ ? kGoldColor : kTextMuted);
    }
    if (!lv_color_eq(lv_obj_get_style_text_color(header_lbl_, 0), hcol)) {
        lv_obj_set_style_text_color(header_lbl_, hcol, 0);
    }
    set_label_if_changed(header_lbl_, hbuf);

    const int16_t life = engine_->seat_life_display(editing_seat_, now_ms);
    char lbuf[16];
    std::snprintf(lbuf, sizeof(lbuf), "%d", life);
    set_label_if_changed(life_lbl_, lbuf);
    const lv_color_t lcol = lv_color_hex(engine_->is_seat_eliminated(editing_seat_) ? kDangerColor : 0xFFFFFFU);
    if (!lv_color_eq(lv_obj_get_style_text_color(life_lbl_, 0), lcol)) {
        lv_obj_set_style_text_color(life_lbl_, lcol, 0);
    }

    const int16_t delta = engine_->seat_delta_preview(editing_seat_, now_ms);
    if (delta != 0) {
        char dbuf[16];
        std::snprintf(dbuf, sizeof(dbuf), "%+d", delta);
        set_label_if_changed(delta_lbl_, dbuf);
        const lv_color_t dcol = lv_color_hex(delta > 0 ? kSuccessColor : kDangerColor);
        if (!lv_color_eq(lv_obj_get_style_text_color(delta_lbl_, 0), dcol)) {
            lv_obj_set_style_text_color(delta_lbl_, dcol, 0);
        }
        set_hidden(delta_lbl_, false);
    } else {
        set_hidden(delta_lbl_, true);
    }

    refresh_main_alerts(now_ms);
    refresh_main_chips();
}

void CommanderUi::set_sub_button(uint8_t idx, int32_t x_off, int32_t y_off, int32_t w, int32_t h,
                                 const char* txt, uint32_t bg_hex, uint32_t border_hex,
                                 VectorIconKind icon, uint32_t icon_fg) {
    if (idx >= kMaxSubBtns) return;
    lv_obj_t* b = sub_btns_[idx];
    if (lv_obj_get_width(b) != w || lv_obj_get_height(b) != h) {
        lv_obj_set_size(b, w, h);
    }
    lv_obj_align(b, LV_ALIGN_CENTER, x_off, y_off);
    set_bg_and_border(b, bg_hex, border_hex);
    const int32_t sq_sz = std::max<int32_t>(10, px_from_pct(dia_, 3.6f));
    const int32_t iw = (icon == VectorIconKind::MonarchCrown) ? std::max<int32_t>(15, px_from_pct(dia_, 6.2f)) : sq_sz;
    const int32_t ih = (icon == VectorIconKind::MonarchCrown) ? std::max<int32_t>(11, px_from_pct(dia_, 4.5f)) : sq_sz;
    if (lv_obj_get_width(sub_btn_icons_[idx]) != iw || lv_obj_get_height(sub_btn_icons_[idx]) != ih) {
        lv_obj_set_size(sub_btn_icons_[idx], iw, ih);
    }
    set_icon_spec(sub_btn_icons_[idx], sub_btn_icon_specs_[idx], icon, icon_fg, bg_hex);
    const bool has_txt = (txt != nullptr && txt[0] != '\0');
    set_hidden(sub_btn_lbls_[idx], !has_txt);
    if (has_txt) {
        set_label_if_changed(sub_btn_lbls_[idx], txt);
    }
    set_hidden(b, false);
    if (idx + 1 > active_sub_btns_) active_sub_btns_ = static_cast<uint8_t>(idx + 1);
}

void CommanderUi::refresh_counters_subview() {
    const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    const int32_t sm_bw = px_from_pct(dia_, 18.5f);
    const int32_t xs_bw = px_from_pct(dia_, 14.0f);
    char tbuf[48]{}, vbuf[48]{};

    const auto& c = engine_->seat_counters(editing_seat_);
    const uint16_t cur_val = counter_display_val(*engine_, editing_seat_, selected_counter_);
    if (selected_counter_ == core::FieldKind::Storm) {
        std::snprintf(tbuf, sizeof(tbuf), "TABLE STORM %u/2", ctr_page_ + 1U);
    } else {
        char sname[16]{};
        format_seat_short(editing_seat_, sname, sizeof(sname));
        std::snprintf(tbuf, sizeof(tbuf), "%s %s %u/2", sname, counter_name(selected_counter_), ctr_page_ + 1U);
    }
    if (selected_counter_ == core::FieldKind::Monarch ||
        selected_counter_ == core::FieldKind::Initiative ||
        selected_counter_ == core::FieldKind::CitysBlessing) {
        const bool on = (selected_counter_ == core::FieldKind::Monarch)
                            ? (engine_->monarch_seat() == editing_seat_)
                            : ((selected_counter_ == core::FieldKind::Initiative)
                                   ? (engine_->initiative_seat() == editing_seat_)
                                   : c.citys_blessing);
        std::snprintf(vbuf, sizeof(vbuf), "%s", on ? "ON" : "OFF");
    } else if (selected_counter_ == core::FieldKind::TaxPrimary || selected_counter_ == core::FieldKind::TaxPartner) {
        std::snprintf(vbuf, sizeof(vbuf), "+%u", cur_val);
    } else {
        std::snprintf(vbuf, sizeof(vbuf), "%u", cur_val);
    }
    set_label_if_changed(sub_title_, tbuf);
    set_label_if_changed(sub_value_, vbuf);
    set_hidden(sub_value_, false);

    set_sub_button(0, -px_from_pct(dia_, 20.0f), -px_from_pct(dia_, 18.0f), xs_bw, bh, "-", kSurfaceHiColor, 0x475569U);
    set_sub_button(1, px_from_pct(dia_, 20.0f), -px_from_pct(dia_, 18.0f), xs_bw, bh, "+", kSurfaceHiColor, 0x475569U);

    char b2[12], b3[12], b4[12], b5[12], b6[12];
    if (ctr_page_ == 0) {
        if (c.poison > 0) std::snprintf(b2, sizeof(b2), "%u", c.poison);
        else std::snprintf(b2, sizeof(b2), "PSN");
        if (c.energy > 0) std::snprintf(b3, sizeof(b3), "%u", c.energy);
        else std::snprintf(b3, sizeof(b3), "NRG");
        if (c.experience > 0) std::snprintf(b4, sizeof(b4), "XP:%u", c.experience);
        else std::snprintf(b4, sizeof(b4), "EXP");
        if (c.tax_primary_steps > 0) std::snprintf(b5, sizeof(b5), "TX+%u", c.tax_primary_steps * 2U);
        else std::snprintf(b5, sizeof(b5), "TAX");

        const bool psn_sel = (selected_counter_ == core::FieldKind::Poison);
        const bool nrg_sel = (selected_counter_ == core::FieldKind::Energy);
        const bool exp_sel = (selected_counter_ == core::FieldKind::Experience);
        const bool tax_sel = (selected_counter_ == core::FieldKind::TaxPrimary);
        const bool mon_on = (engine_->monarch_seat() == editing_seat_);
        const bool mon_sel = (selected_counter_ == core::FieldKind::Monarch);
        const bool ini_on = (engine_->initiative_seat() == editing_seat_);
        const bool ini_sel = (selected_counter_ == core::FieldKind::Initiative);

        set_sub_button(2, -px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 4.0f), sm_bw, bh, b2,
                       psn_sel ? 0x15803DU : kSurfaceHiColor,
                       (psn_sel || c.poison > 0) ? 0x4ADE80U : 0x475569U,
                       VectorIconKind::PoisonPhi, c.poison > 0 ? 0x4ADE80U : 0xF8FAFCU);
        set_sub_button(3, 0, -px_from_pct(dia_, 4.0f), sm_bw, bh, b3,
                       nrg_sel ? 0x0369A1U : kSurfaceHiColor,
                       (nrg_sel || c.energy > 0) ? 0x38BDF8U : 0x475569U,
                       VectorIconKind::EnergyBolt, c.energy > 0 ? 0x38BDF8U : 0xF8FAFCU);
        set_sub_button(4, px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 4.0f), sm_bw, bh, b4,
                       exp_sel ? 0x3730A3U : kSurfaceHiColor,
                       (exp_sel || c.experience > 0) ? 0x818CF8U : 0x475569U);
        set_sub_button(5, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 8.0f), sm_bw, bh, b5,
                       tax_sel ? 0x15803DU : kSurfaceHiColor,
                       (tax_sel || c.tax_primary_steps > 0) ? 0x4ADE80U : 0x475569U);
        set_sub_button(6, 0, px_from_pct(dia_, 8.0f), sm_bw, bh, "",
                       mon_on ? 0x78350FU : kSurfaceHiColor,
                       (mon_on || mon_sel) ? kMonarchGold : 0x475569U,
                       VectorIconKind::MonarchCrown, mon_on ? kMonarchGold : 0xF8FAFCU);
        set_sub_button(7, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 8.0f), sm_bw, bh, "INIT",
                       ini_on ? 0x92400EU : kSurfaceHiColor,
                       (ini_on || ini_sel) ? 0xF59E0BU : 0x475569U);

        set_sub_button(8, -px_from_pct(dia_, 13.5f), px_from_pct(dia_, 21.0f), px_from_pct(dia_, 24.5f), bh,
                       "MORE " LV_SYMBOL_RIGHT, kSurfaceHiColor, 0x64748BU);
        set_sub_button(9, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 21.0f), px_from_pct(dia_, 24.5f), bh,
                       LV_SYMBOL_OK " DONE", 0x1D4ED8U, 0x60A5FAU);
        return;
    }

    const uint8_t stm = engine_->storm_count();
    if (c.rad > 0) std::snprintf(b2, sizeof(b2), "RD:%u", c.rad);
    else std::snprintf(b2, sizeof(b2), "RAD");
    if (stm > 0) std::snprintf(b3, sizeof(b3), "ST:%u", stm);
    else std::snprintf(b3, sizeof(b3), "STRM");
    if (c.ring_tier > 0) std::snprintf(b4, sizeof(b4), "RN:%u", c.ring_tier);
    else std::snprintf(b4, sizeof(b4), "RING");
    if (c.tax_partner_steps > 0) std::snprintf(b5, sizeof(b5), "T2+%u", c.tax_partner_steps * 2U);
    else std::snprintf(b5, sizeof(b5), "TAX2");
    if (c.speed > 0) std::snprintf(b6, sizeof(b6), "SP:%u", c.speed);
    else std::snprintf(b6, sizeof(b6), "SPD");

    const bool rad_sel = (selected_counter_ == core::FieldKind::Rad);
    const bool stm_sel = (selected_counter_ == core::FieldKind::Storm);
    const bool rng_sel = (selected_counter_ == core::FieldKind::RingTier);
    const bool tx2_sel = (selected_counter_ == core::FieldKind::TaxPartner);
    const bool spd_sel = (selected_counter_ == core::FieldKind::Speed);
    const bool bles_on = c.citys_blessing;
    const bool bles_sel = (selected_counter_ == core::FieldKind::CitysBlessing);

    set_sub_button(2, -px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 4.0f), sm_bw, bh, b2,
                   rad_sel ? 0x3F6212U : kSurfaceHiColor, (rad_sel || c.rad > 0) ? 0x84CC16U : 0x475569U);
    set_sub_button(3, 0, -px_from_pct(dia_, 4.0f), sm_bw, bh, b3,
                   stm_sel ? 0x3730A3U : kSurfaceHiColor, (stm_sel || stm > 0) ? 0x818CF8U : 0x475569U);
    set_sub_button(4, px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 4.0f), sm_bw, bh, b4,
                   rng_sel ? 0x854D0EU : kSurfaceHiColor, (rng_sel || c.ring_tier > 0) ? kGoldColor : 0x475569U);
    set_sub_button(5, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 8.0f), sm_bw, bh, b5,
                   tx2_sel ? 0x15803DU : kSurfaceHiColor,
                   (tx2_sel || c.tax_partner_steps > 0) ? 0x4ADE80U : 0x475569U);
    set_sub_button(6, 0, px_from_pct(dia_, 8.0f), sm_bw, bh, b6,
                   spd_sel ? 0x9A3412U : kSurfaceHiColor, (spd_sel || c.speed > 0) ? 0xF97316U : 0x475569U);
    set_sub_button(7, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 8.0f), sm_bw, bh, "BLES",
                   bles_on ? 0x581C87U : kSurfaceHiColor, (bles_on || bles_sel) ? 0xC084FCU : 0x475569U);

    const core::DayNight dn = engine_->day_night();
    const VectorIconKind dn_icon = (dn == core::DayNight::Night) ? VectorIconKind::NightMoon : VectorIconKind::DaySun;
    const uint32_t dn_bg = (dn == core::DayNight::Day) ? 0x78350FU
                                                       : ((dn == core::DayNight::Night) ? 0x312E81U : kSurfaceHiColor);
    const uint32_t dn_br = (dn == core::DayNight::Day) ? kGoldColor
                                                       : ((dn == core::DayNight::Night) ? 0x818CF8U : 0x475569U);
    const uint32_t dn_fg = (dn == core::DayNight::Day) ? kGoldColor
                                                       : ((dn == core::DayNight::Night) ? 0xC7D2FEU : 0x94A3B8U);
    const char* dn_txt = (dn == core::DayNight::Day) ? "DAY" : ((dn == core::DayNight::Night) ? "NGT" : "D/N");

    const int32_t p1_bw = px_from_pct(dia_, 21.5f);
    set_sub_button(8, -px_from_pct(dia_, 19.8f), px_from_pct(dia_, 19.5f), p1_bw, bh,
                   LV_SYMBOL_LEFT " BACK", kSurfaceHiColor, 0x64748BU);
    set_sub_button(9, 0, px_from_pct(dia_, 19.5f), px_from_pct(dia_, 16.5f), bh, dn_txt, dn_bg, dn_br, dn_icon, dn_fg);
    set_sub_button(10, px_from_pct(dia_, 19.8f), px_from_pct(dia_, 19.5f), p1_bw, bh,
                   LV_SYMBOL_OK " OK", 0x1D4ED8U, 0x60A5FAU);
}

void CommanderUi::refresh_turn_or_newgame_subview(uint64_t now_ms) {
    const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    char tbuf[48]{}, vbuf[48]{};

    if (mode_ == ScreenMode::TurnDice) {
        const uint16_t sec = engine_->live_turn_elapsed_sec(now_ms);
        char sname[16]{};
        format_seat_short(engine_->turn().active_seat, sname, sizeof(sname));
        std::snprintf(tbuf, sizeof(tbuf), "TURN %s%s", sname, engine_->turn().is_paused ? " (PAUSED)" : "");
        std::snprintf(vbuf, sizeof(vbuf), "%02u:%02u", sec / 60U, sec % 60U);
        set_label_if_changed(sub_title_, tbuf);
        set_label_if_changed(sub_value_, vbuf);
        set_hidden(sub_value_, false);

        set_sub_button(0, -px_from_pct(dia_, 13.8f), -px_from_pct(dia_, 6.5f), px_from_pct(dia_, 25.5f), bh,
                       "PASS " LV_SYMBOL_NEXT, 0x15803DU, 0x4ADE80U);
        set_sub_button(1, px_from_pct(dia_, 13.8f), -px_from_pct(dia_, 6.5f), px_from_pct(dia_, 26.5f), bh,
                       engine_->turn().is_paused ? (LV_SYMBOL_PLAY " PLAY") : (LV_SYMBOL_PAUSE " PAUSE"),
                       kSurfaceHiColor, 0x475569U);

        set_sub_button(2, -px_from_pct(dia_, 23.8f), px_from_pct(dia_, 4.0f), px_from_pct(dia_, 14.5f), bh, "1ST", kSurfaceHiColor, 0x475569U);
        set_sub_button(3, -px_from_pct(dia_, 8.2f), px_from_pct(dia_, 4.0f), px_from_pct(dia_, 14.5f), bh, "D20", kSurfaceHiColor, 0x475569U);
        set_sub_button(4, px_from_pct(dia_, 7.5f), px_from_pct(dia_, 4.0f), px_from_pct(dia_, 14.5f), bh, "D6", kSurfaceHiColor, 0x475569U);
        set_sub_button(5, px_from_pct(dia_, 24.0f), px_from_pct(dia_, 4.0f), px_from_pct(dia_, 16.5f), bh, "COIN", kSurfaceHiColor, 0x475569U);

        const bool ed_ko = engine_->is_seat_ko(editing_seat_);
        char es_tag[8]{}, ko_lbl[16]{};
        format_seat_tag(editing_seat_, es_tag, sizeof(es_tag));
        std::snprintf(ko_lbl, sizeof(ko_lbl), "%s %s", ed_ko ? "REV" : "KO", es_tag);
        set_sub_button(9, -px_from_pct(dia_, 12.5f), px_from_pct(dia_, 14.5f), px_from_pct(dia_, 22.0f), bh,
                       ko_lbl, ed_ko ? 0x15803DU : 0x7F1D1DU, ed_ko ? 0x4ADE80U : kDangerColor);
        set_sub_button(8, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 14.5f), px_from_pct(dia_, 20.0f), bh,
                       "NEW", 0x0369A1U, 0x38BDF8U);

        const char* rst_txt = "RESET";
        uint32_t rst_bg = 0x7F1D1DU;
        uint32_t rst_br = 0xEF4444U;
        if (holding_reset_) {
            rst_txt = "HOLD...";
            rst_bg = 0xB91C1CU;
            rst_br = kGoldColor;
        } else if (now_ms < reset_hint_until_ms_) {
            rst_txt = "HOLD 1.5S";
            rst_bg = 0x991B1BU;
            rst_br = kGoldColor;
        }
        set_sub_button(6, -px_from_pct(dia_, 13.5f), px_from_pct(dia_, 25.0f), px_from_pct(dia_, 21.0f), bh,
                       rst_txt, rst_bg, rst_br);
        set_sub_button(7, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 25.0f), px_from_pct(dia_, 21.0f), bh,
                       LV_SYMBOL_OK " OK", 0x1D4ED8U, 0x60A5FAU);
        return;
    }

    std::snprintf(tbuf, sizeof(tbuf), "NEW GAME");
    std::snprintf(vbuf, sizeof(vbuf), "%uP / %d", new_game_seats_, new_game_life_);
    set_label_if_changed(sub_title_, tbuf);
    set_label_if_changed(sub_value_, vbuf);
    set_hidden(sub_value_, false);

    char plbl[16]{};
    std::snprintf(plbl, sizeof(plbl), "%u PLAYERS", new_game_seats_);
    set_sub_button(0, -px_from_pct(dia_, 23.0f), -px_from_pct(dia_, 3.5f), px_from_pct(dia_, 12.5f), bh,
                   "-", kSurfaceHiColor, 0x475569U);
    set_sub_button(1, 0, -px_from_pct(dia_, 3.5f), px_from_pct(dia_, 29.0f), bh,
                   plbl, kSurfaceHiColor, 0x38BDF8U);
    set_sub_button(2, px_from_pct(dia_, 23.0f), -px_from_pct(dia_, 3.5f), px_from_pct(dia_, 12.5f), bh,
                   "+", kSurfaceHiColor, 0x475569U);

    static constexpr int16_t kLifeOpts[4] = {20, 25, 30, 40};
    static constexpr float kLifeX[4] = {-22.5f, -7.5f, 7.5f, 22.5f};
    for (uint8_t i = 0; i < 4U; ++i) {
        char lbuf[8]{};
        std::snprintf(lbuf, sizeof(lbuf), "%d", kLifeOpts[i]);
        const bool sel = (new_game_life_ == kLifeOpts[i]);
        set_sub_button(static_cast<uint8_t>(3U + i), px_from_pct(dia_, kLifeX[i]), px_from_pct(dia_, 8.5f),
                       px_from_pct(dia_, 13.5f), bh, lbuf,
                       sel ? 0x15803DU : kSurfaceHiColor, sel ? 0x4ADE80U : 0x475569U);
    }

    const int32_t ng_bw = px_from_pct(dia_, 25.0f);
    set_sub_button(7, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 21.0f), ng_bw, bh,
                   LV_SYMBOL_OK " START", 0x15803DU, 0x4ADE80U);
    set_sub_button(8, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 21.0f), ng_bw, bh,
                   "BACK", kSurfaceHiColor, 0x64748BU);
}

void CommanderUi::refresh_pod_or_deck_subview(uint64_t now_ms) {
    const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    const int32_t sm_bw = px_from_pct(dia_, 18.5f);
    const int32_t xs_bw = px_from_pct(dia_, 14.0f);
    char tbuf[48]{}, vbuf[48]{};

    if (mode_ == ScreenMode::PodQr) {
        if (editing_pin_) {
            const uint8_t nearby = engine_->nearby_pod_count(now_ms);
            if (nearby > 0U) {
                std::snprintf(tbuf, sizeof(tbuf), "EDIT PIN (%u NEAR)", nearby);
            } else {
                std::snprintf(tbuf, sizeof(tbuf), "EDIT PIN - CH%u", core::offline_channel_for_pod(draft_pin_));
            }
            const int d[4] = {(draft_pin_ / 1000) % 10, (draft_pin_ / 100) % 10,
                              (draft_pin_ / 10) % 10, draft_pin_ % 10};
            size_t vp = 0;
            for (int idx = 0; idx < 4; ++idx) {
                if (idx > 0 && vp < sizeof(vbuf) - 1) vbuf[vp++] = ' ';
                if (idx == static_cast<int>(pin_digit_cursor_)) {
                    vp += static_cast<size_t>(std::snprintf(vbuf + vp, sizeof(vbuf) - vp, "[%d]", d[idx]));
                } else {
                    vp += static_cast<size_t>(std::snprintf(vbuf + vp, sizeof(vbuf) - vp, "%d", d[idx]));
                }
            }
            set_label_if_changed(sub_title_, tbuf);
            set_label_if_changed(sub_value_, vbuf);
            set_hidden(sub_value_, false);
            set_hidden(qr_obj_, true);

            const int32_t arr_w = px_from_pct(dia_, 14.0f);
            set_sub_button(0, -px_from_pct(dia_, 24.5f), -px_from_pct(dia_, 3.5f), arr_w, bh, LV_SYMBOL_LEFT, kSurfaceHiColor, 0x60A5FAU);
            set_sub_button(1, -px_from_pct(dia_, 8.2f), -px_from_pct(dia_, 3.5f), xs_bw, bh, "-", kSurfaceHiColor, 0x475569U);
            set_sub_button(2, px_from_pct(dia_, 8.2f), -px_from_pct(dia_, 3.5f), xs_bw, bh, "+", kSurfaceHiColor, 0x475569U);
            set_sub_button(3, px_from_pct(dia_, 24.5f), -px_from_pct(dia_, 3.5f), arr_w, bh, LV_SYMBOL_RIGHT, kSurfaceHiColor, 0x60A5FAU);

            const int32_t pin_bw = px_from_pct(dia_, 25.0f);
            set_sub_button(4, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 9.0f), pin_bw, bh, "FIND", 0x0369A1U, 0x38BDF8U);
            set_sub_button(5, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 9.0f), pin_bw, bh, "PUBLIC", kSurfaceHiColor, 0x475569U);
            set_sub_button(6, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 21.0f), pin_bw, bh, LV_SYMBOL_OK " SAVE", 0x15803DU, 0x4ADE80U);
            set_sub_button(7, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 21.0f), pin_bw, bh, "CANCEL", kSurfaceHiColor, 0x64748BU);
            return;
        }

        const uint16_t pin = engine_->pod_id();
        if (pin == 0U) {
            std::snprintf(tbuf, sizeof(tbuf), "%s  PIN:0000 (PUB)", engine_->is_host() ? "HOST" : "PEER");
        } else {
            std::snprintf(tbuf, sizeof(tbuf), "%s  PIN:%04u CH%u", engine_->is_host() ? "HOST" : "PEER",
                          pin, core::offline_channel_for_pod(pin));
        }
        set_label_if_changed(sub_title_, tbuf);
        set_hidden(sub_value_, true);
        update_qr_payload();
        set_hidden(qr_obj_, false);

        const int32_t q_w = px_from_pct(dia_, 15.0f);
        set_sub_button(0, -px_from_pct(dia_, 25.0f), px_from_pct(dia_, 21.0f), q_w, bh, "PIN", kSurfaceHiColor, 0x475569U);
        set_sub_button(1, -px_from_pct(dia_, 8.5f), px_from_pct(dia_, 21.0f), px_from_pct(dia_, 16.0f), bh, "DECK", kSurfaceHiColor, 0x60A5FAU);
        set_sub_button(2, px_from_pct(dia_, 8.5f), px_from_pct(dia_, 21.0f), q_w, bh, "SET", kSurfaceHiColor, 0x94A3B8U);
        set_sub_button(3, px_from_pct(dia_, 25.0f), px_from_pct(dia_, 21.0f), q_w, bh, "OK", 0x1D4ED8U, 0x60A5FAU);
        return;
    }

    const auto& cfg = engine_->owner_config();
    if (deck_cursor_ < 0 || deck_cursor_ >= static_cast<int8_t>(core::kMaxDeckPresets) ||
        !cfg.decks[deck_cursor_].used) {
        std::snprintf(tbuf, sizeof(tbuf), "DECK · STANDARD");
        std::snprintf(vbuf, sizeof(vbuf), "NO PRESET");
    } else {
        const auto& d = cfg.decks[deck_cursor_];
        char mstr[8]{};
        size_t mp = 0;
        static constexpr char kM[7] = "WUBRGC";
        for (int b = 0; b < 6; ++b) {
            if ((d.mana_mask & (1U << b)) != 0U) mstr[mp++] = kM[b];
        }
        if (mp == 0) mstr[mp++] = '-';
        mstr[mp] = '\0';
        std::snprintf(tbuf, sizeof(tbuf), "SLOT %d · %s%s", deck_cursor_ + 1, mstr,
                      d.partner_enabled ? " PRT" : "");
        std::snprintf(vbuf, sizeof(vbuf), "%s", d.deck_name[0] ? d.deck_name : "DECK");
    }
    set_label_if_changed(sub_title_, tbuf);
    set_label_if_changed(sub_value_, vbuf);
    set_hidden(sub_value_, false);

    set_sub_button(0, -px_from_pct(dia_, 19.0f), px_from_pct(dia_, 7.0f), sm_bw, bh,
                   LV_SYMBOL_LEFT " PREV", kSurfaceHiColor, 0x475569U);
    set_sub_button(1, px_from_pct(dia_, 19.0f), px_from_pct(dia_, 7.0f), sm_bw, bh,
                   "NEXT " LV_SYMBOL_RIGHT, kSurfaceHiColor, 0x475569U);
    set_sub_button(2, -px_from_pct(dia_, 13.5f), px_from_pct(dia_, 20.5f), px_from_pct(dia_, 24.0f), bh,
                   LV_SYMBOL_OK " LOAD", 0x15803DU, 0x4ADE80U);
    set_sub_button(3, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 20.5f), px_from_pct(dia_, 24.0f), bh,
                   "BACK", kSurfaceHiColor, 0x64748BU);
}

void CommanderUi::refresh_owner_settings_subview() {
    const int32_t bw = px_from_pct(dia_, 23.0f);
    const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    const int32_t sm_bw = px_from_pct(dia_, 18.5f);
    const int32_t xs_bw = px_from_pct(dia_, 14.0f);
    char tbuf[48]{}, vbuf[48]{};
    const auto& cfg = engine_->owner_config();

    if (settings_page_ == 0) {
        if (editing_text_mode_ != 0) {
            std::snprintf(tbuf, sizeof(tbuf), "%s", (editing_text_mode_ == 1) ? "EDIT NICKNAME" : "EDIT ARC TAG");
            std::snprintf(vbuf, sizeof(vbuf), "%s[%c]", text_draft_, kCharWheel[wheel_idx_]);
            set_label_if_changed(sub_title_, tbuf);
            set_label_if_changed(sub_value_, vbuf);
            set_hidden(sub_value_, false);

            set_sub_button(0, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 7.0f), xs_bw, bh, "-", kSurfaceHiColor, 0x475569U);
            set_sub_button(1, 0, px_from_pct(dia_, 7.0f), sm_bw, bh, "ADD", 0x1D4ED8U, 0x60A5FAU);
            set_sub_button(2, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 7.0f), xs_bw, bh, "+", kSurfaceHiColor, 0x475569U);
            set_sub_button(3, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 20.5f), bw, bh, "DEL", 0x7F1D1DU, 0xEF4444U);
            set_sub_button(4, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 20.5f), bw, bh, "SAVE", 0x15803DU, 0x4ADE80U);
            return;
        }
        static constexpr const char* kThemeTxt[3] = {"OLED", "MANA", "TICK"};
        const char* cur_nick = cfg.nickname[0] ? cfg.nickname : "DEFAULT";
        std::snprintf(tbuf, sizeof(tbuf), "SET v%s (1/2)", OPEN_DIAL_VERSION_STRING);
        std::snprintf(vbuf, sizeof(vbuf), "%s", cur_nick);
        set_label_if_changed(sub_title_, tbuf);
        set_label_if_changed(sub_value_, vbuf);
        set_hidden(sub_value_, false);

        const uint32_t col_hex = (cfg.preferred_color_id < core::kMaxPaletteColors)
                                     ? core::kSeatPaletteHex[cfg.preferred_color_id]
                                     : 0x64748BU;
        char col_lbl[12]{};
        if (cfg.preferred_color_id < core::kMaxPaletteColors) {
            std::snprintf(col_lbl, sizeof(col_lbl), "COL %u", cfg.preferred_color_id + 1U);
        } else {
            std::snprintf(col_lbl, sizeof(col_lbl), "AUTO");
        }
        set_sub_button(0, -px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 3.0f), sm_bw, bh, "NAME", kSurfaceHiColor, 0x475569U);
        set_sub_button(1, 0, -px_from_pct(dia_, 3.0f), sm_bw, bh, "TAG", kSurfaceHiColor, 0x475569U);
        set_sub_button(2, px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 3.0f), sm_bw, bh, col_lbl, kSurfaceHiColor, col_hex);

        set_sub_button(3, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 9.0f), sm_bw, bh,
                       kThemeTxt[static_cast<uint8_t>(cfg.theme.style) % 3], kSurfaceHiColor, 0x38BDF8U);
        set_sub_button(4, 0, px_from_pct(dia_, 9.0f), sm_bw, bh,
                       cfg.theme.ambient_turn_pulse ? "PLS:ON" : "PLS:OF",
                       cfg.theme.ambient_turn_pulse ? 0x78350FU : kSurfaceHiColor,
                       cfg.theme.ambient_turn_pulse ? kGoldColor : 0x475569U);
        set_sub_button(5, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 9.0f), sm_bw, bh,
                       "HW " LV_SYMBOL_RIGHT, kSurfaceHiColor, 0x64748BU);
        set_sub_button(6, 0, px_from_pct(dia_, 21.0f), bw, bh, LV_SYMBOL_OK " OK", 0x1D4ED8U, 0x60A5FAU);
    } else if (settings_page_ == 1) {
        static constexpr unsigned kRotDeg[4] = {0, 90, 180, 270};
        static constexpr const char* kHapLbl[3] = {"HAP:0", "HAP:L", "HAP:H"};
        char rot_b[12], dim_b[12];
        std::snprintf(rot_b, sizeof(rot_b), "ROT:%u", kRotDeg[static_cast<uint8_t>(cfg.hw.rotation) & 3U]);
        if (cfg.hw.dim.dim_timeout_sec == 0) std::snprintf(dim_b, sizeof(dim_b), "DIM:0");
        else std::snprintf(dim_b, sizeof(dim_b), "DIM:%u", static_cast<unsigned>(cfg.hw.dim.dim_timeout_sec));

        set_label_if_changed(sub_title_, "HARDWARE QOL 2/2");
        set_hidden(sub_value_, true);

        set_sub_button(0, -px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 10.0f), sm_bw, bh, rot_b, kSurfaceHiColor, 0x60A5FAU);
        set_sub_button(1, 0, -px_from_pct(dia_, 10.0f), sm_bw, bh, dim_b, kSurfaceHiColor, 0x475569U);
        set_sub_button(2, px_from_pct(dia_, 20.5f), -px_from_pct(dia_, 10.0f), sm_bw, bh,
                       kHapLbl[static_cast<uint8_t>(cfg.hw.haptic_level) % 3], kSurfaceHiColor, 0x475569U);

        set_sub_button(3, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 1.5f), sm_bw, bh,
                       cfg.hw.turn_alert_haptic ? "BUZ:ON" : "BUZ:OF", kSurfaceHiColor,
                       cfg.hw.turn_alert_haptic ? 0x4ADE80U : 0x475569U);
        set_sub_button(4, 0, px_from_pct(dia_, 1.5f), sm_bw, bh,
                       cfg.hw.rotary.invert_direction ? "DIR:INV" : "DIR:CW", kSurfaceHiColor, 0x475569U);
        set_sub_button(5, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 1.5f), sm_bw, bh,
                       cfg.hw.rotary.fast_spin_accel ? "ACC:5X" : "ACC:1X", kSurfaceHiColor,
                       cfg.hw.rotary.fast_spin_accel ? 0xF59E0BU : 0x475569U);

        set_sub_button(7, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 13.0f), sm_bw, bh, "QR", kSurfaceHiColor, 0x38BDF8U);
        set_sub_button(8, 0, px_from_pct(dia_, 13.0f), sm_bw, bh, "DIAG", kSurfaceHiColor, 0xA855F7U);
        set_sub_button(9, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 13.0f), sm_bw, bh, "OTA", 0x0369A1U, 0x38BDF8U);
        set_sub_button(6, -px_from_pct(dia_, 13.5f), px_from_pct(dia_, 24.5f), bw, bh, LV_SYMBOL_LEFT " PREV", kSurfaceHiColor, 0x64748BU);
        set_sub_button(10, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 24.5f), bw, bh, LV_SYMBOL_OK " OK", 0x1D4ED8U, 0x60A5FAU);
    } else {
        set_label_if_changed(sub_title_, "PHONE SETUP QR");
        set_hidden(sub_value_, true);
        update_qr_payload();
        set_hidden(qr_obj_, false);
        set_sub_button(0, 0, px_from_pct(dia_, 21.0f), bw, bh, LV_SYMBOL_OK " DONE", 0x1D4ED8U, 0x60A5FAU);
    }
}

void CommanderUi::refresh_ota_or_diag_subview() {
    const int32_t bw = px_from_pct(dia_, 23.0f);
    const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
    const int32_t sm_bw = px_from_pct(dia_, 18.5f);
    char tbuf[48]{}, vbuf[48]{};

    if (mode_ == ScreenMode::OtaUpdate) {
        if (ota_arc_ != nullptr) {
            set_hidden(ota_arc_, false);
            lv_arc_set_value(ota_arc_, ota_status_.progress_pct);
        }
        const auto st = ota_status_.status;
        if (st == core::OtaCheckStatus::UpdateAvailable) {
            std::snprintf(tbuf, sizeof(tbuf), "v%s -> v%s", OPEN_DIAL_VERSION_STRING, ota_status_.remote_version);
            std::snprintf(vbuf, sizeof(vbuf), "NEW");
        } else if (st == core::OtaCheckStatus::Downloading || st == core::OtaCheckStatus::Verifying) {
            std::snprintf(tbuf, sizeof(tbuf), "%s",
                          st == core::OtaCheckStatus::Verifying ? "VERIFY SHA256" : "DOWNLOADING");
            std::snprintf(vbuf, sizeof(vbuf), "%u%%", ota_status_.progress_pct);
        } else if (st == core::OtaCheckStatus::InstalledPendingReboot) {
            std::snprintf(tbuf, sizeof(tbuf), "OTA READY");
            std::snprintf(vbuf, sizeof(vbuf), "100%%");
        } else if (st == core::OtaCheckStatus::UpToDate) {
            std::snprintf(tbuf, sizeof(tbuf), "UP TO DATE");
            std::snprintf(vbuf, sizeof(vbuf), "v%s", OPEN_DIAL_VERSION_STRING);
        } else if (st == core::OtaCheckStatus::BoardMismatch || st == core::OtaCheckStatus::ShaMismatch ||
                   st == core::OtaCheckStatus::Error) {
            std::snprintf(tbuf, sizeof(tbuf), "%s", ota_status_.message[0] ? ota_status_.message : "OTA ERROR");
            std::snprintf(vbuf, sizeof(vbuf), "ERR");
        } else if (st == core::OtaCheckStatus::Checking) {
            std::snprintf(tbuf, sizeof(tbuf), "CHECKING...");
            std::snprintf(vbuf, sizeof(vbuf), "...");
        } else {
            std::snprintf(tbuf, sizeof(tbuf), "OTA v%s", OPEN_DIAL_VERSION_STRING);
            std::snprintf(vbuf, sizeof(vbuf), "CHECK");
        }
        set_label_if_changed(sub_title_, tbuf);
        set_label_if_changed(sub_value_, vbuf);
        set_hidden(sub_value_, false);

        const bool can_install = (st == core::OtaCheckStatus::UpdateAvailable);
        set_sub_button(0, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 16.0f), px_from_pct(dia_, 24.5f), bh,
                       can_install ? "INSTALL" : "CHECK",
                       can_install ? 0x15803DU : 0x0369A1U, can_install ? 0x4ADE80U : 0x38BDF8U);
        set_sub_button(1, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 16.0f), px_from_pct(dia_, 24.5f), bh,
                       "BACK", kSurfaceHiColor, 0x64748BU);
        return;
    }

    if (mode_ == ScreenMode::Diagnostics) {
        const hal::BoardDiagSnapshot d = hal_->diag_snapshot();
        const int16_t trim_mv = engine_->owner_config().hw.adc_trim_mv;
        const unsigned bl_pct = (diag_bl_idx_ == 0U) ? 15U : ((diag_bl_idx_ == 1U) ? 50U : 100U);
        char dbuf[160]{};
        std::snprintf(dbuf, sizeof(dbuf),
                      "BAT:%u/%umV %u%% %+dmV\n"
                      "ROT:+%lu/-%lu GL:%lu\n"
                      "TCH:(%ld,%ld)->(%ld,%ld)\n"
                      "CH:%u RAM:%luK",
                      d.raw_vbat_mv, d.filtered_vbat_mv, static_cast<unsigned>(d.soc_pct), trim_mv,
                      static_cast<unsigned long>(d.cw_steps), static_cast<unsigned long>(d.ccw_steps),
                      static_cast<unsigned long>(d.rejected_glitches),
                      static_cast<long>(last_raw_tx_), static_cast<long>(last_raw_ty_),
                      static_cast<long>(last_rot_tx_), static_cast<long>(last_rot_ty_),
                      static_cast<unsigned>(d.wifi_channel),
                      static_cast<unsigned long>(d.min_free_internal_ram / 1024U));
        set_label_if_changed(sub_title_, "HW DIAGNOSTICS");
        set_hidden(sub_value_, true);
        if (diag_lbl_ != nullptr) {
            set_label_if_changed(diag_lbl_, dbuf);
            set_hidden(diag_lbl_, false);
        }

        set_sub_button(0, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 11.5f), bw, bh, "TRM-10", kSurfaceHiColor, 0x475569U);
        set_sub_button(1, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 11.5f), bw, bh, "TRM+10", kSurfaceHiColor, 0x475569U);
        set_sub_button(2, -px_from_pct(dia_, 20.5f), px_from_pct(dia_, 23.0f), sm_bw, bh, "HAP", kSurfaceHiColor, 0xA855F7U);
        char bl_txt[10]{};
        std::snprintf(bl_txt, sizeof(bl_txt), "BL:%u", bl_pct);
        set_sub_button(3, 0, px_from_pct(dia_, 23.0f), sm_bw, bh, bl_txt, kSurfaceHiColor, 0x38BDF8U);
        set_sub_button(4, px_from_pct(dia_, 20.5f), px_from_pct(dia_, 23.0f), sm_bw, bh, "DONE", 0x1D4ED8U, 0x60A5FAU);
        return;
    }

    char sname[16]{};
    format_seat_short(engine_->turn().active_seat, sname, sizeof(sname));
    std::snprintf(tbuf, sizeof(tbuf), "RESUME MATCH?");
    std::snprintf(vbuf, sizeof(vbuf), "%s", "SAVED");
    set_label_if_changed(sub_title_, tbuf);
    set_label_if_changed(sub_value_, vbuf);
    set_hidden(sub_value_, false);

    set_sub_button(0, -px_from_pct(dia_, 14.0f), px_from_pct(dia_, 13.0f), px_from_pct(dia_, 25.0f), bh,
                   LV_SYMBOL_OK " RESUME", 0x15803DU, 0x4ADE80U);
    set_sub_button(1, px_from_pct(dia_, 14.0f), px_from_pct(dia_, 13.0f), px_from_pct(dia_, 25.0f), bh,
                   "NEW GAME", 0x7F1D1DU, kDangerColor);
}

void CommanderUi::refresh_subview(uint64_t now_ms) {
    if (mode_ == ScreenMode::MainLife) {
        set_hidden(sub_panel_, true);
        set_hidden(qr_obj_, true);
        if (ota_arc_ != nullptr) set_hidden(ota_arc_, true);
        if (diag_lbl_ != nullptr) set_hidden(diag_lbl_, true);
        return;
    }

    set_hidden(sub_panel_, false);
    for (uint8_t i = 0; i < kMaxSubBtns; ++i) {
        set_hidden(sub_btns_[i], true);
        set_icon_spec(sub_btn_icons_[i], sub_btn_icon_specs_[i], VectorIconKind::None, 0, 0);
    }
    set_hidden(qr_obj_, true);
    if (ota_arc_ != nullptr) set_hidden(ota_arc_, true);
    if (diag_lbl_ != nullptr) set_hidden(diag_lbl_, true);
    active_sub_btns_ = 0;

    if (mode_ == ScreenMode::CmdrDamage) {
        const int32_t bw = px_from_pct(dia_, 23.0f);
        const int32_t bh = std::max<int32_t>(20, px_from_pct(dia_, 8.5f));
        const int32_t sm_bw = px_from_pct(dia_, 18.5f);
        char tbuf[48]{}, vbuf[48]{}, ttag[8]{}, stag[8]{};
        const auto dmg = engine_->cmd_damage(editing_seat_, cmdr_src_seat_);
        const bool auto_life = engine_->seat_counters(editing_seat_).auto_cmdr_life_sub;
        format_seat_tag(editing_seat_, ttag, sizeof(ttag));
        format_seat_tag(cmdr_src_seat_, stag, sizeof(stag));
        std::snprintf(tbuf, sizeof(tbuf), "%s <- %s CMD", ttag, stag);
        std::snprintf(vbuf, sizeof(vbuf), "%u", cmdr_partner_slot_ ? dmg.partner : dmg.primary);
        set_label_if_changed(sub_title_, tbuf);
        set_label_if_changed(sub_value_, vbuf);
        set_hidden(sub_value_, false);

        set_sub_button(0, -px_from_pct(dia_, 15.0f), 0, sm_bw, bh, "-1", kSurfaceHiColor, 0x475569U);
        set_sub_button(1, px_from_pct(dia_, 15.0f), 0, sm_bw, bh, "+1", kSurfaceHiColor, 0x475569U);
        set_sub_button(2, -px_from_pct(dia_, 13.5f), px_from_pct(dia_, 11.5f), bw, bh,
                       cmdr_partner_slot_ ? "PRT" : "PRI",
                       cmdr_partner_slot_ ? 0x6D28D9U : kSurfaceHiColor,
                       cmdr_partner_slot_ ? 0xA78BFAU : 0x475569U);
        set_sub_button(3, px_from_pct(dia_, 13.5f), px_from_pct(dia_, 11.5f), bw, bh,
                       auto_life ? "AUTO" : "MAN",
                       auto_life ? 0x15803DU : kSurfaceHiColor,
                       auto_life ? 0x4ADE80U : 0x475569U);
        set_sub_button(4, 0, px_from_pct(dia_, 23.0f), bw, bh, LV_SYMBOL_OK " DONE", 0x1D4ED8U, 0x60A5FAU);
    } else if (mode_ == ScreenMode::Counters) {
        refresh_counters_subview();
    } else if (mode_ == ScreenMode::TurnDice || mode_ == ScreenMode::NewGame) {
        refresh_turn_or_newgame_subview(now_ms);
    } else if (mode_ == ScreenMode::PodQr || mode_ == ScreenMode::DeckSelect) {
        refresh_pod_or_deck_subview(now_ms);
    } else if (mode_ == ScreenMode::OwnerSettings) {
        refresh_owner_settings_subview();
    } else if (mode_ == ScreenMode::OtaUpdate || mode_ == ScreenMode::Diagnostics ||
               mode_ == ScreenMode::ResumeMatch) {
        refresh_ota_or_diag_subview();
    }
}

void CommanderUi::refresh_rng_overlay(uint64_t now_ms) {
    if (!rng_overlay_active_) {
        set_hidden(rng_overlay_, true);
        return;
    }

    const uint64_t elapsed = (now_ms >= rng_overlay_start_ms_) ? (now_ms - rng_overlay_start_ms_) : 0ULL;
    if (elapsed >= kRngAutoDismissMs) {
        rng_overlay_active_ = false;
        rng_touch_down_ = false;
        set_hidden(rng_overlay_, true);
        return;
    }

    set_hidden(rng_overlay_, false);
    const auto& r = engine_->table_rng();
    const uint8_t actor = r.actor_seat % core::kMaxSeats;

    const bool now_settled = (elapsed >= kRngTumbleMs);
    uint8_t tumble_step = 5;
    if (!now_settled) {
        tumble_step = static_cast<uint8_t>(std::min<uint64_t>(elapsed / 58ULL, 5ULL));
        if (tumble_step != rng_last_tumble_step_) {
            rng_last_tumble_step_ = tumble_step;
            emit_haptic(hal::HapticEffect::TickLight);
            lv_obj_invalidate(rng_art_obj_);
        }
    } else if (!rng_settled_) {
        rng_settled_ = true;
        emit_haptic(hal::HapticEffect::CommitBump);
        lv_obj_invalidate(rng_art_obj_);
    }

    uint8_t disp_val = r.result;
    if (!rng_settled_) {
        const uint32_t seed = static_cast<uint32_t>(rng_last_tumble_step_) + static_cast<uint32_t>(r.stamp * 7U);
        if (r.kind == core::RngKind::Coin) {
            disp_val = static_cast<uint8_t>((r.result + rng_last_tumble_step_ + 1U) & 0x01U);
        } else if (r.kind == core::RngKind::D6) {
            disp_val = static_cast<uint8_t>((seed % 6U) + 1U);
        } else if (r.kind == core::RngKind::D20) {
            disp_val = static_cast<uint8_t>(((r.result + rng_last_tumble_step_ * 3U + 5U) % 20U) + 1U);
        } else if (r.kind == core::RngKind::FirstPlayer) {
            const uint8_t sc = std::clamp(engine_->seat_count(), core::kMinSeats, core::kMaxSeats);
            disp_val = static_cast<uint8_t>((r.result + rng_last_tumble_step_ + 1U) % sc);
        }
    }

    if (rng_art_spec_.kind != r.kind || rng_art_spec_.actor_seat != actor ||
        rng_art_spec_.display_val != disp_val || rng_art_spec_.tumble_step != tumble_step ||
        rng_art_spec_.settled != rng_settled_) {
        rng_art_spec_.kind = r.kind;
        rng_art_spec_.actor_seat = actor;
        rng_art_spec_.display_val = disp_val;
        rng_art_spec_.tumble_step = tumble_step;
        rng_art_spec_.settled = rng_settled_;
        lv_obj_invalidate(rng_art_obj_);
    }

    char actor_name[16]{};
    format_seat_short(actor, actor_name, sizeof(actor_name));
    char tbuf[40]{};
    char cbuf[16]{};
    const char* sub_txt = rng_settled_ ? "TAP OR SPIN TO CLOSE" : "ROLLING...";
    uint32_t sub_col = rng_settled_ ? 0x94A3B8U : kGoldColor;
    uint32_t border_col = 0x334155U;

    if (r.kind == core::RngKind::D20) {
        std::snprintf(tbuf, sizeof(tbuf), "%s ROLLED D20", actor_name);
        std::snprintf(cbuf, sizeof(cbuf), "%u", disp_val);
        set_hidden(rng_center_lbl_, false);
        if (rng_settled_ && disp_val == 20) {
            sub_txt = "CRITICAL 20!";
            sub_col = kGoldColor;
            border_col = kGoldColor;
        } else if (rng_settled_ && disp_val == 1) {
            sub_txt = "NATURAL 1!";
            sub_col = kDangerColor;
            border_col = kDangerColor;
        } else if (rng_settled_) {
            border_col = 0x38BDF8U;
        }
    } else if (r.kind == core::RngKind::Coin) {
        std::snprintf(tbuf, sizeof(tbuf), "%s FLIPPED COIN", actor_name);
        std::snprintf(cbuf, sizeof(cbuf), "%s", disp_val ? "HEADS" : "TAILS");
        set_hidden(rng_center_lbl_, false);
        if (rng_settled_) {
            border_col = disp_val ? kGoldColor : 0xCBD5E1U;
        }
    } else if (r.kind == core::RngKind::D6) {
        std::snprintf(tbuf, sizeof(tbuf), "%s ROLLED D6", actor_name);
        cbuf[0] = '\0';
        set_hidden(rng_center_lbl_, true); // Crisp pips replace center label
        if (rng_settled_) {
            border_col = 0x38BDF8U;
        }
    } else if (r.kind == core::RngKind::FirstPlayer) {
        std::snprintf(tbuf, sizeof(tbuf), "1ST PLAYER");
        format_seat_short(disp_val, cbuf, sizeof(cbuf));
        set_hidden(rng_center_lbl_, false);
        if (rng_settled_) {
            sub_txt = "GOES FIRST!";
            sub_col = engine_->effective_seat_color_hex(disp_val);
            border_col = engine_->effective_seat_color_hex(disp_val);
        }
    }

    const lv_font_t* want_cfont = (r.kind == core::RngKind::Coin) ? typo_.delta : typo_.life_compact;
    if (lv_obj_get_style_text_font(rng_center_lbl_, 0) != want_cfont) {
        lv_obj_set_style_text_font(rng_center_lbl_, want_cfont, 0);
    }

    set_bg_and_border(rng_overlay_, 0x070A10U, border_col);
    set_label_if_changed(rng_title_lbl_, tbuf);
    set_label_if_changed(rng_center_lbl_, cbuf);
    set_label_if_changed(rng_sub_lbl_, sub_txt);
    const lv_color_t want_scol = lv_color_hex(sub_col);
    if (!lv_color_eq(lv_obj_get_style_text_color(rng_sub_lbl_, 0), want_scol)) {
        lv_obj_set_style_text_color(rng_sub_lbl_, want_scol, 0);
    }
    set_hidden(rng_again_btn_, !rng_settled_);
}

void CommanderUi::update_qr_payload() {
    if (qr_obj_ == nullptr || engine_ == nullptr) {
        return;
    }
    const uint16_t pin = editing_pin_ ? draft_pin_ : engine_->pod_id();
    const char* frag = phone_setup_mode_ ? "#owner" : "";
    char url_buf[112];
    if (pin != 0) {
        std::snprintf(url_buf, sizeof(url_buf), "%s?pin=%04u%s", join_url_, pin, frag);
    } else {
        std::snprintf(url_buf, sizeof(url_buf), "%s%s", join_url_, frag);
    }
    if (std::strcmp(url_buf, qr_rendered_url_) != 0) {
        lv_qrcode_update(qr_obj_, url_buf, static_cast<uint32_t>(std::strlen(url_buf)));
        std::snprintf(qr_rendered_url_, sizeof(qr_rendered_url_), "%s", url_buf);
    }
}

bool CommanderUi::is_proxy_edit_active() const {
    return engine_ != nullptr &&
           editing_seat_ != engine_->home_seat() &&
           proxy_ring_ != nullptr &&
           !lv_obj_has_flag(proxy_ring_, LV_OBJ_FLAG_HIDDEN);
}

bool CommanderUi::is_delta_badge_visible() const {
    return delta_lbl_ != nullptr && !lv_obj_has_flag(delta_lbl_, LV_OBJ_FLAG_HIDDEN);
}

bool CommanderUi::is_dock_visible() const {
    return dock_pills_[0] != nullptr && !lv_obj_has_flag(dock_pills_[0], LV_OBJ_FLAG_HIDDEN);
}

std::string_view CommanderUi::delta_badge_text() const {
    if (delta_lbl_ == nullptr) return {};
    const char* txt = lv_label_get_text(delta_lbl_);
    return txt ? std::string_view(txt) : std::string_view{};
}

std::string_view CommanderUi::life_label_text() const {
    if (life_lbl_ == nullptr) return {};
    const char* txt = lv_label_get_text(life_lbl_);
    return txt ? std::string_view(txt) : std::string_view{};
}

std::string_view CommanderUi::header_label_text() const {
    if (header_lbl_ == nullptr) return {};
    const char* txt = lv_label_get_text(header_lbl_);
    return txt ? std::string_view(txt) : std::string_view{};
}

std::string_view CommanderUi::sub_title_text() const {
    if (sub_title_ == nullptr) return {};
    const char* txt = lv_label_get_text(sub_title_);
    return txt ? std::string_view(txt) : std::string_view{};
}

std::string_view CommanderUi::sub_value_text() const {
    if (sub_value_ == nullptr) return {};
    const char* txt = lv_label_get_text(sub_value_);
    return txt ? std::string_view(txt) : std::string_view{};
}

std::string_view CommanderUi::rng_overlay_title_text() const {
    if (rng_title_lbl_ == nullptr) return {};
    const char* txt = lv_label_get_text(rng_title_lbl_);
    return txt ? std::string_view(txt) : std::string_view{};
}

bool CommanderUi::sub_button_center(uint8_t idx, int32_t& out_x, int32_t& out_y) const {
    if (idx >= active_sub_btns_ || sub_btns_[idx] == nullptr ||
        lv_obj_has_flag(sub_btns_[idx], LV_OBJ_FLAG_HIDDEN)) {
        return false;
    }
    lv_area_t a{};
    lv_obj_get_coords(sub_btns_[idx], &a);
    out_x = (a.x1 + a.x2) / 2;
    out_y = (a.y1 + a.y2) / 2;
    return true;
}

bool CommanderUi::is_lethal_prompt_visible() const {
    return ko_banner_ != nullptr && !lv_obj_has_flag(ko_banner_, LV_OBJ_FLAG_HIDDEN);
}

bool CommanderUi::is_victory_overlay_active() const {
    return victory_overlay_ != nullptr && !lv_obj_has_flag(victory_overlay_, LV_OBJ_FLAG_HIDDEN);
}

bool CommanderUi::is_resume_prompt_active() const {
    return mode_ == ScreenMode::ResumeMatch;
}

bool CommanderUi::is_protocol_mismatch_visible() const {
    return alert_pill_ != nullptr && !lv_obj_has_flag(alert_pill_, LV_OBJ_FLAG_HIDDEN) && alert_is_mismatch_;
}

bool CommanderUi::is_low_battery_badge_visible() const {
    return alert_pill_ != nullptr && !lv_obj_has_flag(alert_pill_, LV_OBJ_FLAG_HIDDEN) && !alert_is_mismatch_;
}

void CommanderUi::trigger_lethal_confirm(uint64_t now_ms) {
    if (engine_ != nullptr) {
        engine_->set_seat_ko(editing_seat_, true, false, now_ms);
        emit_haptic(hal::HapticEffect::AlertDouble);
        refresh_ui(now_ms);
    }
}

void CommanderUi::trigger_lethal_still_alive(uint64_t now_ms) {
    if (engine_ != nullptr) {
        engine_->dismiss_lethal_prompt(editing_seat_);
        emit_haptic(hal::HapticEffect::TickLight);
        refresh_ui(now_ms);
    }
}

void CommanderUi::trigger_resume_accept(uint64_t now_ms) {
    if (engine_ != nullptr) {
        engine_->submit_resume_decision(true);
        emit_haptic(hal::HapticEffect::CommitBump);
        refresh_ui(now_ms);
    }
}

void CommanderUi::trigger_resume_new_game(uint64_t now_ms) {
    if (engine_ != nullptr) {
        engine_->submit_resume_decision(false);
        emit_haptic(hal::HapticEffect::TickLight);
        refresh_ui(now_ms);
    }
}

void CommanderUi::refresh_victory_overlay(uint64_t /*now_ms*/) {
    if (victory_overlay_ == nullptr || engine_ == nullptr) return;
    if (rng_overlay_active_ || !engine_->is_victory_active()) {
        set_hidden(victory_overlay_, true);
        return;
    }
    const uint8_t win_seat = engine_->victory_winner_seat();
    char wbuf[36]{};
    if (win_seat < core::kMaxSeats) {
        char sname[16]{};
        format_seat_short(win_seat, sname, sizeof(sname));
        std::snprintf(wbuf, sizeof(wbuf), "%s\nWINS!", sname);
        set_bg_and_border(victory_overlay_, 0x070A10U, engine_->effective_seat_color_hex(win_seat));
    } else {
        std::snprintf(wbuf, sizeof(wbuf), "DRAW\nMATCH");
        set_bg_and_border(victory_overlay_, 0x070A10U, kGoldColor);
    }
    set_label_if_changed(victory_winner_lbl_, wbuf);
    set_hidden(victory_overlay_, false);
}

void CommanderUi::refresh_theme_bg(uint64_t now_ms) {
    if (theme_bg_obj_ == nullptr || engine_ == nullptr) return;
    const auto& cfg = engine_->owner_config();
    const auto& prof = engine_->seat_profile(editing_seat_);
    const uint32_t root_bg = (cfg.theme.style == core::ThemeStyle::OledBlack) ? 0x000000U : kBgColor;
    const lv_color_t want_bg = lv_color_hex(root_bg);
    if (!lv_color_eq(lv_obj_get_style_bg_color(root_, 0), want_bg)) {
        lv_obj_set_style_bg_color(root_, want_bg, 0);
    }

    const bool is_my_turn = (engine_->turn().active_seat == engine_->home_seat());
    const bool is_proxy = (editing_seat_ != engine_->home_seat());
    const uint8_t pstep = (cfg.theme.ambient_turn_pulse && is_my_turn)
                              ? static_cast<uint8_t>((now_ms / 160ULL) & 0x0FU)
                              : 0U;
    const int16_t dlt = (cfg.theme.style == core::ThemeStyle::ChronoTickRing)
                            ? engine_->seat_delta_preview(editing_seat_, now_ms)
                            : 0;
    const uint32_t accent = engine_->effective_seat_color_hex(editing_seat_);

    if (theme_bg_spec_.style != cfg.theme.style ||
        theme_bg_spec_.ambient_turn_pulse != cfg.theme.ambient_turn_pulse ||
        theme_bg_spec_.is_my_turn != is_my_turn ||
        theme_bg_spec_.is_proxy != is_proxy ||
        theme_bg_spec_.mana_mask != prof.mana_mask ||
        theme_bg_spec_.accent_hex != accent ||
        theme_bg_spec_.delta_val != dlt ||
        theme_bg_spec_.pulse_step != pstep) {
        theme_bg_spec_.style = cfg.theme.style;
        theme_bg_spec_.ambient_turn_pulse = cfg.theme.ambient_turn_pulse;
        theme_bg_spec_.is_my_turn = is_my_turn;
        theme_bg_spec_.is_proxy = is_proxy;
        theme_bg_spec_.mana_mask = prof.mana_mask;
        theme_bg_spec_.accent_hex = accent;
        theme_bg_spec_.delta_val = dlt;
        theme_bg_spec_.pulse_step = pstep;
        lv_obj_invalidate(theme_bg_obj_);
    }
}

void CommanderUi::refresh_ui(uint64_t now_ms) {
    refresh_theme_bg(now_ms);
    refresh_opponent_arcs(now_ms);
    refresh_main_hub(now_ms);
    refresh_subview(now_ms);
    refresh_rng_overlay(now_ms);
    refresh_victory_overlay(now_ms);

    // Hide bottom dock whenever any modal drawer is open so dock pills never overlap
    const bool hide_dock = (mode_ != ScreenMode::MainLife);
    for (int i = 0; i < 3; ++i) {
        set_hidden(dock_pills_[i], hide_dock);
    }

    if (!hide_dock) {
        const lv_color_t c0 = lv_color_hex(kSurfaceColor);
        for (int i = 0; i < 3; ++i) {
            if (!lv_color_eq(lv_obj_get_style_bg_color(dock_pills_[i], 0), c0)) {
                lv_obj_set_style_bg_color(dock_pills_[i], c0, 0);
            }
        }
    }
}

void CommanderUi::update(uint64_t now_ms) {
    if (engine_->is_resume_prompt_pending() && mode_ != ScreenMode::ResumeMatch) {
        set_screen_mode(ScreenMode::ResumeMatch, now_ms);
    } else if (!engine_->is_resume_prompt_pending() && mode_ == ScreenMode::ResumeMatch) {
        set_screen_mode(ScreenMode::MainLife, now_ms);
    }
    handle_input(now_ms);

    const uint16_t ep = engine_->game_epoch();
    const uint8_t act_seat = engine_->turn().active_seat;
    const auto& cfg = engine_->owner_config();
    if (cfg.hw.rotation != last_rot_) {
        last_rot_ = cfg.hw.rotation;
        rotation_changed_ = true;
        if (root_ != nullptr) lv_obj_invalidate(root_);
    }
    if (!is_dimmed_) {
        set_backlight_if_changed(cfg.hw.dim.active_brightness_pct);
    }

    if (ep != last_turn_epoch_) {
        last_turn_epoch_ = ep;
        last_turn_seat_ = act_seat;
    } else if (act_seat != last_turn_seat_) {
        const uint8_t prev = last_turn_seat_;
        last_turn_seat_ = act_seat;
        if (ep != 0 && prev != engine_->home_seat() && act_seat == engine_->home_seat() &&
            cfg.hw.turn_alert_haptic && cfg.hw.haptic_level != core::HapticLevel::Off) {
            hal_->play_haptic(hal::HapticEffect::AlertDouble);
        }
    }

    refresh_ui(now_ms);
}

} // namespace ui
