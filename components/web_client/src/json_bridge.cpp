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
} // namespace web
