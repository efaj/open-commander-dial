#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "hal/board_hal.hpp"
#include "web/json_bridge.hpp"
#include "web/web_assets.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <zlib.h>

static std::string inflate_gzip(const uint8_t* data, size_t len) {
    z_stream zs{};
    assert(inflateInit2(&zs, 16 + MAX_WBITS) == Z_OK);
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = static_cast<uInt>(len);
    std::string out;
    char buf[4096];
    int rc = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        rc = inflate(&zs, 0);
        if (out.size() < zs.total_out) {
            out.append(buf, zs.total_out - out.size());
        }
    } while (rc == Z_OK);
    assert(rc == Z_STREAM_END);
    inflateEnd(&zs);
    return out;
}

static void test_gzip_web_asset_budget_and_copy() {
    static_assert(web::kWebIndexHtmlGzLen <= 16384);
    static_assert(sizeof(web::web_index_html_gz) <= 16384);
    assert(web::kWebIndexHtmlGzLen > 100);
    assert(web::web_index_html_gz[0] == 0x1FU);
    assert(web::web_index_html_gz[1] == 0x8BU);
    std::printf("Embedded mobile web client gzip size: %zu bytes (<= 16384 B)\n", sizeof(web::web_index_html_gz));

    const std::string html = inflate_gzip(web::web_index_html_gz, sizeof(web::web_index_html_gz));
    // Required full mechanic copy & modern HTML features
    assert(html.find("Commander Tax") != std::string::npos);
    assert(html.find("Partner Tax") != std::string::npos);
    assert(html.find("Experience") != std::string::npos);
    assert(html.find("Radiation") != std::string::npos);
    assert(html.find("City's Blessing") != std::string::npos);
    assert(html.find("Max Speed") != std::string::npos);
    assert(html.find("History") != std::string::npos);
    assert(html.find("Copy Log") != std::string::npos);
    assert(html.find("<symbol") != std::string::npos);
    assert(html.find("<template") != std::string::npos);

    // Zero legacy tab/tag acronyms
    assert(html.find(">POD<") == std::string::npos);
    assert(html.find(">CMDR<") == std::string::npos);
    assert(html.find(">CTR<") == std::string::npos);
    assert(html.find(">TBL<") == std::string::npos);
    assert(html.find(">LOG<") == std::string::npos);
    assert(html.find("Tax P2") == std::string::npos);
    assert(html.find("[TBL]") == std::string::npos);
}

static void test_structured_log_json_format() {
    char ws_buf[web::kMaxWsLogJsonSize]{};

    // Life change: P1 40 -> 33
    core::GameLogEntry life_e{};
    life_e.id = 1;
    life_e.rel_sec = 12;
    life_e.kind = core::LogEventKind::LifeChange;
    life_e.seat = 0;
    life_e.old_val = 40;
    life_e.new_val = 33;
    const size_t n1 = web::format_log_entry_ws_json(2, life_e, ws_buf);
    assert(n1 > 0 && n1 < web::kMaxWsLogJsonSize);
    std::string_view v1(ws_buf, n1);
    assert(v1.find("\"op\":\"log\"") != std::string_view::npos);
    assert(v1.find("\"epoch\":2") != std::string_view::npos);
    assert(v1.find("\"kind\":1") != std::string_view::npos);
    assert(v1.find("\"actor\":0") != std::string_view::npos);
    assert(v1.find("\"target\":-1") != std::string_view::npos);
    assert(v1.find("\"old\":40") != std::string_view::npos);
    assert(v1.find("\"new\":33") != std::string_view::npos);

    // Commander damage: P2 (partner) hits P1 (seat 0) for 5
    core::GameLogEntry cmd_e{};
    cmd_e.id = 2;
    cmd_e.rel_sec = 45;
    cmd_e.kind = core::LogEventKind::CmdrDamage;
    cmd_e.seat = 0;
    cmd_e.aux = static_cast<uint8_t>(1U | 0x80U);
    cmd_e.old_val = 0;
    cmd_e.new_val = 5;
    const size_t n2 = web::format_log_entry_ws_json(2, cmd_e, ws_buf);
    assert(n2 > 0 && n2 < web::kMaxWsLogJsonSize);
    std::string_view v2(ws_buf, n2);
    assert(v2.find("\"kind\":2") != std::string_view::npos);
    assert(v2.find("\"actor\":1") != std::string_view::npos);
    assert(v2.find("\"target\":0") != std::string_view::npos);
    assert(v2.find("\"sub\":1") != std::string_view::npos);

    // Game reset -> actor -1 (Table), sub = seat_count (4), new = 40
    core::GameLogEntry rst_e{};
    rst_e.id = 3;
    rst_e.rel_sec = 0;
    rst_e.kind = core::LogEventKind::GameReset;
    rst_e.seat = 4;
    rst_e.old_val = 0;
    rst_e.new_val = 40;
    const size_t n3 = web::format_log_entry_ws_json(3, rst_e, ws_buf);
    assert(n3 > 0 && n3 < web::kMaxWsLogJsonSize);
    std::string_view v3(ws_buf, n3);
    assert(v3.find("\"kind\":12") != std::string_view::npos);
    assert(v3.find("\"actor\":-1") != std::string_view::npos);
    assert(v3.find("\"sub\":4") != std::string_view::npos);
    assert(v3.find("\"new\":40") != std::string_view::npos);

    // Page endpoint includes same structured fields inside 4KB buffer
    core::GameEventLog elog;
    elog.record_discrete(core::LogEventKind::MonarchChange, 0, 0, -1, 0, 5000);
    elog.record_discrete(core::LogEventKind::InitiativeChange, core::kNoSeat, 0, 1, -1, 8000);
    char page_buf[4096]{};
    const size_t pn = web::format_log_page_json(3, &elog, 0, 32, page_buf);
    assert(pn > 0 && pn < sizeof(page_buf));
    std::string_view pv(page_buf, pn);
    assert(pv.find("\"epoch\":3") != std::string_view::npos);
    assert(pv.find("\"kind\":4") != std::string_view::npos);
    assert(pv.find("\"actor\":0") != std::string_view::npos);
    assert(pv.find("\"kind\":5") != std::string_view::npos);
    assert(pv.find("\"actor\":-1") != std::string_view::npos);
    assert(pv.find("\"target\":1") != std::string_view::npos);
}

static void test_json_bridge_roundtrip() {
    core::CommanderEngine e;
    e.init(0x1001, 0, 1234, true, 1000);

    hal::BoardCapabilities caps{};
    caps.board_id = "jc3636f118_s31";
    caps.isa_name = "riscv32";
    caps.chip_name = "esp32s31";
    caps.screen_width = 360;
    caps.screen_height = 360;
    caps.is_round = true;
    caps.has_psram = true;
    caps.has_rotary_encoder = true;

    char info_buf[512];
    const size_t in = web::format_device_info_json(caps, e.pod_id(), info_buf);
    assert(in > 0);
    std::string_view iv(info_buf, in);
    assert(iv.find("\"isa\":\"riscv32\"") != std::string_view::npos);
    assert(iv.find("\"chip\":\"esp32s31\"") != std::string_view::npos);
    assert(iv.find("\"pod_id\":1234") != std::string_view::npos);

    // Apply phone target-value intents
    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":2,"field":"life","sub":0,"val":33})", 1100));
    assert(e.seat_life(2) == 33);

    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":1,"field":"cmd","sub":0,"val":7})", 1150));
    assert(e.cmd_damage(1, 0).primary == 7);
    assert(e.seat_life(1) == 33); // Auto-life subtracted 7

    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":3,"field":"poison","sub":0,"val":4})", 1200));
    assert(e.seat_counters(3).poison == 4);

    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":3,"field":"ring","sub":0,"val":3})", 1210));
    assert(e.seat_counters(3).ring_tier == 3);
    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":3,"field":"spd","sub":0,"val":4})", 1220));
    assert(e.seat_counters(3).speed == 4);
    assert(web::apply_phone_intent_json(e, R"({"op":"set","seat":0,"field":"storm","sub":0,"val":6})", 1230));
    assert(e.storm_count() == 6);
    assert(web::apply_phone_intent_json(e, R"({"op":"flag","seat":2,"field":"bles","val":1})", 1235));
    assert(e.seat_counters(2).citys_blessing);
    assert(web::apply_phone_intent_json(e, R"({"op":"flag","seat":0,"field":"day_night","val":2})", 1240));
    assert(e.day_night() == core::DayNight::Night);
    assert(web::apply_phone_intent_json(e, R"({"op":"rng","seat":1,"kind":"d20"})", 1245));
    assert(e.table_rng().kind == core::RngKind::D20 && e.table_rng().result >= 1 && e.table_rng().result <= 20);

    assert(web::apply_phone_intent_json(e, R"({"op":"flag","seat":0,"field":"monarch","val":1})", 1250));
    assert(e.monarch_seat() == 0);

    assert(web::apply_phone_intent_json(e, R"({"op":"turn","act":"pass"})", 1300));
    assert(e.turn().active_seat == 1);

    char state_buf[2048];
    const size_t sn = web::format_state_json(e, 4300, state_buf);
    assert(sn > 0);
    std::string_view sv(state_buf, sn);
    assert(sv.find("\"pod_id\":1234") != std::string_view::npos);
    assert(sv.find("\"live_sec\":3") != std::string_view::npos);
    assert(sv.find("\"poison\":4") != std::string_view::npos);

    // Reject malformed
    assert(!web::apply_phone_intent_json(e, R"({"op":"set","seat":9,"field":"life","val":10})", 1400));
    assert(!web::apply_phone_intent_json(e, R"({"op":"unknown"})", 1400));
}

int main() {
    test_gzip_web_asset_budget_and_copy();
    test_structured_log_json_format();
    test_json_bridge_roundtrip();
    std::printf("test_web_bridge: ALL PASSED\n");
    return 0;
}
