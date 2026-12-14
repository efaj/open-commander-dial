#include "headless_pod_harness.hpp"
#include "wire/packets.hpp"

#include <cassert>
#include <cstdio>

using namespace test_harness;

static void test_scenario_1_spin_anchor_and_delta_preview() {
    HeadlessPod pod(10000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // Rapid -7 detents on P1 (40 -> 33)
    pod.inject_encoder(0, -7, 20);
    pod.advance_time_ms(40);

    assert(pod.node(0).engine.seat_life(0) == 33);
    assert(pod.node(0).ui.life_label_text() == "33");
    assert(pod.node(0).ui.is_delta_badge_visible());
    assert(pod.node(0).ui.delta_badge_text() == "-7");
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.seat_life(0) == 33);
    }

    // At +300 ms (< 750 ms spin-anchor lock), inject conflicting remote snapshot (P1 = 36)
    pod.advance_time_ms(260);
    core::StateSnapshot conflict = pod.node(1).engine.export_snapshot(pod.now_ms());
    conflict.sender_node_id = pod.node(1).engine.node_id();
    conflict.life[0].value = 36;
    conflict.life[0].stamp = core::pack_stamp(10, pod.node(1).engine.writer_slot());
    assert(pod.node(0).engine.apply_remote_sync(conflict, pod.now_ms()));

    // +100 ms later (t = +400 ms < 750 ms): -1 local detent MUST stay anchored at 40 (-8 -> 32), NOT rebase on 36!
    pod.advance_time_ms(100);
    pod.inject_encoder(0, -1, 20);
    pod.advance_time_ms(40);

    assert(pod.node(0).engine.seat_life(0) == 32);
    assert(pod.node(0).ui.life_label_text() == "32");
    assert(pod.node(0).ui.is_delta_badge_visible());
    assert(pod.node(0).ui.delta_badge_text() == "-8");
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.seat_life(0) == 32);
    }

    // +3800 ms from last detent: preview badge still visible; +4100 ms: badge clears while life stays 32
    pod.advance_time_ms(3760);
    assert(pod.node(0).ui.is_delta_badge_visible());
    pod.advance_time_ms(300);
    assert(!pod.node(0).ui.is_delta_badge_visible());
    assert(pod.node(0).engine.seat_life(0) == 32);
    std::printf("Scenario 1 (750ms Spin-Anchor vs 4000ms Preview): PASSED\n");
}

static void run_scenario_2_at_res(uint16_t res) {
    HeadlessPod pod(20000ULL);
    pod.add_node(0, res, 0, true, true, res >= 360);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // Tap P2's raised-bezel inward hitbox (r = 68% of radius, mid angle = 261.3 deg)
    pod.tap_polar(0, 68.0f, 261.3f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::CmdrDamage);
    assert(pod.node(0).ui.cmdr_source_seat() == 1);

    // +5 detents with Auto-Life ON -> cmd_dmg[P1][P2] == 5 and life[P1] == 35 across pod
    pod.inject_encoder(0, 5, 20);
    pod.advance_time_ms(40);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.cmd_damage(0, 1).primary == 5);
        assert(pod.node(i).engine.seat_life(0) == 35);
    }

    // +5600 ms idle -> auto-revert to OWN_LIFE, then -1 detent affects life (34) not cmd_dmg (5)
    pod.advance_time_ms(5600);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::MainLife);
    pod.inject_encoder(0, -1, 20);
    pod.advance_time_ms(40);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.seat_life(0) == 34);
        assert(pod.node(i).engine.cmd_damage(0, 1).primary == 5);
    }
}

static void test_scenario_2_cmdr_damage_and_auto_revert() {
    run_scenario_2_at_res(360);
    run_scenario_2_at_res(240);
    std::printf("Scenario 2 (Raised-Bezel CmdrDmg + Auto-Life + 5.5s Revert @360/240): PASSED\n");
}

static void test_scenario_3_long_press_proxy_edit() {
    HeadlessPod pod(30000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // 500 ms stationary long-press on P3's arc (r = 75%, 0 deg = 12 o'clock)
    pod.long_press_polar(0, 75.0f, 0.0f, 500);
    assert(pod.node(0).ui.is_proxy_edit_active());
    assert(pod.node(0).ui.editing_seat() == 2);
    assert(pod.node(0).ui.header_label_text() == "EDITING P3");

    pod.inject_encoder(0, -4, 20);
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.seat_life(2) == 36);
    assert(pod.node(2).engine.seat_life(2) == 36);
    assert(pod.node(0).engine.seat_life(0) == 40);

    pod.advance_time_ms(5600);
    assert(!pod.node(0).ui.is_proxy_edit_active());
    assert(pod.node(0).ui.editing_seat() == 0);
    std::printf("Scenario 3 (450ms Long-Press Proxy-Edit + 5.5s Revert): PASSED\n");
}

static void run_scenario_4_at_res(uint16_t res) {
    HeadlessPod pod(40000ULL);
    pod.add_node(0, res, 0, true, false /*no-encoder*/, res >= 360);
    pod.add_node(1, 360, 0, false, true, true);
    pod.advance_time_ms(60);

    // Press directly on opponent arc (r = 82%, 330 deg), drag tangentially +66 deg (~4 steps of 16 deg)
    pod.scrub_arc(0, 82.0f, 330.0f, 66.0f, 6);
    assert(pod.node(0).engine.seat_life(0) == 44);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::MainLife);
    assert(pod.node(0).ui.editing_seat() == 0);

    // Tap center-left (-1) and center-right (+1)
    const int32_t cx = static_cast<int32_t>(res / 2);
    const int32_t cy = static_cast<int32_t>(res / 2);
    const int32_t off = ui::px_from_pct(res, 20.0f);
    pod.tap_xy(0, cx - off, cy);
    assert(pod.node(0).engine.seat_life(0) == 43);
    pod.tap_xy(0, cx + off, cy);
    assert(pod.node(0).engine.seat_life(0) == 44);
}

static void test_scenario_4_no_encoder_motion_arbitration() {
    run_scenario_4_at_res(360);
    run_scenario_4_at_res(240);
    std::printf("Scenario 4 (--no-encoder atan2 Rim Scrub vs Tap @360/240): PASSED\n");
}

static void test_scenario_6_cold_reboot_epoch_catchup() {
    HeadlessPod pod(50000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // Mutate P1=31 via 9 cmdr dmg from P2, and P2=24
    pod.node(0).engine.adjust_cmdr_damage(0, 1, false, 9, pod.now_ms());
    pod.node(1).engine.adjust_life(1, -16, pod.now_ms());
    pod.advance_time_ms(60);
    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.seat_life(0) == 31);
        assert(pod.node(i).engine.seat_life(1) == 24);
        assert(pod.node(i).engine.cmd_damage(0, 1).primary == 9);
    }

    // Destroy P3 and spawn a cold-booted replacement (game_epoch=0, seq=0, life=40)
    pod.destroy_node(2);
    pod.advance_time_ms(40);
    pod.replace_node(2, 2, 240, 0, false, true, false, 0x54535499U);
    assert(pod.node(2).engine.game_epoch() == 0);
    assert(pod.node(2).engine.seat_life(0) == 40);

    // Hello -> Beacon/StateSync exchange restores pod state onto P3 without resetting P1/P2/P4
    pod.advance_time_ms(80);
    assert(pod.node(2).engine.game_epoch() >= 1);
    assert(pod.node(2).engine.seat_life(0) == 31);
    assert(pod.node(2).engine.seat_life(1) == 24);
    assert(pod.node(2).engine.cmd_damage(0, 1).primary == 9);
    assert(pod.node(0).engine.seat_life(0) == 31);
    assert(pod.node(1).engine.seat_life(1) == 24);
    assert(pod.node(3).engine.seat_life(0) == 31);
    std::printf("Scenario 6 (Mid-Game Cold Reboot game_epoch Catch-Up): PASSED\n");
}

static void tap_sub_button(HeadlessPod& pod, size_t idx, uint8_t btn_idx) {
    int32_t bx = 0;
    int32_t by = 0;
    assert(pod.node(idx).ui.sub_button_center(btn_idx, bx, by));
    pod.tap_xy(idx, bx, by);
}

static void test_scenario_7_rng_overlay_lifecycle_and_detent_consume() {
    HeadlessPod pod(60000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.add_node(2, 240, 0, false, true, false);
    pod.add_node(3, 240, 0, false, true, true);
    pod.advance_time_ms(60);

    // Open TURN modal & tap D20 (btn 3)
    pod.tap_polar(0, 76.0f, 180.0f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::TurnDice);
    tap_sub_button(pod, 0, 3);

    // Active & still tumbling (< 350 ms)
    assert(pod.node(0).ui.is_rng_overlay_active());
    assert(!pod.node(0).ui.is_rng_overlay_settled());
    assert(pod.node(0).ui.rng_overlay_title_text() == "P1 ROLLED D20");

    // Advance past 350 ms tumble -> settles and all peers also synced RNG + opened overlay
    pod.advance_time_ms(380);
    assert(pod.node(0).ui.is_rng_overlay_active());
    assert(pod.node(0).ui.is_rng_overlay_settled());
    for (size_t i = 1; i < 4; ++i) {
        assert(pod.node(i).engine.table_rng().kind == core::RngKind::D20);
        assert(pod.node(i).ui.is_rng_overlay_active());
        assert(pod.node(i).ui.rng_overlay_title_text() == "P1 ROLLED D20");
    }

    // Return to MainLife while peer P2 holds open overlay; spin -1 detent dismisses WITHOUT changing life!
    pod.node(1).ui.set_screen_mode(ui::ScreenMode::MainLife, pod.now_ms());
    assert(pod.node(1).engine.seat_life(1) == 40);
    pod.inject_encoder(1, -1, 20);
    assert(!pod.node(1).ui.is_rng_overlay_active());
    assert(pod.node(1).engine.seat_life(1) == 40);

    // Tap AGAIN on settled P1 overlay (x = cx, y = cy + 35.5% dia) -> fresh rng stamp & re-opens tumble!
    const uint16_t stamp_before_again = pod.node(0).engine.table_rng().stamp;
    pod.tap_xy(0, 180, 180 + ui::px_from_pct(360, 35.5f));
    assert(pod.node(0).engine.table_rng().stamp != stamp_before_again);
    assert(pod.node(0).ui.is_rng_overlay_active());
    assert(!pod.node(0).ui.is_rng_overlay_settled());
    pod.advance_time_ms(380);
    assert(pod.node(0).ui.is_rng_overlay_settled());

    // Tap outside AGAIN (center) dismisses immediately while consuming the touch on no-encoder P3 too
    pod.tap_xy(0, 180, 180);
    assert(!pod.node(0).ui.is_rng_overlay_active());

    // Auto-dismiss after 5000 ms (tap D6/Coin, here Coin btn 5 in TurnDice)
    pod.node(0).ui.set_screen_mode(ui::ScreenMode::TurnDice, pod.now_ms());
    pod.advance_time_ms(20);
    tap_sub_button(pod, 0, 5);
    assert(pod.node(0).ui.is_rng_overlay_active());
    assert(pod.node(0).ui.rng_overlay_title_text() == "P1 FLIPPED COIN");
    pod.advance_time_ms(5060);
    assert(!pod.node(0).ui.is_rng_overlay_active());

    // Verify no-encoder touch-only dismiss consumes tap without mutating life
    pod.replace_node(2, 2, 240, 0, false, false /*no-encoder*/, false);
    pod.advance_time_ms(40);
    pod.node(2).engine.trigger_rng(2, core::RngKind::D6, 0x4242U, pod.now_ms());
    pod.advance_time_ms(380);
    assert(pod.node(2).ui.is_rng_overlay_active());
    assert(pod.node(2).engine.seat_life(2) == 40);
    pod.tap_xy(2, 80, 120); // Left half of 240x240: would be -1 life if leaked!
    assert(!pod.node(2).ui.is_rng_overlay_active());
    assert(pod.node(2).engine.seat_life(2) == 40);
    std::printf("Scenario 7 (RNG Takeover Overlay Tumble/AGAIN/Auto-Dismiss/Input-Consume): PASSED\n");
}

static void test_scenario_8_reset_hold_guard_and_modal_dock_hide() {
    HeadlessPod pod(70000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 360, 0, false, true, true);
    pod.advance_time_ms(60);

    pod.inject_encoder(0, -8, 20);
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.seat_life(0) == 32);
    assert(pod.node(0).ui.is_dock_visible());

    // Open TURN modal -> dock hides underneath
    pod.tap_polar(0, 76.0f, 180.0f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::TurnDice);
    assert(!pod.node(0).ui.is_dock_visible());

    // Short tap (< 1500 ms) and 700 ms hold on RESET (btn 6) MUST NOT reset!
    int32_t rx = 0, ry = 0;
    assert(pod.node(0).ui.sub_button_center(6, rx, ry));
    pod.tap_xy(0, rx, ry);
    assert(pod.node(0).engine.game_epoch() == 1);
    assert(pod.node(0).engine.seat_life(0) == 32);

    pod.node(0).hal.set_touch(true, rx, ry);
    pod.advance_time_ms(700);
    pod.node(0).hal.set_touch(false, rx, ry);
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.game_epoch() == 1);
    assert(pod.node(0).engine.seat_life(0) == 32);

    // Continuous 1600 ms hold (>= 1500 ms) on RESET wipes game cleanly
    pod.node(0).hal.set_touch(true, rx, ry);
    pod.advance_time_ms(1600);
    pod.node(0).hal.set_touch(false, rx, ry);
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.game_epoch() == 2);
    assert(pod.node(0).engine.seat_life(0) == 40);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::MainLife);
    assert(pod.node(0).ui.is_dock_visible());
    std::printf("Scenario 8 (Modal Dock Hide + 1.5s RESET Hold Guard): PASSED\n");
}

static void test_scenario_9_two_page_counters_and_storm_turn_reset() {
    HeadlessPod pod(80000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 240, 0, false, true, false);
    pod.advance_time_ms(60);

    // Open CTR (bottom-left dock pill: r=76%, clock=209 deg)
    pod.tap_polar(0, 76.0f, 209.0f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::Counters);
    assert(pod.node(0).ui.counter_page() == 0);
    assert(!pod.node(0).ui.is_dock_visible());

    // Page 0: EXP (btn 4) +3, Energy (btn 3) +2, Monarch (btn 6) toggle & select
    int32_t tax1_x = 0, tax1_y = 0;
    assert(pod.node(0).ui.sub_button_center(5, tax1_x, tax1_y));
    tap_sub_button(pod, 0, 4);
    assert(pod.node(0).ui.selected_counter() == core::FieldKind::Experience);
    pod.inject_encoder(0, 3, 20);
    tap_sub_button(pod, 0, 3);
    pod.inject_encoder(0, 2, 20);
    tap_sub_button(pod, 0, 6);
    assert(pod.node(0).engine.seat_counters(0).experience == 3);
    assert(pod.node(0).engine.seat_counters(0).energy == 2);
    assert(pod.node(0).engine.monarch_seat() == 0);
    assert(pod.node(0).ui.selected_counter() == core::FieldKind::Monarch);
    assert(pod.node(0).ui.sub_title_text() == "P1 MONARCH 1/2");
    assert(pod.node(0).ui.sub_value_text() == "ON");

    // Switch to Page 2 via MORE (btn 8) and verify TAX2 sits at exact same (x, y) as TAX
    tap_sub_button(pod, 0, 8);
    assert(pod.node(0).ui.counter_page() == 1);
    int32_t tax2_x = 0, tax2_y = 0;
    assert(pod.node(0).ui.sub_button_center(5, tax2_x, tax2_y));
    assert(tax1_x == tax2_x && tax1_y == tax2_y);

    // Page 1: Storm (btn 3) +4, Ring (btn 4) +2, Tax Partner (btn 5) +1, Speed (btn 6) +3, Blessing (btn 7), Day/Night (btn 9)
    tap_sub_button(pod, 0, 3);
    pod.inject_encoder(0, 4, 20);
    tap_sub_button(pod, 0, 4);
    pod.inject_encoder(0, 2, 20);
    tap_sub_button(pod, 0, 5);
    assert(pod.node(0).ui.selected_counter() == core::FieldKind::TaxPartner);
    pod.inject_encoder(0, 1, 20);
    tap_sub_button(pod, 0, 6);
    assert(pod.node(0).ui.selected_counter() == core::FieldKind::Speed);
    pod.inject_encoder(0, 3, 20);
    tap_sub_button(pod, 0, 7);
    tap_sub_button(pod, 0, 9);
    pod.advance_time_ms(40);

    for (size_t i = 0; i < 2; ++i) {
        assert(pod.node(i).engine.storm_count() == 4);
        assert(pod.node(i).engine.seat_counters(0).ring_tier == 2);
        assert(pod.node(i).engine.seat_counters(0).speed == 3);
        assert(pod.node(i).engine.seat_counters(0).tax_partner_steps == 1);
        assert(pod.node(i).engine.seat_counters(0).citys_blessing);
        assert(pod.node(i).engine.day_night() == core::DayNight::Day);
    }

    // Pass turn -> Storm auto-resets to 0 while Day persists
    pod.node(0).engine.pass_turn(pod.now_ms());
    pod.advance_time_ms(40);
    assert(pod.node(0).engine.storm_count() == 0);
    assert(pod.node(1).engine.storm_count() == 0);
    assert(pod.node(1).engine.day_night() == core::DayNight::Day);
    std::printf("Scenario 9 (2-Page Counters + Storm Auto-Reset on Turn Pass): PASSED\n");
}

static void test_scenario_10_pin_arrows_find_and_new_game_selector() {
    HeadlessPod pod(90000ULL);
    pod.add_node(0, 360, 0, true, true, true);
    pod.add_node(1, 240, 0, false, true, false);
    pod.advance_time_ms(60);

    // Seed observed nearby pod packets so FIND picks an unoccupied PIN
    pod.node(0).engine.observe_nearby_pod(2468, 6, pod.now_ms());
    assert(pod.node(0).engine.nearby_pod_count(pod.now_ms()) == 1);

    // Open POD/QR (bottom-right dock pill: r=76%, clock=151 deg) and tap PIN (btn 0)
    pod.tap_polar(0, 76.0f, 151.0f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::PodQr);
    tap_sub_button(pod, 0, 0);
    assert(pod.node(0).ui.is_editing_pin());
    assert(pod.node(0).ui.pin_digit_cursor() == 0);
    assert(pod.node(0).ui.sub_value_text() == "[0] 0 0 0");

    // Side '>' arrow (btn 3) moves right, '+' (btn 2) increments digit 1 -> [1]
    tap_sub_button(pod, 0, 3);
    assert(pod.node(0).ui.pin_digit_cursor() == 1);
    assert(pod.node(0).ui.sub_value_text() == "0 [0] 0 0");
    tap_sub_button(pod, 0, 2);
    assert(pod.node(0).ui.sub_value_text() == "0 [1] 0 0");

    // Side '<' arrow (btn 0) wraps cleanly 1 -> 0 -> 3
    tap_sub_button(pod, 0, 0);
    assert(pod.node(0).ui.pin_digit_cursor() == 0);
    tap_sub_button(pod, 0, 0);
    assert(pod.node(0).ui.pin_digit_cursor() == 3);
    assert(pod.node(0).ui.sub_value_text() == "0 1 0 [0]");

    // FIND (btn 4) finds free PIN != 2468, SAVE (btn 6) commits to engine + NVS
    tap_sub_button(pod, 0, 4);
    tap_sub_button(pod, 0, 6);
    assert(!pod.node(0).ui.is_editing_pin());
    const uint16_t saved_pin = pod.node(0).engine.pod_id();
    assert(saved_pin >= 1000 && saved_pin <= 9999);
    assert(saved_pin != 2468);
    uint16_t nvs_pin = 0;
    assert(pod.node(0).nvs.load_pod_pin(nvs_pin) && nvs_pin == saved_pin);

    // Exit POD and open TURN -> NEW (btn 8) -> configure 5P · 30 LIFE -> START (btn 7)
    tap_sub_button(pod, 0, 3);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::MainLife);
    pod.tap_polar(0, 76.0f, 180.0f);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::TurnDice);
    tap_sub_button(pod, 0, 8);
    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::NewGame);

    tap_sub_button(pod, 0, 2); // 4P -> 5P
    tap_sub_button(pod, 0, 5); // Starting life = 30
    assert(pod.node(0).ui.sub_value_text().find("5P") != std::string_view::npos);
    assert(pod.node(0).ui.sub_value_text().find("30") != std::string_view::npos);
    tap_sub_button(pod, 0, 7); // START

    assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::MainLife);
    assert(pod.node(0).engine.seat_count() == 5);
    assert(pod.node(0).engine.table_config().starting_life == 30);
    assert(pod.node(0).engine.seat_life(4) == 30);
    std::printf("Scenario 10 (PIN Side Arrows + FIND + NewGame Selector): PASSED\n");
}

int main() {
    test_scenario_1_spin_anchor_and_delta_preview();
    test_scenario_2_cmdr_damage_and_auto_revert();
    test_scenario_3_long_press_proxy_edit();
    test_scenario_4_no_encoder_motion_arbitration();
    test_scenario_6_cold_reboot_epoch_catchup();
    test_scenario_7_rng_overlay_lifecycle_and_detent_consume();
    test_scenario_8_reset_hold_guard_and_modal_dock_hide();
    test_scenario_9_two_page_counters_and_storm_turn_reset();
    test_scenario_10_pin_arrows_find_and_new_game_selector();
    std::printf("test_ui_torture: ALL SCENARIOS PASSED\n");
    return 0;
}
