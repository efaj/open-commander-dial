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

} // namespace
} // namespace web
