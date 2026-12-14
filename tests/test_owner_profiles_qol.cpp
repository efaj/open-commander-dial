#include "file_nvs_store.hpp"
#include "headless_pod_harness.hpp"
#include "posix_ws_server.hpp"
#include "web/json_bridge.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

using namespace test_harness;

namespace {

int connect_http(uint16_t port, sim::PosixWsServer& srv, core::CommanderEngine& eng,
                 const hal::BoardCapabilities& caps, uint64_t& now_ms) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);

    const int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc < 0) {
        for (int i = 0; i < 20; ++i) {
            now_ms += 10;
            srv.poll_once(eng, caps, now_ms);
            pollfd pfd{fd, POLLOUT, 0};
            if (poll(&pfd, 1, 0) > 0) {
                int err = 0;
                socklen_t elen = sizeof(err);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
                assert(err == 0);
                break;
            }
        }
    }
    return fd;
}

std::string http_exchange(uint16_t port, const std::string& req, sim::PosixWsServer& srv,
                          core::CommanderEngine& eng, const hal::BoardCapabilities& caps, uint64_t& now_ms) {
    const int fd = connect_http(port, srv, eng, caps, now_ms);
    size_t sent = 0;
    while (sent < req.size()) {
        const ssize_t n = send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else {
            now_ms += 10;
            srv.poll_once(eng, caps, now_ms);
        }
    }

    std::string resp;
    char tmp[2048];
    for (int i = 0; i < 40; ++i) {
        now_ms += 10;
        srv.poll_once(eng, caps, now_ms);
        const ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            resp.append(tmp, static_cast<size_t>(n));
        } else if (n == 0) {
            break;
        }
    }
    close(fd);
    return resp;
}

core::DeviceOwnerConfig make_owner_cfg(const char* nick, const char* tag, uint8_t color_id,
                                       core::ThemeStyle style = core::ThemeStyle::OledBlack) {
    core::DeviceOwnerConfig cfg{};
    core::sanitize_ascii_field(nick, cfg.nickname, 12, false);
    core::sanitize_ascii_field(tag, cfg.arc_tag, 4, true);
    cfg.preferred_color_id = color_id;
    cfg.profile_rev = 2;
    cfg.theme.style = style;
    return cfg;
}

} // namespace

static void test_scenario_1_nvs_file_and_owner_http_roundtrip() {
    const char* nvs_path = "/tmp/ocd_test_owner_nvs.bin";
    std::remove(nvs_path);

    hal::BoardCapabilities caps{};
    caps.board_id = "jc3636f118_s31";
    caps.isa_name = "riscv32";
    caps.chip_name = "esp32s31";
    caps.screen_width = 360;
    caps.screen_height = 360;
    caps.is_round = true;
    caps.has_psram = true;
    caps.has_rotary_encoder = true;

    uint64_t now_ms = 10000ULL;
    {
        sim::FileNvsStore nvs1(nvs_path);
        nvs1.save_pod_pin(4279);

        core::CommanderEngine eng1;
        eng1.attach_nvs(&nvs1);
        eng1.init(0x11223344U, 0, 4279, true, now_ms);

        sim::PosixWsServer srv;
        assert(srv.start(0));
        const uint16_t port = srv.bound_port();
        assert(port != 0);

        const std::string body =
            "{\"nickname\":\"Emmanuel\",\"arc_tag\":\"EMMA\",\"color\":4,\"theme\":1,"
            "\"pulse\":true,\"active_deck\":0,"
            "\"hw\":{\"rot\":2,\"bright\":90,\"dim\":10,\"timeout\":30,\"haptic\":1,"
            "\"buzz\":true,\"invert\":true,\"accel\":true},"
            "\"decks\":[{\"used\":true,\"name\":\"Tasigur\",\"mana\":22,\"partner\":true,"
            "\"auto\":false,\"focus\":9},{\"used\":false,\"name\":\"\",\"mana\":0,"
            "\"partner\":false,\"auto\":true,\"focus\":6}]}";

        // Wrong PIN rejected (403)
        const std::string bad_post =
            "POST /api/owner?pin=0000 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        assert(http_exchange(port, bad_post, srv, eng1, caps, now_ms).find("403") != std::string::npos);

        // Valid PIN persists to FileNvsStore
        const std::string ok_post =
            "POST /api/owner?pin=4279 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        const std::string post_resp = http_exchange(port, ok_post, srv, eng1, caps, now_ms);
        assert(post_resp.find("200 OK") != std::string::npos);
        assert(post_resp.find("\"nickname\":\"Emmanuel\"") != std::string::npos);
        assert(post_resp.find("\"name\":\"Tasigur\"") != std::string::npos);

        // GET /api/owner verifies PIN check + echoed config
        const std::string bad_get =
            "GET /api/owner?pin=0000 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        assert(http_exchange(port, bad_get, srv, eng1, caps, now_ms).find("403") != std::string::npos);

        const std::string ok_get =
            "GET /api/owner?pin=4279 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        const std::string get_resp = http_exchange(port, ok_get, srv, eng1, caps, now_ms);
        assert(get_resp.find("200 OK") != std::string::npos);
        assert(get_resp.find("\"arc_tag\":\"EMMA\"") != std::string::npos);
        assert(get_resp.find("\"rot\":2") != std::string::npos);
        assert(get_resp.find("\"timeout\":30") != std::string::npos);
        assert(eng1.seat_counters(0).has_partner);
        assert(!eng1.seat_counters(0).auto_cmdr_life_sub);
        srv.stop();
    }

    // Cold-boot from the same --nvs-file path
    {
        sim::FileNvsStore nvs2(nvs_path);
        uint16_t loaded_pin = 0;
        assert(nvs2.load_pod_pin(loaded_pin));
        assert(loaded_pin == 4279);

        core::CommanderEngine eng2;
        eng2.attach_nvs(&nvs2);
        eng2.init(0x11223344U, 0, loaded_pin, true, now_ms + 5000ULL);

        const auto& cfg = eng2.owner_config();
        assert(std::string_view(cfg.nickname) == "Emmanuel");
        assert(std::string_view(cfg.arc_tag) == "EMMA");
        assert(cfg.preferred_color_id == 4);
        assert(cfg.theme.style == core::ThemeStyle::ManaRadialGlow);
        assert(cfg.theme.ambient_turn_pulse);
        assert(cfg.active_deck_slot == 0);
        assert(cfg.decks[0].used);
        assert(std::string_view(cfg.decks[0].deck_name) == "Tasigur");
        assert(cfg.decks[0].mana_mask == 22);
        assert(cfg.decks[0].partner_enabled);
        assert(!cfg.decks[0].auto_cmdr_life);
        assert(cfg.decks[0].default_counter_focus == core::FieldKind::Experience);
        assert(cfg.hw.rotation == core::ScreenRotation::Rot180);
        assert(cfg.hw.dim.active_brightness_pct == 90);
        assert(cfg.hw.dim.dim_brightness_pct == 10);
        assert(cfg.hw.dim.dim_timeout_sec == 30);
        assert(cfg.hw.haptic_level == core::HapticLevel::LightTick);
        assert(cfg.hw.turn_alert_haptic);
        assert(cfg.hw.rotary.invert_direction);
        assert(cfg.hw.rotary.fast_spin_accel);

        assert(eng2.seat_counters(0).has_partner);
        assert(!eng2.seat_counters(0).auto_cmdr_life_sub);
        assert(std::string_view(eng2.seat_profile(0).nickname) == "Emmanuel");
        assert(std::string_view(eng2.seat_profile(0).deck_name) == "Tasigur");
    }

    std::remove(nvs_path);
    std::printf("Owner Scenario 1 (FileNvsStore + /api/owner Cold-Boot Round-Trip): PASSED\n");
}

static void test_scenario_2_pod_sync_color_dedup_and_ram_guests() {
    HeadlessPod pod(20000ULL);
    pod.add_node(0, 360, 4279, true, true, true, 0xA0000001U);
    pod.add_node(1, 360, 4279, false, true, true, 0xA0000002U);
    pod.advance_time_ms(60);

    // Both physical dials request preferred_color_id = 4 (Violet)
    pod.node(0).engine.set_owner_config(make_owner_cfg("Emmanuel", "EMMA", 4), pod.now_ms(), true);
    pod.node(1).engine.set_owner_config(make_owner_cfg("Saorla", "SAOR", 4), pod.now_ms(), true);
    pod.advance_time_ms(600);

    // Apply 2 RAM-only guest profiles via Host WS intent (Seat 2 also wants Violet 4)
    assert(web::apply_phone_intent_json(
        pod.node(0).engine,
        "{\"op\":\"guest_profile\",\"seat\":2,\"name\":\"Kai\",\"tag\":\"KAI\",\"color\":4,\"deck\":\"Atraxa\",\"mana\":15}",
        pod.now_ms()));
    assert(web::apply_phone_intent_json(
        pod.node(0).engine,
        "{\"op\":\"guest_profile\",\"seat\":3,\"name\":\"Mira\",\"tag\":\"MIRA\",\"color\":5,\"deck\":\"Urza\",\"mana\":2}",
        pod.now_ms()));

    // Must reject guest_profile overwrite on a physical-dial-owned seat
    assert(!web::apply_phone_intent_json(
        pod.node(0).engine,
        "{\"op\":\"guest_profile\",\"seat\":1,\"name\":\"Spoof\",\"tag\":\"SPF\",\"color\":0,\"deck\":\"\",\"mana\":0}",
        pod.now_ms()));
    pod.advance_time_ms(600);

    // Verify all 4 seat profiles synced across both physical nodes & distinct colors assigned
    for (size_t i = 0; i < 2; ++i) {
        const auto& eng = pod.node(i).engine;
        assert(std::string_view(eng.seat_profile(0).nickname) == "Emmanuel");
        assert(std::string_view(eng.seat_profile(1).nickname) == "Saorla");
        assert(std::string_view(eng.seat_profile(2).nickname) == "Kai");
        assert(std::string_view(eng.seat_profile(2).deck_name) == "Atraxa");
        assert(eng.seat_profile(2).is_ephemeral_guest);
        assert(std::string_view(eng.seat_profile(3).nickname) == "Mira");
        assert(std::string_view(eng.seat_profile(3).deck_name) == "Urza");
        assert(eng.seat_profile(3).is_ephemeral_guest);

        // Deterministic color de-duplication: seat 0 keeps Violet (4), seats 0..3 all unique
        assert(eng.effective_seat_color(0) == 4);
        assert(eng.effective_seat_color(1) != 4);
        uint8_t seen[core::kMaxPaletteColors]{};
        for (uint8_t s = 0; s < 4; ++s) {
            const uint8_t c = eng.effective_seat_color(s);
            assert(c < core::kMaxPaletteColors);
            assert(seen[c] == 0);
            seen[c] = 1;
        }
    }

    // Snapshot NVS stores and cold-reboot both physical nodes
    const MemoryNvsStore host_nvs = pod.node(0).nvs;
    const MemoryNvsStore peer_nvs = pod.node(1).nvs;
    pod.replace_node(0, 0, 360, 4279, true, true, true, 0xA0000001U, &host_nvs);
    pod.replace_node(1, 1, 360, 4279, false, true, true, 0xA0000002U, &peer_nvs);
    pod.advance_time_ms(600);

    // Physical owner NVS configs survive reboot; ephemeral RAM guest seats reset cleanly
    assert(std::string_view(pod.node(0).engine.seat_profile(0).nickname) == "Emmanuel");
    assert(std::string_view(pod.node(0).engine.seat_profile(1).nickname) == "Saorla");
    assert(std::string_view(pod.node(1).engine.seat_profile(0).nickname) == "Emmanuel");
    assert(std::string_view(pod.node(1).engine.seat_profile(1).nickname) == "Saorla");
    assert(pod.node(0).engine.seat_profile(2).nickname[0] == '\0');
    assert(!pod.node(0).engine.seat_profile(2).is_ephemeral_guest);
    assert(pod.node(0).engine.seat_profile(3).nickname[0] == '\0');
    assert(!pod.node(0).engine.seat_profile(3).is_ephemeral_guest);
    std::printf("Owner Scenario 2 (SeatProfile Sync, Color De-Dup & Ephemeral RAM Guests): PASSED\n");
}

static void test_scenario_3_deck_preset_application() {
    HeadlessPod pod(30000ULL);
    pod.add_node(0, 360, 1234, true, true, true, 0xB0000001U);
    pod.add_node(1, 360, 1234, false, true, true, 0xB0000002U);
    pod.advance_time_ms(60);

    core::DeviceOwnerConfig cfg = make_owner_cfg("Emmanuel", "EMMA", 2);
    cfg.decks[1].used = true;
    core::sanitize_ascii_field("TymnaKraum", cfg.decks[1].deck_name, 16, false);
    cfg.decks[1].mana_mask = core::kManaW | core::kManaU | core::kManaB | core::kManaR;
    cfg.decks[1].partner_enabled = true;
    cfg.decks[1].auto_cmdr_life = false;
    cfg.decks[1].default_counter_focus = core::FieldKind::Experience;
    pod.node(0).engine.set_owner_config(cfg, pod.now_ms(), true);
    pod.advance_time_ms(80);

    assert(web::apply_phone_intent_json(pod.node(0).engine, "{\"op\":\"load_deck\",\"slot\":1}", pod.now_ms()));
    pod.advance_time_ms(600);

    assert(pod.node(0).engine.seat_counters(0).has_partner);
    assert(!pod.node(0).engine.seat_counters(0).auto_cmdr_life_sub);
    assert(pod.node(0).engine.seat_profile(0).mana_mask == (core::kManaW | core::kManaU | core::kManaB | core::kManaR));
    assert(std::string_view(pod.node(1).engine.seat_profile(0).deck_name) == "TymnaKraum");
    assert(pod.node(1).engine.seat_counters(0).has_partner);

    // Opening Counters mode defaults to deck's Experience counter on Page 1 (page index 0)
    pod.node(0).ui.set_screen_mode(ui::ScreenMode::Counters, pod.now_ms());
    pod.advance_time_ms(40);
    assert(pod.node(0).ui.selected_counter() == core::FieldKind::Experience);
    assert(pod.node(0).ui.counter_page() == 0);
    std::printf("Owner Scenario 3 (Deck Preset Partner/AutoLife/Focus/Sync): PASSED\n");
}

static void test_scenario_4_qol_physics() {
    // 4A. Rot180 touch transform + clockwise rim scrub on --no-encoder puck
    {
        HeadlessPod pod(40000ULL);
        pod.add_node(0, 360, 0, true, false /*no-encoder*/, true, 0xC0000001U);
        pod.advance_time_ms(60);

        core::DeviceOwnerConfig cfg = make_owner_cfg("TouchOwner", "TOUC", 0);
        cfg.hw.rotation = core::ScreenRotation::Rot180;
        pod.node(0).engine.set_owner_config(cfg, pod.now_ms(), true);
        pod.advance_time_ms(40);

        // Logical top-center (r=75%, deg=0 -> Seat 2) mapped to rotated physical coords
        int32_t lx = 0, ly = 0, px = 0, py = 0;
        pod.polar_xy(pod.node(0), 75.0f, 0.0f, lx, ly);
        ui::map_logical_to_physical(core::ScreenRotation::Rot180, 360, 360, lx, ly, px, py);
        assert(py > 270); // Visually top under 180-deg flip corresponds to raw bottom touch!
        pod.tap_xy(0, px, py);
        assert(pod.node(0).ui.screen_mode() == ui::ScreenMode::CmdrDamage);
        assert(pod.node(0).ui.cmdr_source_seat() == 2);

        // Return to MainLife and scrub clockwise (logical 300 -> 360 deg mapped via Rot180)
        pod.node(0).ui.set_screen_mode(ui::ScreenMode::MainLife, pod.now_ms());
        pod.advance_time_ms(40);
        pod.polar_xy(pod.node(0), 82.0f, 300.0f, lx, ly);
        ui::map_logical_to_physical(core::ScreenRotation::Rot180, 360, 360, lx, ly, px, py);
        pod.node(0).hal.set_touch(true, px, py);
        pod.advance_time_ms(20);
        for (int s = 1; s <= 6; ++s) {
            const float deg = 300.0f + 10.0f * static_cast<float>(s);
            pod.polar_xy(pod.node(0), 82.0f, deg, lx, ly);
            ui::map_logical_to_physical(core::ScreenRotation::Rot180, 360, 360, lx, ly, px, py);
            pod.node(0).hal.set_touch(true, px, py);
            pod.advance_time_ms(20);
        }
        pod.node(0).hal.set_touch(false, px, py);
        pod.advance_time_ms(40);
        assert(pod.node(0).engine.seat_life(0) > 40);
    }

    // 4B. Idle-dim wake consumption, invert_direction, fast_spin_accel & single-shot turn_alert_haptic
    {
        HeadlessPod pod(50000ULL);
        pod.add_node(0, 360, 0, true, true, true, 0xD0000001U);
        pod.add_node(1, 360, 0, false, true, true, 0xD0000002U);
        pod.advance_time_ms(60);

        core::DeviceOwnerConfig cfg = make_owner_cfg("SpinOwner", "SPIN", 1);
        cfg.hw.dim = {85, 15, 30};
        cfg.hw.rotary.invert_direction = false;
        cfg.hw.rotary.fast_spin_accel = true;
        cfg.hw.turn_alert_haptic = true;
        pod.node(0).engine.set_owner_config(cfg, pod.now_ms(), true);

        core::DeviceOwnerConfig peer_cfg = make_owner_cfg("PeerOne", "PONE", 2);
        peer_cfg.hw.turn_alert_haptic = true;
        peer_cfg.hw.dim.dim_timeout_sec = 0;
        pod.node(1).engine.set_owner_config(peer_cfg, pod.now_ms(), true);
        pod.advance_time_ms(100);

        // Advance past 30s idle dim timeout
        pod.advance_time_ms(30500);
        assert(pod.node(0).ui.is_dimmed());
        assert(pod.node(0).hal.last_backlight_pct() == 15);

        // First rotary detent wakes backlight to 85% and MUST be consumed without changing life
        pod.inject_encoder(0, 1, 20);
        assert(!pod.node(0).ui.is_dimmed());
        assert(pod.node(0).hal.last_backlight_pct() == 85);
        assert(pod.node(0).engine.seat_life(0) == 40);

        // Second detent 100ms later mutates life normally (+1 -> 41)
        pod.advance_time_ms(100);
        pod.inject_encoder(0, 1, 20);
        assert(pod.node(0).engine.seat_life(0) == 41);

        // Enable invert_direction + fast_spin_accel
        cfg.hw.rotary.invert_direction = true;
        cfg.hw.rotary.fast_spin_accel = true;
        pod.node(0).engine.set_owner_config(cfg, pod.now_ms(), true);
        pod.advance_time_ms(120);

        // Normal spacing (>80ms): inverted +1 -> -1 (41 -> 40)
        pod.inject_encoder(0, 1, 20);
        assert(pod.node(0).engine.seat_life(0) == 40);

        // Fast spacing (20ms < 35ms): inverted +1 -> -5 (40 -> 35)
        pod.inject_encoder(0, 1, 20);
        assert(pod.node(0).engine.seat_life(0) == 35);

        // Back to slow spacing (>80ms): inverted +1 -> -1 (35 -> 34)
        pod.advance_time_ms(100);
        pod.inject_encoder(0, 1, 20);
        assert(pod.node(0).engine.seat_life(0) == 34);

        // Single-shot Turn Alert Haptic on Peer seat 1 across repeated sync/beacon intervals
        pod.node(1).hal.clear_haptic_counts();
        pod.node(0).engine.pass_turn(pod.now_ms()); // active_seat 0 -> 1
        pod.advance_time_ms(1200);
        assert(pod.node(1).engine.turn().active_seat == 1);
        assert(pod.node(1).hal.haptic_count(hal::HapticEffect::AlertDouble) == 1);
    }

    std::printf("Owner Scenario 4 (Rot180 Touch/Scrub, Wake-Consume, Invert+FastSpin, Turn Buzz): PASSED\n");
}

int main() {
    test_scenario_1_nvs_file_and_owner_http_roundtrip();
    test_scenario_2_pod_sync_color_dedup_and_ram_guests();
    test_scenario_3_deck_preset_application();
    test_scenario_4_qol_physics();
    std::printf("test_owner_profiles_qol: ALL SCENARIOS PASSED\n");
    return 0;
}
