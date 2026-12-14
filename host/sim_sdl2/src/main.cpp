#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "core/ota_manifest.hpp"
#include "open_dial_version.h"
#include "wire/match_recovery.hpp"
#include "wire/packets.hpp"
#include "ui/commander_ui.hpp"
#include "sdl_board_hal.hpp"
#include "sim_ota_client.hpp"
#include "udp_peer_transport.hpp"
#include "file_nvs_store.hpp"
#include "lan_ip_resolver.hpp"
#include "png_dump.hpp"
#include "posix_ws_server.hpp"

#include "lvgl.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

struct SimFramebuffer {
    uint16_t w{360};
    uint16_t h{360};
    core::ScreenRotation rot{core::ScreenRotation::Rot0};
    std::vector<uint16_t> pixels;
};

SimFramebuffer g_fb;

void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    const uint16_t* src = reinterpret_cast<const uint16_t*>(px_map);
    const int32_t row_w = area->x2 - area->x1 + 1;
    if (g_fb.rot == core::ScreenRotation::Rot0) {
        for (int32_t y = area->y1; y <= area->y2; ++y) {
            std::memcpy(&g_fb.pixels[static_cast<size_t>(y) * g_fb.w + static_cast<size_t>(area->x1)],
                        src, static_cast<size_t>(row_w) * sizeof(uint16_t));
            src += row_w;
        }
    } else {
        for (int32_t y = area->y1; y <= area->y2; ++y) {
            for (int32_t x = area->x1; x <= area->x2; ++x) {
                int32_t px = 0, py = 0;
                ui::map_logical_to_physical(g_fb.rot, g_fb.w, g_fb.h, x, y, px, py);
                g_fb.pixels[static_cast<size_t>(py) * g_fb.w + static_cast<size_t>(px)] = *src++;
            }
        }
    }
    lv_display_flush_ready(disp);
}

uint64_t steady_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

struct SimCliOpts {
    uint8_t seat{0};
    uint16_t res{360};
    uint16_t pin{0};
    bool pin_explicit{false};
    bool has_encoder{true};
    bool has_psram{true};
    bool has_button{false};
    bool is_host{false};
    bool host_explicit{false};
    bool ws_server_explicit{false};
    uint16_t http_port{8080};
    uint16_t udp_port{44444};
    const char* advertise_ip_arg{nullptr};
    const char* nvs_file_arg{nullptr};
    const char* ota_manifest_arg{nullptr};
    const char* headless_dump_path{nullptr};
    const char* state_dump_path{nullptr};
    int headless_ticks{40};
    int auto_delta{0};
    int auto_cmdr_src{-1};
    bool demo_chips{false};
    bool demo_owner{false};
    bool initial_pin_edit{false};
    int cli_theme{-1};
    int cli_rot{-1};
    uint8_t initial_ctr_page{0};
    core::RngKind demo_rng{core::RngKind::None};
    ui::ScreenMode initial_screen{ui::ScreenMode::MainLife};
};

SimCliOpts parse_cli_args(int argc, char** argv) {
    SimCliOpts o{};
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--seat") == 0 && i + 1 < argc) {
            o.seat = static_cast<uint8_t>(std::atoi(argv[++i]) % core::kMaxSeats);
        } else if (std::strcmp(argv[i], "--res") == 0 && i + 1 < argc) {
            o.res = static_cast<uint16_t>(std::atoi(argv[++i]));
            if (o.res < 160) o.res = 240;
        } else if (std::strcmp(argv[i], "--pin") == 0 && i + 1 < argc) {
            o.pin = static_cast<uint16_t>(std::atoi(argv[++i]) % 10000);
            o.pin_explicit = true;
        } else if (std::strcmp(argv[i], "--no-encoder") == 0) {
            o.has_encoder = false;
        } else if (std::strcmp(argv[i], "--no-psram") == 0) {
            o.has_psram = false;
        } else if (std::strcmp(argv[i], "--button") == 0) {
            o.has_button = true;
        } else if (std::strcmp(argv[i], "--host") == 0) {
            o.is_host = true;
            o.host_explicit = true;
        } else if (std::strcmp(argv[i], "--ws-server") == 0) {
            o.ws_server_explicit = true;
        } else if ((std::strcmp(argv[i], "--http-port") == 0 || std::strcmp(argv[i], "--port") == 0) && i + 1 < argc) {
            o.http_port = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--advertise-ip") == 0 && i + 1 < argc) {
            o.advertise_ip_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--udp-port") == 0 && i + 1 < argc) {
            o.udp_port = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--headless-dump") == 0 && i + 1 < argc) {
            o.headless_dump_path = argv[++i];
        } else if (std::strcmp(argv[i], "--dump-state") == 0 && i + 1 < argc) {
            o.state_dump_path = argv[++i];
        } else if (std::strcmp(argv[i], "--headless-ticks") == 0 && i + 1 < argc) {
            o.headless_ticks = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--auto-delta") == 0 && i + 1 < argc) {
            o.auto_delta = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--auto-cmdr-from") == 0 && i + 1 < argc) {
            o.auto_cmdr_src = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--demo-chips") == 0) {
            o.demo_chips = true;
        } else if (std::strcmp(argv[i], "--demo-owner") == 0) {
            o.demo_owner = true;
        } else if (std::strcmp(argv[i], "--nvs-file") == 0 && i + 1 < argc) {
            o.nvs_file_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--ota-manifest") == 0 && i + 1 < argc) {
            o.ota_manifest_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            const char* th = argv[++i];
            if (std::strcmp(th, "oled") == 0) o.cli_theme = static_cast<int>(core::ThemeStyle::OledBlack);
            else if (std::strcmp(th, "mana") == 0) o.cli_theme = static_cast<int>(core::ThemeStyle::ManaRadialGlow);
            else if (std::strcmp(th, "chrono") == 0) o.cli_theme = static_cast<int>(core::ThemeStyle::ChronoTickRing);
        } else if (std::strcmp(argv[i], "--rot") == 0 && i + 1 < argc) {
            const int r = std::atoi(argv[++i]);
            if (r == 90) o.cli_rot = static_cast<int>(core::ScreenRotation::Rot90);
            else if (r == 180) o.cli_rot = static_cast<int>(core::ScreenRotation::Rot180);
            else if (r == 270) o.cli_rot = static_cast<int>(core::ScreenRotation::Rot270);
            else o.cli_rot = static_cast<int>(core::ScreenRotation::Rot0);
        } else if (std::strcmp(argv[i], "--screen") == 0 && i + 1 < argc) {
            const char* s = argv[++i];
            if (std::strcmp(s, "cmdr") == 0) o.initial_screen = ui::ScreenMode::CmdrDamage;
            else if (std::strcmp(s, "counters") == 0) o.initial_screen = ui::ScreenMode::Counters;
            else if (std::strcmp(s, "counters2") == 0) {
                o.initial_screen = ui::ScreenMode::Counters;
                o.initial_ctr_page = 1;
            } else if (std::strcmp(s, "turn") == 0) o.initial_screen = ui::ScreenMode::TurnDice;
            else if (std::strcmp(s, "newgame") == 0) o.initial_screen = ui::ScreenMode::NewGame;
            else if (std::strcmp(s, "pinedit") == 0) {
                o.initial_screen = ui::ScreenMode::PodQr;
                o.initial_pin_edit = true;
            } else if (std::strcmp(s, "qr") == 0) o.initial_screen = ui::ScreenMode::PodQr;
            else if (std::strcmp(s, "d20") == 0) o.demo_rng = core::RngKind::D20;
            else if (std::strcmp(s, "d6") == 0) o.demo_rng = core::RngKind::D6;
            else if (std::strcmp(s, "coin") == 0) o.demo_rng = core::RngKind::Coin;
        }
    }
    if (!o.host_explicit && o.seat == 0) o.is_host = true;
    return o;
}
} // namespace
