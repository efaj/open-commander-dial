#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <string_view>

#define OPEN_DIAL_VERSION_STRING "0.1.1" // x-release-please-version

#ifndef OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL
#define OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL "https://efaj.github.io/open-commander-dial/ota/manifest.json"
#endif

namespace core {

struct SemVer {
    uint16_t major{0};
    uint16_t minor{0};
    uint16_t patch{0};
    bool has_prerelease{false};
    char prerelease[24]{};
};

namespace detail {

constexpr bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

constexpr bool parse_u16_part(std::string_view s, uint16_t& out) {
    if (s.empty() || s.size() > 5) return false;
    if (s.size() > 1 && s[0] == '0') return false;
    uint32_t acc = 0;
    for (char c : s) {
        if (!is_digit(c)) return false;
        acc = acc * 10U + static_cast<uint32_t>(c - '0');
        if (acc > 65535U) return false;
    }
    out = static_cast<uint16_t>(acc);
    return true;
}

constexpr int compare_ident(std::string_view a, std::string_view b) {
    uint16_t na = 0;
    uint16_t nb = 0;
    const bool a_num = parse_u16_part(a, na);
    const bool b_num = parse_u16_part(b, nb);
    if (a_num && b_num) {
        if (na != nb) return (na < nb) ? -1 : 1;
        return 0;
    }
    if (a_num != b_num) {
        return a_num ? -1 : 1;
    }
    const size_t min_len = (a.size() < b.size()) ? a.size() : b.size();
    for (size_t i = 0; i < min_len; ++i) {
        if (a[i] != b[i]) return (a[i] < b[i]) ? -1 : 1;
    }
    if (a.size() != b.size()) return (a.size() < b.size()) ? -1 : 1;
    return 0;
}

} // namespace detail

constexpr bool parse_semver(std::string_view raw, SemVer& out) {
    out = SemVer{};
    if (!raw.empty() && (raw[0] == 'v' || raw[0] == 'V')) {
        raw.remove_prefix(1);
    }
    const size_t plus = raw.find('+');
    if (plus != std::string_view::npos) {
        raw = raw.substr(0, plus);
    }
    if (raw.empty()) return false;

    std::string_view core_part = raw;
    std::string_view pre_part{};
    const size_t dash = raw.find('-');
    if (dash != std::string_view::npos) {
        core_part = raw.substr(0, dash);
        pre_part = raw.substr(dash + 1);
        if (pre_part.empty() || pre_part.size() >= sizeof(out.prerelease)) {
            return false;
        }
        out.has_prerelease = true;
        for (size_t i = 0; i < pre_part.size(); ++i) {
            const char c = pre_part[i];
            const bool ok = detail::is_digit(c) ||
                            (c >= 'a' && c <= 'z') ||
                            (c >= 'A' && c <= 'Z') ||
                            c == '.' || c == '-';
            if (!ok) return false;
            out.prerelease[i] = c;
        }
        out.prerelease[pre_part.size()] = '\0';
    }

    const size_t dot1 = core_part.find('.');
    if (dot1 == std::string_view::npos) return false;
    const size_t dot2 = core_part.find('.', dot1 + 1);
    if (dot2 == std::string_view::npos) return false;
    if (core_part.find('.', dot2 + 1) != std::string_view::npos) return false;

    return detail::parse_u16_part(core_part.substr(0, dot1), out.major) &&
           detail::parse_u16_part(core_part.substr(dot1 + 1, dot2 - dot1 - 1), out.minor) &&
           detail::parse_u16_part(core_part.substr(dot2 + 1), out.patch);
}

constexpr int compare_semver(const SemVer& a, const SemVer& b) {
    if (a.major != b.major) return (a.major < b.major) ? -1 : 1;
    if (a.minor != b.minor) return (a.minor < b.minor) ? -1 : 1;
    if (a.patch != b.patch) return (a.patch < b.patch) ? -1 : 1;
    if (!a.has_prerelease && !b.has_prerelease) return 0;
    if (!a.has_prerelease) return 1;  // release > pre-release
    if (!b.has_prerelease) return -1;

    std::string_view pa(a.prerelease);
    std::string_view pb(b.prerelease);
    while (!pa.empty() && !pb.empty()) {
        const size_t da = pa.find('.');
        const size_t db = pb.find('.');
        const std::string_view ta = (da == std::string_view::npos) ? pa : pa.substr(0, da);
        const std::string_view tb = (db == std::string_view::npos) ? pb : pb.substr(0, db);
        const int cmp = detail::compare_ident(ta, tb);
        if (cmp != 0) return cmp;
        pa = (da == std::string_view::npos) ? std::string_view{} : pa.substr(da + 1);
        pb = (db == std::string_view::npos) ? std::string_view{} : pb.substr(db + 1);
    }
    if (pa.empty() && pb.empty()) return 0;
    return pa.empty() ? -1 : 1;
}

constexpr bool is_newer_semver(std::string_view current, std::string_view candidate) {
    SemVer cur{};
    SemVer cand{};
    if (!parse_semver(current, cur) || !parse_semver(candidate, cand)) {
        return false;
    }
    return compare_semver(cur, cand) < 0;
}

} // namespace core
