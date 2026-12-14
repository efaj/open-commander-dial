#include "web/json_bridge.hpp"
#include "open_dial_version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace web {

namespace {

bool extract_json_str(std::string_view json, std::string_view key, char* out_val, size_t max_len) {
    char pat[32];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) {
        return false;
    }
    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) {
        return false;
    }
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) {
        return false;
    }
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) {
        ++p;
    }
    if (p >= json.size() || json[p] != '"') {
        return false;
    }
    ++p;
    size_t out_i = 0;
    while (p < json.size() && json[p] != '"') {
        if (out_i + 1 < max_len) {
            out_val[out_i++] = json[p];
        }
        ++p;
    }
    out_val[out_i] = '\0';
    return p < json.size();
}

bool extract_json_int(std::string_view json, std::string_view key, int32_t& out_val) {
    char pat[32];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) {
        return false;
    }
    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) {
        return false;
    }
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) {
        return false;
    }
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) {
        ++p;
    }
    if (p >= json.size()) {
        return false;
    }
    bool neg = false;
    if (json[p] == '-') {
        neg = true;
        ++p;
    }
    if (p >= json.size() || json[p] < '0' || json[p] > '9') {
        return false;
    }
    int32_t acc = 0;
    while (p < json.size() && json[p] >= '0' && json[p] <= '9') {
        acc = acc * 10 + (json[p] - '0');
        ++p;
    }
    out_val = neg ? -acc : acc;
    return true;
}

void decode_log_roles(const core::GameLogEntry& e, int& actor, int& target, unsigned& sub) {
    actor = (e.seat < core::kMaxSeats) ? static_cast<int>(e.seat) : -1;
    target = -1;
    sub = 0;

    switch (e.kind) {
        case core::LogEventKind::LifeChange:
            break;
        case core::LogEventKind::CmdrDamage:
            actor = static_cast<int>(e.aux & 0x7FU);
            if (actor >= static_cast<int>(core::kMaxSeats)) actor = -1;
            target = (e.seat < core::kMaxSeats) ? static_cast<int>(e.seat) : -1;
            sub = ((e.aux & 0x80U) != 0U) ? 1U : 0U;
            break;
        case core::LogEventKind::CounterChange:
            if (static_cast<core::FieldKind>(e.aux) == core::FieldKind::Storm) {
                actor = -1;
            }
            sub = static_cast<unsigned>(e.aux);
            break;
        case core::LogEventKind::MonarchChange:
        case core::LogEventKind::InitiativeChange:
            if (e.old_val >= 0 && e.old_val < static_cast<int16_t>(core::kMaxSeats) && e.old_val != e.new_val) {
                target = static_cast<int>(e.old_val);
            }
            break;
        case core::LogEventKind::CitysBlessing:
            break;
        case core::LogEventKind::DayNightChange:
            actor = -1;
            break;
        case core::LogEventKind::TurnPass:
            actor = (e.aux < core::kMaxSeats) ? static_cast<int>(e.aux) : -1;
            target = (e.seat < core::kMaxSeats) ? static_cast<int>(e.seat) : -1;
            break;
        case core::LogEventKind::CoinFlip:
            sub = 2U;
            break;
        case core::LogEventKind::DiceRoll:
            sub = static_cast<unsigned>(e.aux);
            break;
        case core::LogEventKind::FirstPlayer:
            if (e.aux < core::kMaxSeats && e.aux != e.seat) {
                target = static_cast<int>(e.aux);
            }
            break;
        case core::LogEventKind::GameReset:
            actor = -1;
            sub = static_cast<unsigned>(e.seat);
            break;
        case core::LogEventKind::PlayerEliminated:
            sub = static_cast<unsigned>(e.aux); // 0=lethal confirm, 1=manual scoop
            break;
        case core::LogEventKind::PlayerRevived:
            sub = 2U;
            break;
        default:
            break;
    }
}

size_t format_log_entry_body(bool include_op, uint16_t epoch, const core::GameLogEntry& e, std::span<char> out_buf) {
    int actor = -1;
    int target = -1;
    unsigned sub = 0;
    decode_log_roles(e, actor, target, sub);
    int n = 0;
    if (include_op) {
        n = std::snprintf(
            out_buf.data(), out_buf.size(),
            "{\"op\":\"log\",\"id\":%lu,\"epoch\":%u,\"t\":%lu,\"kind\":%u,\"actor\":%d,\"target\":%d,\"sub\":%u,\"old\":%d,\"new\":%d}",
            static_cast<unsigned long>(e.id),
            epoch,
            static_cast<unsigned long>(e.rel_sec),
            static_cast<unsigned>(e.kind),
            actor,
            target,
            sub,
            e.old_val,
            e.new_val);
    } else {
        n = std::snprintf(
            out_buf.data(), out_buf.size(),
            "{\"id\":%lu,\"epoch\":%u,\"t\":%lu,\"kind\":%u,\"actor\":%d,\"target\":%d,\"sub\":%u,\"old\":%d,\"new\":%d}",
            static_cast<unsigned long>(e.id),
            epoch,
            static_cast<unsigned long>(e.rel_sec),
            static_cast<unsigned>(e.kind),
            actor,
            target,
            sub,
            e.old_val,
            e.new_val);
    }
    if (n < 0 || static_cast<size_t>(n) >= out_buf.size()) {
        return 0;
    }
    return static_cast<size_t>(n);
}

bool extract_json_bool(std::string_view json, std::string_view key, bool& out_val) {
    char pat[32];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) {
        return false;
    }
    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) {
        return false;
    }
    size_t p = json.find(':', kpos + static_cast<size_t>(pn));
    if (p == std::string_view::npos) {
        return false;
    }
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) {
        ++p;
    }
    if (json.substr(p).rfind("true", 0) == 0) {
        out_val = true;
        return true;
    }
    if (json.substr(p).rfind("false", 0) == 0) {
        out_val = false;
        return true;
    }
    int32_t iv = 0;
    if (extract_json_int(json, key, iv)) {
        out_val = (iv != 0);
        return true;
    }
    return false;
}

bool extract_json_object_slice(std::string_view json, std::string_view key, std::string_view& out_obj) {
    char pat[32];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) {
        return false;
    }
    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) {
        return false;
    }
    const size_t brace = json.find('{', kpos + static_cast<size_t>(pn));
    if (brace == std::string_view::npos) {
        return false;
    }
    int depth = 0;
    bool in_str = false;
    for (size_t i = brace; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"' && (i == 0 || json[i - 1] != '\\')) {
            in_str = !in_str;
        } else if (!in_str) {
            if (c == '{') ++depth;
            else if (c == '}') {
                --depth;
                if (depth == 0) {
                    out_obj = json.substr(brace, i - brace + 1U);
                    return true;
                }
            }
        }
    }
    return false;
}

bool extract_json_array_slice(std::string_view json, std::string_view key, std::string_view& out_arr) {
    char pat[32];
    const int pn = std::snprintf(pat, sizeof(pat), "\"%.*s\"", static_cast<int>(key.size()), key.data());
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(pat)) {
        return false;
    }
    const size_t kpos = json.find(std::string_view(pat, static_cast<size_t>(pn)));
    if (kpos == std::string_view::npos) {
        return false;
    }
    const size_t brk = json.find('[', kpos + static_cast<size_t>(pn));
    if (brk == std::string_view::npos) {
        return false;
    }
    int depth = 0;
    bool in_str = false;
    for (size_t i = brk; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"' && (i == 0 || json[i - 1] != '\\')) {
            in_str = !in_str;
        } else if (!in_str) {
            if (c == '[') ++depth;
            else if (c == ']') {
                --depth;
                if (depth == 0) {
                    out_arr = json.substr(brk, i - brk + 1U);
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

size_t format_state_json(const core::CommanderEngine& engine, uint64_t now_ms, std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    char* b = out_buf.data();
    const size_t cap = out_buf.size();
    size_t pos = 0;

    auto append = [&](int n) -> bool {
        if (n < 0 || pos + static_cast<size_t>(n) >= cap) {
            return false;
        }
        pos += static_cast<size_t>(n);
        return true;
    };

    const auto& t = engine.turn();
    const auto& rng = engine.table_rng();
    const auto& pm = engine.protocol_mismatch();
    const uint16_t live_sec = engine.live_turn_elapsed_sec(now_ms);
    const uint32_t log_head = engine.event_log() ? engine.event_log()->head_id() : 0U;
    uint8_t lethal_mask = 0;
    const uint8_t sc = engine.seat_count();
    for (uint8_t s = 0; s < sc; ++s) {
        if (engine.seat_needs_lethal_prompt(s, now_ms)) {
            lethal_mask |= static_cast<uint8_t>(1U << s);
        }
    }

    if (!append(std::snprintf(
            b + pos, cap - pos,
            "{\"pod_id\":%u,\"epoch\":%u,\"host_seat\":%u,\"active_deck\":%d,"
            "\"monarch\":%d,\"init\":%d,\"storm\":%u,\"day_night\":%u,\"log_head\":%lu,"
            "\"lethal_mask\":%u,\"victory_active\":%s,\"victory_winner\":%d,"
            "\"resume_pending\":%s,"
            "\"proto_mismatch\":{\"active\":%s,\"remote_ver\":%u,\"newer\":%s},"
            "\"rng\":{\"seat\":%u,\"kind\":%u,\"val\":%u,\"stamp\":%u},"
            "\"turn\":{\"seat\":%u,\"paused\":%s,\"nonce\":%u,\"base_sec\":%u,\"live_sec\":%u,\"stamp\":%u},"
            "\"seats\":[",
            engine.pod_id(),
            engine.game_epoch(),
            engine.home_seat(),
            static_cast<int>(engine.owner_config().active_deck_slot),
            engine.monarch_seat() == core::kNoSeat ? -1 : static_cast<int>(engine.monarch_seat()),
            engine.initiative_seat() == core::kNoSeat ? -1 : static_cast<int>(engine.initiative_seat()),
            engine.storm_count(),
            static_cast<unsigned>(engine.day_night()),
            static_cast<unsigned long>(log_head),
            static_cast<unsigned>(lethal_mask),
            engine.is_victory_active() ? "true" : "false",
            engine.victory_winner_seat() == core::kNoSeat ? -1 : static_cast<int>(engine.victory_winner_seat()),
            engine.is_resume_prompt_pending() ? "true" : "false",
            (pm.active && !pm.dismissed) ? "true" : "false",
            static_cast<unsigned>(pm.remote_ver),
            pm.remote_is_newer ? "true" : "false",
            rng.actor_seat,
            static_cast<unsigned>(rng.kind),
            rng.result,
            rng.stamp,
            t.active_seat,
            t.is_paused ? "true" : "false",
            t.picker_nonce,
            t.base_elapsed_sec,
            live_sec,
            t.stamp))) {
        return 0;
    }

    for (uint8_t s = 0; s < sc; ++s) {
        const auto& c = engine.seat_counters(s);
        const auto& sp = engine.seat_profile(s);
        if (!append(std::snprintf(
                b + pos, cap - pos,
                "%s{\"life\":%d,\"poison\":%u,\"tax\":%u,\"tax_p\":%u,\"energy\":%u,\"rad\":%u,\"exp\":%u,"
                "\"ring\":%u,\"spd\":%u,\"bles\":%s,\"ko\":%s,\"auto\":%s,\"prt\":%s,"
                "\"owner\":%lu,\"guest\":%s,\"name\":\"%s\",\"tag\":\"%s\",\"color\":%u,\"deck\":\"%s\",\"mana\":%u,\"cmd\":[",
                s == 0 ? "" : ",",
                engine.seat_life(s),
                c.poison,
                c.tax_primary_steps,
                c.tax_partner_steps,
                c.energy,
                c.rad,
                c.experience,
                c.ring_tier,
                c.speed,
                c.citys_blessing ? "true" : "false",
                c.is_ko ? "true" : "false",
                c.auto_cmdr_life_sub ? "true" : "false",
                c.has_partner ? "true" : "false",
                static_cast<unsigned long>(sp.owner_node_id),
                sp.is_ephemeral_guest ? "true" : "false",
                sp.nickname,
                sp.arc_tag,
                static_cast<unsigned>(engine.effective_seat_color(s)),
                sp.deck_name,
                static_cast<unsigned>(sp.mana_mask)))) {
            return 0;
        }
        for (uint8_t src = 0; src < sc; ++src) {
            if (!append(std::snprintf(b + pos, cap - pos, "%s%u", src == 0 ? "" : ",",
                                      engine.cmd_damage(s, src).primary))) {
                return 0;
            }
        }
        if (!append(std::snprintf(b + pos, cap - pos, "],\"cmd_p\":["))) {
            return 0;
        }
        for (uint8_t src = 0; src < sc; ++src) {
            if (!append(std::snprintf(b + pos, cap - pos, "%s%u", src == 0 ? "" : ",",
                                      engine.cmd_damage(s, src).partner))) {
                return 0;
            }
        }
        if (!append(std::snprintf(b + pos, cap - pos, "]}"))) {
            return 0;
        }
    }

    if (!append(std::snprintf(b + pos, cap - pos, "]}"))) {
        return 0;
    }
    return pos;
}

size_t format_log_entry_ws_json(uint16_t epoch, const core::GameLogEntry& entry, std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    const size_t cap = std::min(out_buf.size(), kMaxWsLogJsonSize);
    return format_log_entry_body(true, epoch, entry, std::span<char>(out_buf.data(), cap));
}

size_t format_log_page_json(uint16_t epoch, const core::GameEventLog* log,
                            uint32_t since_id, uint32_t limit, std::span<char> out_buf) {
    if (out_buf.size() < 96) {
        return 0;
    }
    char* b = out_buf.data();
    const size_t cap = out_buf.size();
    const uint32_t head = (log != nullptr) ? log->head_id() : 0U;
    const uint32_t tail = (log != nullptr) ? log->tail_id() : 0U;
    const uint32_t max_items = std::clamp<uint32_t>(limit, 1U, 32U);

    size_t pos = 0;
    const int hdr_n = std::snprintf(b, cap, "{\"epoch\":%u,\"latest_id\":%lu,\"entries\":[",
                                    epoch, static_cast<unsigned long>(head));
    if (hdr_n < 0 || static_cast<size_t>(hdr_n) >= cap) {
        return 0;
    }
    pos = static_cast<size_t>(hdr_n);

    uint32_t emitted = 0;
    uint32_t last_id = since_id;
    if (log != nullptr && head > 0) {
        uint32_t cur = std::max<uint32_t>(tail, since_id + 1U);
        if (last_id < tail - 1U) {
            last_id = tail - 1U;
        }
        char entry_buf[kMaxWsLogJsonSize];
        while (cur <= head && emitted < max_items) {
            core::GameLogEntry e{};
            if (!log->get_entry(cur, e)) {
                ++cur;
                continue;
            }
            const size_t en = format_log_entry_body(false, epoch, e, entry_buf);
            // Reserve 48 bytes for `,"next_since":...,"has_more":true}` trailer
            if (en == 0 || (pos + en + 52U) >= cap) {
                break;
            }
            if (emitted > 0) {
                b[pos++] = ',';
            }
            std::memcpy(b + pos, entry_buf, en);
            pos += en;
            last_id = e.id;
            ++emitted;
            ++cur;
        }
    }

    const bool has_more = (head > 0 && last_id < head);
    const uint32_t next_since = (head == 0) ? 0U : last_id;
    const int tr_n = std::snprintf(
        b + pos, cap - pos,
        "],\"next_since\":%lu,\"has_more\":%s}",
        static_cast<unsigned long>(next_since), has_more ? "true" : "false");
    if (tr_n < 0 || pos + static_cast<size_t>(tr_n) >= cap) {
        return 0;
    }
    pos += static_cast<size_t>(tr_n);
    return pos;
}

size_t format_device_info_json(const hal::BoardCapabilities& caps, uint16_t pod_id, std::span<char> out_buf,
                               const char* ota_state) {
    if (out_buf.empty()) {
        return 0;
    }
    const int n = std::snprintf(
        out_buf.data(), out_buf.size(),
        "{\"board_id\":\"%s\",\"isa\":\"%s\",\"chip\":\"%s\",\"fw_version\":\"%s\",\"ota_state\":\"%s\","
        "\"width\":%u,\"height\":%u,\"has_psram\":%s,\"has_rotary\":%s,\"pod_id\":%u}",
        caps.board_id ? caps.board_id : "unknown",
        caps.isa_name ? caps.isa_name : "unknown",
        caps.chip_name ? caps.chip_name : "unknown",
        OPEN_DIAL_VERSION_STRING,
        (ota_state && ota_state[0]) ? ota_state : "valid",
        caps.screen_width,
        caps.screen_height,
        caps.has_psram ? "true" : "false",
        caps.has_rotary_encoder ? "true" : "false",
        pod_id);
    if (n < 0 || static_cast<size_t>(n) >= out_buf.size()) {
        return 0;
    }
    return static_cast<size_t>(n);
}

size_t format_wifi_ota_json(const core::WifiOtaConfig& cfg, std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    const char* murl = cfg.manifest_url[0] ? cfg.manifest_url : OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL;
    const int n = std::snprintf(
        out_buf.data(), out_buf.size(),
        "{\"ssid\":\"%s\",\"has_password\":%s,\"manifest_url\":\"%s\"}",
        cfg.ssid,
        cfg.password[0] != '\0' ? "true" : "false",
        murl);
    if (n < 0 || static_cast<size_t>(n) >= out_buf.size()) {
        return 0;
    }
    return static_cast<size_t>(n);
}

bool apply_wifi_ota_json(core::WifiOtaConfig& io_cfg, std::string_view json) {
    if (json.find('{') == std::string_view::npos) {
        return false;
    }
    core::WifiOtaConfig next = io_cfg;
    bool touched = false;
    char buf[192]{};
    if (extract_json_str(json, "ssid", buf, sizeof(buf))) {
        std::snprintf(next.ssid, sizeof(next.ssid), "%.*s", 32, buf);
        touched = true;
    }
    if (extract_json_str(json, "password", buf, sizeof(buf))) {
        if (buf[0] != '\0') {
            std::snprintf(next.password, sizeof(next.password), "%.*s", 64, buf);
        }
        touched = true;
    }
    if (extract_json_str(json, "manifest_url", buf, sizeof(buf))) {
        std::snprintf(next.manifest_url, sizeof(next.manifest_url), "%.*s", 191, buf);
        touched = true;
    }
    if (!touched) {
        return false;
    }
    io_cfg = next;
    return true;
}

size_t format_ota_status_json(const core::OtaStatusSnapshot& st, std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    const int n = std::snprintf(
        out_buf.data(), out_buf.size(),
        "{\"status\":%u,\"progress\":%u,\"current\":\"%s\",\"remote\":\"%s\",\"message\":\"%s\"}",
        static_cast<unsigned>(st.status),
        static_cast<unsigned>(st.progress_pct),
        st.current_version[0] ? st.current_version : OPEN_DIAL_VERSION_STRING,
        st.remote_version,
        st.message);
    if (n < 0 || static_cast<size_t>(n) >= out_buf.size()) {
        return 0;
    }
    return static_cast<size_t>(n);
}

size_t format_owner_config_json(const core::DeviceOwnerConfig& cfg, std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    char* b = out_buf.data();
    const size_t cap = out_buf.size();
    size_t pos = 0;
    auto append = [&](int n) -> bool {
        if (n < 0 || pos + static_cast<size_t>(n) >= cap) return false;
        pos += static_cast<size_t>(n);
        return true;
    };

    if (!append(std::snprintf(
            b + pos, cap - pos,
            "{\"nickname\":\"%s\",\"arc_tag\":\"%s\",\"color\":%u,\"theme\":%u,"
            "\"pulse\":%s,\"active_deck\":%d,"
            "\"hw\":{\"rot\":%u,\"bright\":%u,\"dim\":%u,\"timeout\":%u,\"haptic\":%u,"
            "\"buzz\":%s,\"invert\":%s,\"accel\":%s,\"adc_trim\":%d},\"decks\":[",
            cfg.nickname,
            cfg.arc_tag,
            static_cast<unsigned>(cfg.preferred_color_id),
            static_cast<unsigned>(cfg.theme.style),
            cfg.theme.ambient_turn_pulse ? "true" : "false",
            static_cast<int>(cfg.active_deck_slot),
            static_cast<unsigned>(cfg.hw.rotation),
            static_cast<unsigned>(cfg.hw.dim.active_brightness_pct),
            static_cast<unsigned>(cfg.hw.dim.dim_brightness_pct),
            static_cast<unsigned>(cfg.hw.dim.dim_timeout_sec),
            static_cast<unsigned>(cfg.hw.haptic_level),
            cfg.hw.turn_alert_haptic ? "true" : "false",
            cfg.hw.rotary.invert_direction ? "true" : "false",
            cfg.hw.rotary.fast_spin_accel ? "true" : "false",
            static_cast<int>(cfg.hw.adc_trim_mv)))) {
        return 0;
    }

    for (uint8_t i = 0; i < core::kMaxDeckPresets; ++i) {
        const auto& d = cfg.decks[i];
        if (!append(std::snprintf(
                b + pos, cap - pos,
                "%s{\"used\":%s,\"name\":\"%s\",\"mana\":%u,\"partner\":%s,\"auto\":%s,\"focus\":%u}",
                i == 0 ? "" : ",",
                d.used ? "true" : "false",
                d.deck_name,
                static_cast<unsigned>(d.mana_mask),
                d.partner_enabled ? "true" : "false",
                d.auto_cmdr_life ? "true" : "false",
                static_cast<unsigned>(d.default_counter_focus)))) {
            return 0;
        }
    }

    if (!append(std::snprintf(b + pos, cap - pos, "]}"))) {
        return 0;
    }
    return pos;
}

bool apply_owner_config_json(core::DeviceOwnerConfig& io_cfg, std::string_view json) {
    if (json.find('{') == std::string_view::npos) {
        return false;
    }
    core::DeviceOwnerConfig next = io_cfg;
    bool touched = false;

    char sbuf[24]{};
    int32_t iv = 0;
    bool bv = false;

    // Parse top-level keys only before "hw" / "decks" by extracting top-level or full scan where keys are unique
    if (extract_json_str(json, "nickname", sbuf, sizeof(sbuf))) {
        core::sanitize_ascii_field(sbuf, next.nickname, 12, false);
        touched = true;
    }
    if (extract_json_str(json, "arc_tag", sbuf, sizeof(sbuf))) {
        core::sanitize_ascii_field(sbuf, next.arc_tag, 4, true);
        touched = true;
    }
    if (extract_json_int(json, "color", iv)) {
        next.preferred_color_id = (iv >= 0 && iv < core::kMaxPaletteColors)
                                      ? static_cast<uint8_t>(iv)
                                      : core::kAutoColorId;
        touched = true;
    }
    if (extract_json_int(json, "theme", iv)) {
        next.theme.style = static_cast<core::ThemeStyle>(std::clamp<int32_t>(iv, 0, 2));
        touched = true;
    }
    if (extract_json_bool(json, "pulse", bv)) {
        next.theme.ambient_turn_pulse = bv;
        touched = true;
    }
    if (extract_json_int(json, "active_deck", iv)) {
        next.active_deck_slot = (iv >= 0 && iv < static_cast<int32_t>(core::kMaxDeckPresets))
                                    ? static_cast<int8_t>(iv)
                                    : -1;
        touched = true;
    }

    std::string_view hw_obj;
    if (extract_json_object_slice(json, "hw", hw_obj)) {
        if (extract_json_int(hw_obj, "rot", iv)) {
            next.hw.rotation = static_cast<core::ScreenRotation>(std::clamp<int32_t>(iv, 0, 3));
            touched = true;
        }
        if (extract_json_int(hw_obj, "bright", iv)) {
            next.hw.dim.active_brightness_pct = static_cast<uint8_t>(std::clamp<int32_t>(iv, 40, 100));
            touched = true;
        }
        if (extract_json_int(hw_obj, "dim", iv)) {
            next.hw.dim.dim_brightness_pct = static_cast<uint8_t>(std::clamp<int32_t>(iv, 5, 30));
            touched = true;
        }
        if (extract_json_int(hw_obj, "timeout", iv)) {
            next.hw.dim.dim_timeout_sec = static_cast<uint16_t>(std::clamp<int32_t>(iv, 0, 3600));
            touched = true;
        }
        if (extract_json_int(hw_obj, "haptic", iv)) {
            next.hw.haptic_level = static_cast<core::HapticLevel>(std::clamp<int32_t>(iv, 0, 2));
            touched = true;
        }
        if (extract_json_bool(hw_obj, "buzz", bv)) {
            next.hw.turn_alert_haptic = bv;
            touched = true;
        }
        if (extract_json_bool(hw_obj, "invert", bv)) {
            next.hw.rotary.invert_direction = bv;
            touched = true;
        }
        if (extract_json_bool(hw_obj, "accel", bv)) {
            next.hw.rotary.fast_spin_accel = bv;
            touched = true;
        }
        if (extract_json_int(hw_obj, "adc_trim", iv)) {
            next.hw.adc_trim_mv = static_cast<int16_t>(std::clamp<int32_t>(iv, -300, 300));
            touched = true;
        }
    }

    std::string_view decks_arr;
    if (extract_json_array_slice(json, "decks", decks_arr)) {
        size_t pos = 0;
        for (uint8_t i = 0; i < core::kMaxDeckPresets; ++i) {
            const size_t open = decks_arr.find('{', pos);
            if (open == std::string_view::npos) break;
            const size_t close = decks_arr.find('}', open);
            if (close == std::string_view::npos) break;
            const std::string_view d_obj = decks_arr.substr(open, close - open + 1U);
            pos = close + 1U;

            auto& d = next.decks[i];
            if (extract_json_bool(d_obj, "used", bv)) d.used = bv;
            if (extract_json_str(d_obj, "name", sbuf, sizeof(sbuf))) {
                core::sanitize_ascii_field(sbuf, d.deck_name, 16, false);
            }
            if (extract_json_int(d_obj, "mana", iv)) {
                d.mana_mask = static_cast<uint8_t>(std::clamp<int32_t>(iv, 0, 63));
            }
            if (extract_json_bool(d_obj, "partner", bv)) d.partner_enabled = bv;
            if (extract_json_bool(d_obj, "auto", bv)) d.auto_cmdr_life = bv;
            if (extract_json_int(d_obj, "focus", iv)) {
                d.default_counter_focus = static_cast<core::FieldKind>(std::clamp<int32_t>(iv, 0, 17));
            }
            touched = true;
        }
    }

    if (!touched) {
        return false;
    }
    if (next.active_deck_slot >= 0 && !next.decks[next.active_deck_slot].used) {
        next.active_deck_slot = -1;
    }
    io_cfg = next;
    return true;
}

namespace {

bool apply_phone_set_intent(core::CommanderEngine& engine, std::string_view json, uint64_t now_ms) {
    int32_t seat = 0;
    int32_t sub = 0;
    int32_t val = 0;
    char field[16]{};
    if (!extract_json_int(json, "seat", seat) ||
        !extract_json_str(json, "field", field, sizeof(field)) ||
        !extract_json_int(json, "val", val)) {
        return false;
    }
    (void)extract_json_int(json, "sub", sub);
    if (seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats) ||
        sub < 0 || sub >= static_cast<int32_t>(core::kMaxSeats)) {
        return false;
    }
    const uint8_t u_seat = static_cast<uint8_t>(seat);
    const uint8_t u_sub = static_cast<uint8_t>(sub);

    if (std::strcmp(field, "life") == 0) {
        engine.set_life_target(u_seat, static_cast<int16_t>(std::clamp<int32_t>(val, -999, 999)), now_ms);
        return true;
    }
    if (std::strcmp(field, "cmd") == 0 || std::strcmp(field, "cmd_p") == 0) {
        const bool is_partner = (std::strcmp(field, "cmd_p") == 0);
        engine.set_cmdr_damage_target(u_seat, u_sub, is_partner,
                                      static_cast<uint8_t>(std::clamp<int32_t>(val, 0, 255)), true, now_ms);
        return true;
    }
    if (std::strcmp(field, "storm") == 0) {
        engine.set_storm_target(static_cast<uint8_t>(std::clamp<int32_t>(val, 0, 63)), now_ms);
        return true;
    }

    struct CounterMap {
        const char* name;
        core::FieldKind kind;
        int32_t max_val;
    };
    static constexpr CounterMap kCounters[] = {
        {"poison", core::FieldKind::Poison, 31},
        {"tax", core::FieldKind::TaxPrimary, 15},
        {"tax_p", core::FieldKind::TaxPartner, 15},
        {"energy", core::FieldKind::Energy, 127},
        {"rad", core::FieldKind::Rad, 31},
        {"exp", core::FieldKind::Experience, 63},
        {"ring", core::FieldKind::RingTier, 4},
        {"spd", core::FieldKind::Speed, 4},
    };
    for (const auto& entry : kCounters) {
        if (std::strcmp(field, entry.name) == 0) {
            engine.set_counter_target(u_seat, entry.kind,
                                      static_cast<uint8_t>(std::clamp<int32_t>(val, 0, entry.max_val)), now_ms);
            return true;
        }
    }
    return false;
}

bool apply_phone_flag_intent(core::CommanderEngine& engine, std::string_view json, uint64_t now_ms) {
    int32_t seat = 0;
    int32_t val = -1;
    char field[16]{};
    if (!extract_json_str(json, "field", field, sizeof(field))) {
        return false;
    }
    const bool has_seat = extract_json_int(json, "seat", seat);
    (void)extract_json_int(json, "val", val);

    if (std::strcmp(field, "day_night") == 0) {
        if (val >= 0 && val <= 2) {
            engine.set_day_night(static_cast<core::DayNight>(val), now_ms);
        } else {
            engine.cycle_day_night(now_ms);
        }
        return true;
    }

    if (!has_seat || seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats)) {
        return false;
    }
    const uint8_t u_seat = static_cast<uint8_t>(seat);
    if (std::strcmp(field, "monarch") == 0) {
        engine.toggle_monarch(u_seat, now_ms);
        return true;
    }
    if (std::strcmp(field, "init") == 0) {
        engine.toggle_initiative(u_seat, now_ms);
        return true;
    }
    if (std::strcmp(field, "bles") == 0) {
        if (val >= 0) {
            engine.set_citys_blessing(u_seat, val != 0, now_ms);
        } else {
            engine.toggle_citys_blessing(u_seat, now_ms);
        }
        return true;
    }
    if (std::strcmp(field, "auto") == 0) {
        engine.set_auto_cmdr_life(u_seat, val != 0, now_ms);
        return true;
    }
    if (std::strcmp(field, "prt") == 0) {
        engine.set_partner(u_seat, val != 0, now_ms);
        return true;
    }
    return false;
}

bool apply_phone_rng_or_turn_intent(core::CommanderEngine& engine, std::string_view op,
                                    std::string_view json, uint64_t now_ms) {
    if (op == "rng") {
        int32_t seat = 0;
        char kind[16]{};
        (void)extract_json_int(json, "seat", seat);
        if (!extract_json_str(json, "kind", kind, sizeof(kind))) {
            return false;
        }
        if (seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats)) {
            seat = 0;
        }
        const uint8_t u_seat = static_cast<uint8_t>(seat);
        const uint32_t ent = static_cast<uint32_t>(now_ms ^ (now_ms >> 7));
        if (std::strcmp(kind, "coin") == 0) {
            engine.trigger_rng(u_seat, core::RngKind::Coin, ent, now_ms);
            return true;
        }
        if (std::strcmp(kind, "d6") == 0) {
            engine.trigger_rng(u_seat, core::RngKind::D6, ent, now_ms);
            return true;
        }
        if (std::strcmp(kind, "d20") == 0) {
            engine.trigger_rng(u_seat, core::RngKind::D20, ent, now_ms);
            return true;
        }
        if (std::strcmp(kind, "first") == 0) {
            engine.pick_random_first_player(ent, now_ms, u_seat);
            return true;
        }
        return false;
    }

    char act[16]{};
    if (!extract_json_str(json, "act", act, sizeof(act))) {
        return false;
    }
    if (std::strcmp(act, "pass") == 0) {
        engine.pass_turn(now_ms);
        return true;
    }
    if (std::strcmp(act, "pause") == 0) {
        engine.toggle_pause_clock(now_ms);
        return true;
    }
    if (std::strcmp(act, "pick1st") == 0) {
        engine.pick_random_first_player(static_cast<uint32_t>(now_ms), now_ms);
        return true;
    }
    return false;
}

bool apply_phone_table_or_ko_intent(core::CommanderEngine& engine, std::string_view op,
                                    std::string_view json, uint64_t now_ms) {
    if (op == "reset") {
        int32_t seats = 4;
        int32_t life = 40;
        (void)extract_json_int(json, "seats", seats);
        (void)extract_json_int(json, "life", life);
        engine.reset_new_game(static_cast<uint8_t>(std::clamp<int32_t>(seats, 2, 6)),
                              static_cast<int16_t>(std::clamp<int32_t>(life, 20, 40)), now_ms);
        return true;
    }
    if (op == "guest_profile") {
        int32_t seat = -1;
        int32_t color = core::kAutoColorId;
        int32_t mana = 0;
        char name[20]{};
        char tag[12]{};
        char deck[24]{};
        if (!extract_json_int(json, "seat", seat) || seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats)) {
            return false;
        }
        (void)extract_json_str(json, "name", name, sizeof(name));
        (void)extract_json_str(json, "tag", tag, sizeof(tag));
        (void)extract_json_int(json, "color", color);
        (void)extract_json_str(json, "deck", deck, sizeof(deck));
        (void)extract_json_int(json, "mana", mana);
        const uint8_t u_col = (color >= 0 && color < core::kMaxPaletteColors)
                                  ? static_cast<uint8_t>(color)
                                  : core::kAutoColorId;
        return engine.set_guest_seat_profile(static_cast<uint8_t>(seat), name, tag, u_col,
                                             deck, static_cast<uint8_t>(std::clamp<int32_t>(mana, 0, 63)), now_ms);
    }
    if (op == "reset_guests") {
        engine.reset_guest_profiles(now_ms);
        return true;
    }
    if (op == "load_deck") {
        int32_t slot = -1;
        if (!extract_json_int(json, "slot", slot)) return false;
        return engine.select_active_deck(static_cast<int8_t>(std::clamp<int32_t>(slot, -1, 5)), now_ms, true);
    }
    if (op == "ko") {
        int32_t seat = -1;
        bool ko_val = true;
        bool scoop_val = false;
        if (!extract_json_int(json, "seat", seat) || seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats)) {
            return false;
        }
        (void)extract_json_bool(json, "ko", ko_val);
        (void)extract_json_bool(json, "scoop", scoop_val);
        engine.set_seat_ko(static_cast<uint8_t>(seat), ko_val, ko_val ? scoop_val : false, now_ms);
        return true;
    }
    if (op == "dismiss_lethal") {
        int32_t seat = -1;
        if (!extract_json_int(json, "seat", seat) || seat < 0 || seat >= static_cast<int32_t>(core::kMaxSeats)) {
            return false;
        }
        engine.dismiss_lethal_prompt(static_cast<uint8_t>(seat));
        return true;
    }
    if (op == "dismiss_victory") {
        engine.dismiss_victory();
        return true;
    }
    if (op == "dismiss_mismatch") {
        engine.dismiss_protocol_mismatch();
        return true;
    }
    if (op == "resume") {
        bool accept = false;
        if (!extract_json_bool(json, "accept", accept)) return false;
        engine.submit_resume_decision(accept);
        return true;
    }
    return false;
}

} // namespace

bool apply_phone_intent_json(core::CommanderEngine& engine, std::string_view json, uint64_t now_ms) {
    char op[16]{};
    if (!extract_json_str(json, "op", op, sizeof(op))) {
        return false;
    }
    const std::string_view op_sv(op);
    if (op_sv == "set") {
        return apply_phone_set_intent(engine, json, now_ms);
    }
    if (op_sv == "flag") {
        return apply_phone_flag_intent(engine, json, now_ms);
    }
    if (op_sv == "rng" || op_sv == "turn") {
        return apply_phone_rng_or_turn_intent(engine, op_sv, json, now_ms);
    }
    return apply_phone_table_or_ko_intent(engine, op_sv, json, now_ms);
}

size_t format_diag_json(const hal::BoardDiagSnapshot& d, uint8_t wifi_channel, uint8_t wifi_mode,
                        std::span<char> out_buf) {
    if (out_buf.empty()) {
        return 0;
    }
    const uint8_t ch = (wifi_channel >= 1 && wifi_channel <= 13) ? wifi_channel : d.wifi_channel;
    const uint8_t mode = (wifi_mode <= 1U) ? wifi_mode : d.wifi_mode;
    const int n = std::snprintf(
        out_buf.data(), out_buf.size(),
        "{\"raw_mv\":%u,\"filt_mv\":%u,\"soc\":%u,\"trim_mv\":%d,"
        "\"cw\":%lu,\"ccw\":%lu,\"glitches\":%lu,"
        "\"raw_x\":%u,\"raw_y\":%u,\"rot_x\":%u,\"rot_y\":%u,\"touch\":%s,"
        "\"ch\":%u,\"wifi_mode\":%u,\"min_ram\":%lu}",
        d.raw_vbat_mv,
        d.filtered_vbat_mv,
        static_cast<unsigned>(d.soc_pct),
        static_cast<int>(d.adc_trim_mv),
        static_cast<unsigned long>(d.cw_steps),
        static_cast<unsigned long>(d.ccw_steps),
        static_cast<unsigned long>(d.rejected_glitches),
        d.raw_touch_x,
        d.raw_touch_y,
        d.rot_touch_x,
        d.rot_touch_y,
        d.touch_pressed ? "true" : "false",
        static_cast<unsigned>(ch),
        static_cast<unsigned>(mode),
        static_cast<unsigned long>(d.min_free_internal_ram));
    if (n < 0 || static_cast<size_t>(n) >= out_buf.size()) {
        return 0;
    }
    return static_cast<size_t>(n);
}

} // namespace web
