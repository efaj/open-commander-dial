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

void apply_demo_options(const SimCliOpts& opt, core::CommanderEngine& engine, uint64_t t0) {
    if (opt.demo_owner || opt.cli_theme >= 0 || opt.cli_rot >= 0) {
        core::DeviceOwnerConfig cfg = engine.owner_config();
        if (opt.demo_owner) {
            std::snprintf(cfg.nickname, sizeof(cfg.nickname), "Emmanuel");
            std::snprintf(cfg.arc_tag, sizeof(cfg.arc_tag), "EMMA");
            cfg.preferred_color_id = 4;
            cfg.theme.ambient_turn_pulse = true;
            cfg.decks[0].used = true;
            std::snprintf(cfg.decks[0].deck_name, sizeof(cfg.decks[0].deck_name), "Tasigur");
            cfg.decks[0].mana_mask = core::kManaU | core::kManaB | core::kManaG;
            cfg.decks[0].default_counter_focus = core::FieldKind::Experience;
            cfg.active_deck_slot = 0;
            engine.set_guest_seat_profile(1, "Saorla", "SAOR", 0, "Kinnan", core::kManaU | core::kManaG, t0);
            engine.set_guest_seat_profile(2, "Marcus", "MARC", 2, "Edgar",
                                          core::kManaW | core::kManaB | core::kManaR, t0);
            engine.set_guest_seat_profile(3, "Elena", "ELEN", 1, "Prosper", core::kManaB | core::kManaR, t0);
        }
        if (opt.cli_theme >= 0) cfg.theme.style = static_cast<core::ThemeStyle>(opt.cli_theme);
        if (opt.cli_rot >= 0) cfg.hw.rotation = static_cast<core::ScreenRotation>(opt.cli_rot);
        engine.set_owner_config(cfg, t0, false);
    }
    if (opt.demo_chips) {
        engine.toggle_monarch(opt.seat, t0);
        engine.adjust_counter(opt.seat, core::FieldKind::Poison, 3, t0);
        engine.adjust_counter(opt.seat, core::FieldKind::Energy, 5, t0);
        engine.adjust_counter(opt.seat, core::FieldKind::Experience, 2, t0);
        engine.adjust_counter(opt.seat, core::FieldKind::TaxPrimary, 1, t0);
        engine.cycle_day_night(t0);
    }
}

void init_lvgl_display(uint16_t res, bool has_psram,
                       std::vector<uint16_t>& draw_buf1, std::vector<uint16_t>& draw_buf2) {
    lv_init();
    g_fb.w = res;
    g_fb.h = res;
    g_fb.pixels.assign(static_cast<size_t>(res) * res, 0);

    lv_display_t* disp = lv_display_create(res, res);
    lv_display_set_flush_cb(disp, lvgl_flush_cb);
    if (!has_psram) {
        draw_buf1.resize(static_cast<size_t>(res) * 20U);
        lv_display_set_buffers(disp, draw_buf1.data(), nullptr,
                               draw_buf1.size() * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
    } else {
        draw_buf1.resize(static_cast<size_t>(res) * res);
        draw_buf2.resize(static_cast<size_t>(res) * res);
        lv_display_set_buffers(disp, draw_buf1.data(), draw_buf2.data(),
                               draw_buf1.size() * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
    }
}

void log_qr_url(const sim::PosixWsServer& ws_server, const std::string& advertise_ip, uint16_t pod_id) {
    if (pod_id != 0) {
        std::printf("Host HTTP/WS listening on 0.0.0.0:%u -> QR URL: http://%s:%u/?pin=%04u\n",
                    ws_server.bound_port(), advertise_ip.c_str(), ws_server.bound_port(), pod_id);
    } else {
        std::printf("Host HTTP/WS listening on 0.0.0.0:%u -> QR URL: http://%s:%u/\n",
                    ws_server.bound_port(), advertise_ip.c_str(), ws_server.bound_port());
    }
    std::fflush(stdout);
}

bool drain_udp_packets(sim::UdpPeerTransport& transport, core::CommanderEngine& engine, uint64_t now_ms) {
    bool push_ws_state = false;
    uint8_t rx_buf[wire::kMaxWirePacketSize];
    uint8_t mac[6]{};
    for (int burst = 0; burst < 16; ++burst) {
        const size_t rlen = transport.poll_receive(rx_buf, mac);
        if (rlen == 0) break;
        wire::PacketType pt{};
        uint16_t pkt_pod = 0;
        uint8_t pkt_ver = 0;
        const wire::InspectResult ir = wire::inspect_packet({rx_buf, rlen}, pt, pkt_pod, pkt_ver);
        if (ir == wire::InspectResult::VersionMismatch) {
            if (pkt_pod == engine.pod_id() || pkt_pod == 0U || engine.pod_id() == 0U) {
                engine.report_protocol_mismatch(pkt_ver, now_ms);
                push_ws_state = true;
            }
            continue;
        }
        if (ir != wire::InspectResult::Ok) continue;
        engine.observe_nearby_pod(pkt_pod, transport.current_channel(), now_ms);
        if (pkt_pod != engine.pod_id()) continue;

        if (pt == wire::PacketType::StateSync) {
            core::StateSnapshot snap{};
            if (wire::decode_state_sync({rx_buf, rlen}, snap)) {
                push_ws_state |= engine.apply_remote_sync(snap, now_ms);
            }
        } else if (pt == wire::PacketType::Beacon) {
            core::BeaconInfo b{};
            if (wire::decode_beacon({rx_buf, rlen}, b)) engine.apply_remote_beacon(b, now_ms);
        } else if (pt == wire::PacketType::Hello) {
            core::HelloInfo h{};
            if (wire::decode_hello({rx_buf, rlen}, h)) engine.apply_remote_hello(h, now_ms);
        } else if (pt == wire::PacketType::SeatProfile) {
            wire::SeatProfileWireMsg pm{};
            if (wire::decode_seat_profile({rx_buf, rlen}, pm) && pm.sender_node_id != engine.node_id()) {
                push_ws_state |= engine.apply_remote_seat_profile(
                    pm.seat_index, pm.profile, pm.sender_is_host, now_ms);
            }
        }
    }
    return push_ws_state;
}

void broadcast_pending_packets(sim::UdpPeerTransport& transport, core::CommanderEngine& engine,
                               bool has_encoder, uint64_t now_ms, bool& push_ws_state) {
    if (engine.should_broadcast_sync(now_ms)) {
        uint8_t tx_buf[wire::kMaxWirePacketSize];
        const size_t tx_len = wire::encode_state_sync(engine.export_snapshot(now_ms), tx_buf);
        if (tx_len > 0 && transport.broadcast({tx_buf, tx_len})) {
            engine.mark_sync_broadcasted(now_ms);
        }
        push_ws_state = true;
    }
    if (engine.should_broadcast_beacon(now_ms)) {
        uint8_t bbuf[wire::kMaxWirePacketSize];
        const size_t blen = wire::encode_beacon(engine.export_beacon(transport.current_channel(), now_ms), bbuf);
        if (blen > 0 && transport.broadcast({bbuf, blen})) {
            engine.mark_beacon_broadcasted(now_ms);
        }
    }
    while (true) {
        const uint8_t dseat = engine.next_dirty_profile_seat();
        if (dseat == core::kNoSeat) break;
        wire::SeatProfileWireMsg pmsg{};
        pmsg.pod_id = engine.pod_id();
        pmsg.game_epoch = engine.game_epoch();
        pmsg.sender_node_id = engine.node_id();
        pmsg.writer_slot = engine.writer_slot();
        pmsg.sender_is_host = engine.is_host();
        pmsg.seat_index = dseat;
        pmsg.profile = engine.seat_profile(dseat);
        uint8_t pbuf[wire::kMaxWirePacketSize];
        const size_t plen = wire::encode_seat_profile(pmsg, pbuf);
        if (plen > 0 && transport.broadcast({pbuf, plen})) {
            engine.clear_dirty_profile_seat(dseat);
            push_ws_state = true;
        } else {
            break;
        }
    }
    if (!engine.is_host() && engine.consume_hello_request(now_ms)) {
        uint8_t hbuf[wire::kMaxWirePacketSize];
        const size_t hlen = wire::encode_hello(engine.export_hello(has_encoder ? 0x01 : 0x00), hbuf);
        if (hlen > 0) transport.broadcast({hbuf, hlen});
    }
}

int dump_headless_outputs(const SimCliOpts& opt, const sim::SdlBoardHal& hal,
                          const core::CommanderEngine& engine) {
    if (opt.headless_dump_path != nullptr) {
        if (!sim::write_rgb565_bezel_png(opt.headless_dump_path, g_fb.pixels.data(), opt.res, opt.res, hal)) {
            std::fprintf(stderr, "Failed to write PNG to %s\n", opt.headless_dump_path);
            return 2;
        }
    }
    if (opt.state_dump_path != nullptr) {
        FILE* sf = std::fopen(opt.state_dump_path, "w");
        if (sf != nullptr) {
            std::fprintf(sf, "epoch=%u\n", engine.game_epoch());
            for (uint8_t s = 0; s < engine.seat_count(); ++s) {
                std::fprintf(sf, "seat%u_life=%d\n", s, engine.seat_life(s));
            }
            for (uint8_t t = 0; t < engine.seat_count(); ++t) {
                for (uint8_t src = 0; src < engine.seat_count(); ++src) {
                    const auto dmg = engine.total_cmd_damage(t, src);
                    if (dmg > 0) std::fprintf(sf, "cmd_%u_%u=%u\n", t, src, dmg);
                }
            }
            std::fclose(sf);
        }
    }
    return 0;
}

struct SimLoopCtx {
    const SimCliOpts& opt;
    sim::SdlBoardHal& hal;
    sim::FileNvsStore& nvs;
    sim::UdpPeerTransport& transport;
    core::CommanderEngine& engine;
    wire::MatchRecoveryController& recovery;
    ui::CommanderUi& ui;
    sim::PosixWsServer& ws_server;
    const core::WifiOtaConfig& wifi_cfg;
    core::OtaManifestResult& ota_manifest;
    core::OtaStatusSnapshot& ota_status;
    const std::string& advertise_ip;
    bool headless;
};

void run_sim_loop(SimLoopCtx& ctx, uint64_t t0) {
    int tick_count = 0;
    bool auto_applied = false;
    uint64_t last_loop_ms = t0;
    while (ctx.hal.process_events()) {
        const uint64_t now_ms = steady_now_ms();
        const uint32_t dt = static_cast<uint32_t>(now_ms - last_loop_ms);
        last_loop_ms = now_ms;
        lv_tick_inc(dt > 0 ? dt : 16);

        bool push_ws_state = ctx.ui.is_phone_setup_mode() ? false : drain_udp_packets(ctx.transport, ctx.engine, now_ms);
        if (ctx.headless && !auto_applied && tick_count >= 10) {
            auto_applied = true;
            if (ctx.opt.auto_delta != 0) {
                ctx.engine.adjust_life(ctx.opt.seat, static_cast<int16_t>(ctx.opt.auto_delta), now_ms);
                push_ws_state = true;
            }
            if (ctx.opt.auto_cmdr_src >= 0 && ctx.opt.auto_cmdr_src < core::kMaxSeats) {
                ctx.engine.adjust_cmdr_damage(ctx.opt.seat, static_cast<uint8_t>(ctx.opt.auto_cmdr_src), false, 5, now_ms);
                push_ws_state = true;
            }
        }

        ctx.engine.tick(now_ms);
        ctx.recovery.tick(ctx.engine, &ctx.nvs, &ctx.hal, now_ms);
        ctx.ui.update(now_ms);
        if (ctx.ui.consume_ota_check_request() || ctx.ws_server.consume_ota_check_request()) {
            sim::SimOtaClient::check_manifest(ctx.wifi_cfg, ctx.hal.capabilities(), ctx.opt.ota_manifest_arg,
                                              ctx.ota_manifest, ctx.ota_status);
            ctx.ui.set_ota_status(ctx.ota_status);
        }
        if ((ctx.ui.consume_ota_install_request() || ctx.ws_server.consume_ota_install_request()) &&
            ctx.ota_status.status == core::OtaCheckStatus::UpdateAvailable) {
            sim::SimOtaClient::perform_ota(ctx.ota_status.pending_target, ctx.hal.capabilities(),
                                           nullptr, nullptr, ctx.ota_status);
            ctx.ui.set_ota_status(ctx.ota_status);
        }
        g_fb.rot = ctx.ui.screen_rotation();
        if (ctx.ui.consume_rotation_changed()) lv_obj_invalidate(lv_screen_active());

        if ((ctx.engine.is_host() || ctx.ui.is_phone_setup_mode()) && !ctx.ws_server.is_running() &&
            (!ctx.headless || ctx.opt.ws_server_explicit) && ctx.ws_server.start(ctx.opt.http_port)) {
            char join_url[96];
            std::snprintf(join_url, sizeof(join_url), "http://%s:%u/",
                          ctx.advertise_ip.c_str(), ctx.ws_server.bound_port());
            ctx.ui.set_join_url(join_url);
            log_qr_url(ctx.ws_server, ctx.advertise_ip, ctx.engine.pod_id());
        }
        if (ctx.ws_server.is_running() && ctx.ws_server.poll_once(ctx.engine, ctx.hal.capabilities(), now_ms)) {
            push_ws_state = true;
        }
        if (!ctx.ui.is_phone_setup_mode()) {
            broadcast_pending_packets(ctx.transport, ctx.engine, ctx.opt.has_encoder, now_ms, push_ws_state);
        }
        if (push_ws_state && ctx.ws_server.is_running()) ctx.ws_server.broadcast_state(ctx.engine, now_ms);
        if (ctx.ws_server.is_running()) ctx.ws_server.broadcast_logs(ctx.engine);

        lv_timer_handler();
        ctx.hal.present_rgb565(g_fb.pixels.data(), ctx.opt.res, ctx.opt.res);
        if (ctx.headless && ++tick_count >= ctx.opt.headless_ticks) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

} // namespace

int main(int argc, char** argv) {
    SimCliOpts opt = parse_cli_args(argc, argv);
    const bool headless = (opt.headless_dump_path != nullptr || opt.state_dump_path != nullptr);

    sim::FileNvsStore nvs = (opt.nvs_file_arg != nullptr)
                                ? sim::FileNvsStore(opt.nvs_file_arg)
                                : (headless ? sim::FileNvsStore::in_memory() : sim::FileNvsStore(opt.seat));
    if (!opt.pin_explicit) {
        uint16_t loaded = 0;
        if (nvs.load_pod_pin(loaded)) opt.pin = loaded;
    }

    sim::SdlBoardHal hal(opt.res, opt.has_encoder, opt.has_psram, opt.has_button, headless);
    sim::UdpPeerTransport transport(opt.udp_port);
    if (!transport.init()) {
        std::fprintf(stderr, "Failed to initialize UDP multicast transport on port %u\n", opt.udp_port);
        return 1;
    }

    const uint64_t t0 = steady_now_ms();
    const uint32_t node_id = 0x53494D00U | static_cast<uint32_t>(opt.seat + 1U);

    core::GameEventLog event_log;
    core::CommanderEngine engine;
    engine.attach_event_log(&event_log);
    engine.attach_nvs(&nvs);
    engine.init(node_id, opt.seat, opt.pin, opt.is_host, t0);
    hal.set_battery_trim_mv(engine.owner_config().hw.adc_trim_mv);

    wire::MatchRecoveryController recovery;
    const bool probe_started = (!headless) && recovery.begin_boot_probe(engine, &nvs, opt.is_host, t0);
    apply_demo_options(opt, engine, t0);

    std::vector<uint16_t> draw_buf1;
    std::vector<uint16_t> draw_buf2;
    init_lvgl_display(opt.res, hal.capabilities().has_psram, draw_buf1, draw_buf2);

    core::WifiOtaConfig wifi_cfg{};
    std::snprintf(wifi_cfg.manifest_url, sizeof(wifi_cfg.manifest_url), "%s", OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL);
    {
        uint8_t wblob[core::kWifiOtaBlobSize]{};
        size_t wlen = 0;
        if (nvs.load_wifi_blob(wblob, wlen)) {
            core::WifiOtaConfig loaded{};
            if (core::decode_wifi_ota_blob({wblob, wlen}, loaded)) wifi_cfg = loaded;
        }
    }
    if (opt.ota_manifest_arg != nullptr && opt.ota_manifest_arg[0] != '\0') {
        std::snprintf(wifi_cfg.manifest_url, sizeof(wifi_cfg.manifest_url), "%s", opt.ota_manifest_arg);
    }
    core::OtaManifestResult ota_manifest{};
    core::OtaStatusSnapshot ota_status{};
    std::snprintf(ota_status.current_version, sizeof(ota_status.current_version), "%s", OPEN_DIAL_VERSION_STRING);

    ui::CommanderUi ui;
    ui.init(hal, engine, &nvs, t0);
    ui.set_ota_status(ota_status);

    sim::PosixWsServer ws_server;
    ws_server.configure_ota(&nvs, &wifi_cfg, &ota_status, "valid");
    ws_server.configure_hal(&hal, transport.current_channel(), 0);
    const std::string advertise_ip = (opt.advertise_ip_arg != nullptr && opt.advertise_ip_arg[0] != '\0')
                                         ? std::string(opt.advertise_ip_arg)
                                         : sim::resolve_lan_ipv4();
    char join_url[96];
    if (engine.is_host() && (!headless || opt.ws_server_explicit)) {
        if (!ws_server.start(opt.http_port)) {
            std::fprintf(stderr, "Warning: failed to bind HTTP/WS server on port %u\n", opt.http_port);
        } else {
            log_qr_url(ws_server, advertise_ip, engine.pod_id());
        }
    }
    std::snprintf(join_url, sizeof(join_url), "http://%s:%u/",
                  advertise_ip.c_str(), ws_server.is_running() ? ws_server.bound_port() : opt.http_port);
    ui.set_join_url(join_url);

    if (opt.initial_screen != ui::ScreenMode::MainLife) {
        ui.set_screen_mode(opt.initial_screen, t0);
        if (opt.initial_pin_edit) ui.start_pin_edit(t0);
        if (opt.initial_ctr_page != 0) ui.set_counter_page(opt.initial_ctr_page, t0);
    }
    if (opt.demo_rng != core::RngKind::None) engine.trigger_rng(opt.seat, opt.demo_rng, 0xCAFE1234U, t0);

    if (!opt.is_host || probe_started) {
        uint8_t hbuf[wire::kMaxWirePacketSize];
        const size_t hlen = wire::encode_hello(engine.export_hello(opt.has_encoder ? 0x01 : 0x00), hbuf);
        if (hlen > 0) transport.broadcast({hbuf, hlen});
    }

    SimLoopCtx ctx{opt, hal, nvs, transport, engine, recovery, ui, ws_server,
                   wifi_cfg, ota_manifest, ota_status, advertise_ip, headless};
    run_sim_loop(ctx, t0);
    return dump_headless_outputs(opt, hal, engine);
}
